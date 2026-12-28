#!/usr/bin/env python3
"""Set and check the file modes of an application staged as Payload/NAME.app.

An installer unpacks the IPA with the recorded modes before it patches and
signs the application. It cannot change a read-only directory or file, and an
executable without its execute bit does not start.
"""

import argparse
import pathlib
import plistlib
import sys
import zipfile


def executables(app):
    """The executables that the Info.plist of the application and of each extension names."""
    bundles = [app, *sorted(app.glob("PlugIns/*.appex"))]
    return {
        bundle / plistlib.loads((bundle / "Info.plist").read_bytes())["CFBundleExecutable"]
        for bundle in bundles
    }


def staged_paths(app):
    return [app.parent, app, *app.rglob("*")]


def normalize(app):
    named = executables(app)
    missing = sorted(str(path) for path in named if not path.is_file())
    if missing:
        sys.exit(f"error: Info.plist names an executable that is not in the bundle: {missing}")
    for path in staged_paths(app):
        if not path.is_symlink():
            path.chmod(0o755 if path.is_dir() or path in named else 0o644)


def check(app, ipa):
    stage = app.parent.parent
    named = {path.relative_to(stage).as_posix() for path in executables(app)}
    staged = {
        path.relative_to(stage).as_posix() + ("/" if path.is_dir() else "")
        for path in staged_paths(app)
    }
    with zipfile.ZipFile(ipa) as archive:
        entries = archive.infolist()
    # A staged file that the archive lacks is missing from the installed application.
    problems = [
        f"{name}: not in both the stage and the IPA"
        for name in sorted(staged ^ {entry.filename for entry in entries})
    ]
    for entry in entries:
        mode = (entry.external_attr >> 16) & 0o777
        expected = 0o755 if entry.is_dir() or entry.filename in named else 0o644
        # Only an entry written on Unix (3) carries the mode that unpacking restores.
        if entry.create_system != 3 or mode != expected:
            problems.append(f"{entry.filename}: mode {mode:04o}, expected {expected:04o}")
    if problems:
        sys.exit("\n".join(["error: the IPA does not match its stage", *problems[:20]]))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("command", choices=("normalize-app", "check-ipa"))
    parser.add_argument("app", type=pathlib.Path, help="the staged Payload/NAME.app")
    parser.add_argument("ipa", type=pathlib.Path, nargs="?", help="the IPA to check")
    args = parser.parse_args()
    if args.command == "normalize-app":
        normalize(args.app)
    else:
        check(args.app, args.ipa)


if __name__ == "__main__":
    main()
