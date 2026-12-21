#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that an IPA carries the drawing assets of the source tree.

The Nix recipe and the incremental deployment copy the runtime data with
separate scripts.  installed-asset-licenses.json names the assets of the iOS
build, so both producers pass their IPA through this check:

  - every asset that the CMake files install is in the application, and
  - every file in an asset directory of the application is one of those assets
    or is named in OTHER_SOURCES.

The comparison uses the contents, because CMake renames the templates and
their icons.  A desktop entry receives its translations at build time and is
compared by its name.
"""

import argparse
import hashlib
import json
import pathlib
import re
import sys
import zipfile

MANIFEST = "packaging/ios/manifests/installed-asset-licenses.json"
# Assets that a directory outside krita/data installs below share/krita.
OTHER_SOURCES = ("plugins/paintops/mypaint/brushes",)


def installed_files(root, manifest):
    """Files of the asset directories that their CMakeLists.txt names."""
    data = root / "krita/data"
    excluded = {entry["path"] for entry in manifest["excluded"]}
    files = set()
    for directory in manifest["directories"]:
        for cmake in (data / directory).rglob("CMakeLists.txt"):
            text = re.sub(r"#.*", "", cmake.read_text("utf-8")).replace("\\)", "\0")
            names = {name.replace("\0", ")").strip('"') for name in re.findall(r'"[^"]+"|[^\s()]+', text)}
            # The animation templates are listed without their suffixes.
            names |= {name + suffix for name in names for suffix in (".kra", ".desktop")}
            for name in names:
                path = cmake.parent / name
                if path.is_file() and str(path.relative_to(root)) not in excluded:
                    files.add(path.relative_to(data).as_posix())
    return files


def key(name, data):
    """Identify an asset by its content, and a desktop entry by its name."""
    if name.endswith(".desktop"):
        return pathlib.PurePosixPath(name).name
    return hashlib.sha256(data).hexdigest()


def check(root, application):
    """Return the problems of the application's files, a mapping of contents."""
    manifest = json.loads((root / MANIFEST).read_text("utf-8"))
    data = root / "krita/data"
    sources = {f"krita/data/{name}": data / name for name in installed_files(root, manifest)}
    for kind in ("bundles", "profiles", "other_files"):
        sources.update({entry["path"]: root / entry["path"] for entry in manifest[kind]})
    expected = {name: key(name, path.read_bytes()) for name, path in sources.items()}
    actual = {name: key(name, content) for name, content in application.items()}

    present = set(actual.values())
    problems = [f"missing: {name}" for name, value in expected.items() if value not in present]

    known = set(expected.values())
    for directory in OTHER_SOURCES:
        known |= {key(path.name, path.read_bytes()) for path in (root / directory).iterdir() if path.is_file()}
    prefixes = tuple(f"share/krita/{name}/" for name in manifest["directories"])
    problems += [
        f"unknown: {name}"
        for name, value in actual.items()
        if name.startswith(prefixes) and value not in known
    ]
    return len(expected), sorted(problems)


def read_application(ipa):
    """Return the files below share/ of the application in the IPA."""
    files = {}
    with zipfile.ZipFile(ipa) as archive:
        for name in archive.namelist():
            match = re.fullmatch(r"Payload/[^/]+\.app/(share/.+[^/])", name)
            if match:
                files[match.group(1)] = archive.read(name)
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("ipa", type=pathlib.Path)
    # The Nix build copies this script alone into the store and passes --source.
    parser.add_argument("--source", type=pathlib.Path)
    args = parser.parse_args()
    source = args.source or pathlib.Path(__file__).resolve().parents[3]
    count, problems = check(source, read_application(args.ipa))
    if problems:
        print("\n".join(problems), file=sys.stderr)
        print(f"check-ipa-assets: {len(problems)} violation(s)", file=sys.stderr)
        return 1
    print(f"check-ipa-assets: OK ({count} assets)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
