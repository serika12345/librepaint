#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Check that the build host takes its tools and libraries from the binary cache.

For every platform of nix/dependency-policy.json the check walks the derivation
graph of the listed flake attributes and asks cache.nixos.org for the outputs.
A derivation whose outputs are in the cache ends the walk; every other one is
built on this machine.  Such a derivation passes when its name matches

  own_patterns      the application and its packaging,
  small_patterns    generated hooks, wrappers and files,
  target_patterns   a library that is compiled for the target platform, or
  host_local_allow  a tool or library of the build host, listed with its reason.

Any other one fails: a tool or library of the build host left the binary cache,
for example through an override or a new dependency.  Nothing is built.

  check-nix-deps.py [--platform P]
  check-nix-deps.py --print-paths [--platform P]
                    print the output paths of the local builds other than the
                    application, for the registration in a binary cache
"""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import re
import subprocess
import sys
from typing import Dict, List
import urllib.error
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
POLICY = ROOT / "nix" / "dependency-policy.json"
CACHE = "https://cache.nixos.org"


def nix(*arguments: str) -> str:
    return subprocess.run(
        ["nix", *arguments], cwd=ROOT, check=True, stdout=subprocess.PIPE, text=True
    ).stdout


def read_graph(attribute: str) -> tuple:
    """Return the root derivation of a flake attribute and every derivation below it."""
    root = nix("path-info", "--derivation", f".#{attribute}").strip()
    shown = json.loads(nix("derivation", "show", "--recursive", f"{root}^*"))
    return Path(root).name, shown["derivations"]


def in_cache(path: str) -> bool:
    request = urllib.request.Request(f"{CACHE}/{Path(path).name[:32]}.narinfo", method="HEAD")
    try:
        with urllib.request.urlopen(request, timeout=30):
            return True
    except urllib.error.HTTPError as error:
        if error.code == 404:
            return False
        raise


def local_builds(root: str, derivations: Dict[str, dict], cached=in_cache) -> List[str]:
    """Return the derivations below the root that the cache cannot provide."""
    wanted = {root: set(derivations[root]["outputs"])}
    for derivation in derivations.values():
        for source, value in derivation["inputs"]["drvs"].items():
            wanted.setdefault(source, set()).update(value["outputs"])

    local = []
    seen = {root}
    frontier = [root]
    with ThreadPoolExecutor(max_workers=16) as pool:
        while frontier:
            # A fixed-output derivation is a download of a source.
            level = {
                name: [derivations[name]["outputs"][output].get("path") for output in wanted[name]]
                for name in frontier
                if not any("hash" in output for output in derivations[name]["outputs"].values())
            }
            paths = sorted({path for found in level.values() for path in found if path})
            known = dict(zip(paths, pool.map(cached, paths)))
            frontier = []
            for name, found in level.items():
                if found and all(path and known[path] for path in found):
                    continue
                local.append(name)
                for source in derivations[name]["inputs"]["drvs"]:
                    if source not in seen:
                        seen.add(source)
                        frontier.append(source)
    return local


def unlisted(policy: dict, platform: str, local: List[str]) -> tuple:
    """Return the number of local derivations per class and the host ones without an entry."""

    def matches(patterns: List[str], name: str) -> bool:
        return any(re.search(pattern, name) for pattern in patterns)

    allowed = [entry["match"] for entry in policy["host_local_allow"][platform]]
    counts = {"own": 0, "small": 0, "target": 0, "host": 0}
    violations = []
    for derivation in sorted(local):
        name = re.sub(r"^[0-9a-z]{32}-", "", derivation[: -len(".drv")]).lower()
        # The entries of the policy spell every name with dashes; the target
        # triples keep their underscore.
        dashed = name.replace("_", "-")
        if matches(policy["own_patterns"], dashed):
            counts["own"] += 1
        elif matches(policy["small_patterns"], dashed):
            counts["small"] += 1
        elif matches(policy["targets"][platform]["target_patterns"], name):
            counts["target"] += 1
        else:
            counts["host"] += 1
            if not matches(allowed, dashed):
                violations.append(name)
    return counts, violations


def main(argv: List[str]) -> int:
    policy = json.loads(POLICY.read_text(encoding="utf-8"))
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--platform", action="append", choices=sorted(policy["targets"]))
    parser.add_argument("--print-paths", action="store_true")
    args = parser.parse_args(argv)

    failed = False
    for platform in args.platform or sorted(policy["targets"]):
        local = set()
        outputs = set()
        for attribute in policy["targets"][platform]["attrs"]:
            root, derivations = read_graph(attribute)
            for name in local_builds(root, derivations):
                local.add(name)
                if not any(re.search(own, name[33:]) for own in policy["own_patterns"]):
                    outputs.update(out["path"] for out in derivations[name]["outputs"].values())
        if args.print_paths:
            print("\n".join(f"/nix/store/{Path(path).name}" for path in sorted(outputs)))
            continue
        counts, violations = unlisted(policy, platform, sorted(local))
        summary = ", ".join(f"{kind} {count}" for kind, count in counts.items())
        print(f"check-nix-deps: {platform}: built locally: {summary}")
        for name in violations:
            failed = True
            print(
                f"check-nix-deps: {platform}: {name} is built locally and"
                f" host_local_allow.{platform} does not list it",
                file=sys.stderr,
            )
    if failed:
        return 1
    if not args.print_paths:
        print("check-nix-deps: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
