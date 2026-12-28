#!/usr/bin/env python3
"""Check that an edit on one side of a derivation boundary leaves the other side alone.

scripts/rebuild-scope.json lists the derivations of the four classes (compile,
package, dependencies and shell) and probes: a file and the classes that an
edit of the file must not rebuild.  For every probe this script

  1. builds a scratch commit on top of HEAD that appends a line to the file, or
     creates the file, using a temporary index, so no ref, branch or work tree
     file changes,
  2. evaluates the drvPath of every listed derivation in the committed tree
     (git+file://<root>?rev=<commit>), and
  3. compares it with the drvPath at HEAD.

The check fails when a derivation of a class that the probe lists changes.  The
work tree is not evaluated: uncommitted edits are ignored, because the work
tree's line-ending conversion alters source files and would hide the result.
Nothing is built, and the evaluation may not import from derivations.  Each
evaluation copies the repository into the Nix store; the copies of the scratch
commits are deleted at the end.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import urllib.parse
from typing import Dict, List, Optional, Sequence, Tuple

ROOT = Path(__file__).resolve().parents[1]
MATRIX = ROOT / "scripts" / "rebuild-scope.json"


def run(arguments: Sequence[str], env: Optional[dict] = None, data: Optional[bytes] = None) -> str:
    return subprocess.run(
        list(arguments), cwd=ROOT, env=env, input=data, stdout=subprocess.PIPE, check=True
    ).stdout.decode()


def scratch_commit(base: str, path: str) -> str:
    """Commit one more line in path on top of base without touching refs or the work tree."""
    shown = subprocess.run(["git", "show", f"{base}:{path}"], cwd=ROOT, capture_output=True)
    content = (shown.stdout if shown.returncode == 0 else b"") + b"\nrebuild-scope probe\n"
    with tempfile.TemporaryDirectory(prefix="rebuild-scope-") as directory:
        env = dict(
            os.environ,
            GIT_INDEX_FILE=os.path.join(directory, "index"),
            GIT_AUTHOR_NAME="rebuild-scope",
            GIT_AUTHOR_EMAIL="rebuild-scope@localhost",
            GIT_COMMITTER_NAME="rebuild-scope",
            GIT_COMMITTER_EMAIL="rebuild-scope@localhost",
        )
        run(["git", "read-tree", base], env)
        blob = run(["git", "hash-object", "-w", "--stdin"], env, content).strip()
        run(["git", "update-index", "--add", "--cacheinfo", f"100644,{blob},{path}"], env)
        tree = run(["git", "write-tree"], env).strip()
        return run(["git", "commit-tree", tree, "-p", base, "-m", f"probe {path}"], env).strip()


def drv_paths(rev: str, attributes: List[str]) -> Tuple[Dict[str, str], str]:
    """Return the drvPath of every attribute at rev and the store path of the flake source."""
    url = f"git+file://{urllib.parse.quote(str(ROOT))}?rev={rev}"
    request = json.dumps({attribute: attribute.split(".") for attribute in attributes})
    expression = (
        f"let flake = builtins.getFlake {json.dumps(url)}; in"
        " { source = flake.outPath; drvs = builtins.mapAttrs"
        " (name: path: (builtins.foldl' (set: key: set.${key}) flake path).drvPath)"
        f" (builtins.fromJSON {json.dumps(request)}); }}"
    )
    result = json.loads(
        run(
            ["nix", "eval", "--json", "--option", "allow-import-from-derivation", "false"]
            + ["--expr", expression]
        )
    )
    return result["drvs"], result["source"]


def main(argv: Sequence[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--jobs", type=int, default=3, help="concurrent evaluations")
    args = parser.parse_args(argv)

    matrix = json.loads(MATRIX.read_text(encoding="utf-8"))
    classes: Dict[str, List[str]] = matrix["derivations"]
    attributes = sorted(attribute for listed in classes.values() for attribute in listed)
    base_rev = run(["git", "rev-parse", "HEAD"]).strip()
    base, base_source = drv_paths(base_rev, attributes)

    def changed(probe: dict) -> Tuple[List[str], str]:
        drvs, source = drv_paths(scratch_commit(base_rev, probe["path"]), attributes)
        return [name for name in attributes if drvs[name] != base[name]], source

    failures = 0
    sources = set()
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        for probe, (rebuilt, source) in zip(matrix["probes"], pool.map(changed, matrix["probes"])):
            sources.add(source)
            forbidden = [
                name
                for kind in probe["unchanged"]
                for name in classes[kind]
                if name in rebuilt
            ]
            if forbidden:
                failures += 1
                print(
                    f"FAIL {probe['path']}: the edit must not rebuild {', '.join(forbidden)}",
                    file=sys.stderr,
                )
            else:
                print(f"ok   {probe['path']}: rebuilds {', '.join(rebuilt) or 'nothing'}", flush=True)

    # The copies of the scratch commits; a failure leaves them to the garbage collector.
    subprocess.run(
        ["nix", "store", "delete", *sorted(sources - {base_source})],
        cwd=ROOT,
        capture_output=True,
        check=False,
    )
    if failures:
        print(f"check-rebuild-scope: {failures} probe(s) failed", file=sys.stderr)
        return 1
    print("check-rebuild-scope: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
