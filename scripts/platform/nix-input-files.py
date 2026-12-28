#!/usr/bin/env python3
"""List the repository files that the Nix expressions of the flake can read.

The incremental environments are Nix development shells that the build
scripts pin to a profile.  A pinned profile is evaluated again only when one of
its inputs changed, so the inputs have to cover every file that an expression
reads, also outside nix/<platform>: a shared expression, a patch or a JSON
manifest.

The list starts at flake.nix and follows the relative path literals of every
Nix file it reaches.  A literal that names a directory adds the files below it.
Literals that name the repository root or one of its parents are the product
source, which the shells must not depend on, and are left out.  The list is a
superset: it also holds the files of the other platforms.

  nix-input-files.py [--root ROOT] [--null]
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import sys
from typing import Iterable, List, Set

PATH_LITERAL = re.compile(r"(?<![\w.$/}])(\.\.?/[A-Za-z0-9._+\-/]*)")
SKIPPED_DIRECTORIES = {".git", "build", "build-ios", ".cache", "logs", "__pycache__", ".direnv"}


def files_below(directory: Path) -> Iterable[Path]:
    for parent, children, names in os.walk(directory):
        children[:] = sorted(
            child
            for child in children
            if child not in SKIPPED_DIRECTORIES and not Path(parent, child).is_symlink()
        )
        for name in sorted(names):
            path = Path(parent, name)
            if path.is_file():
                yield path


def input_files(root: Path) -> List[Path]:
    root = root.resolve()
    found: Set[Path] = set()
    pending = [root / "flake.nix", root / "flake.lock"]
    while pending:
        path = pending.pop()
        if path in found or not path.is_file():
            continue
        found.add(path)
        if path.suffix != ".nix":
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        # Comments may name paths that the expression does not read.
        text = re.sub(r"#[^\n]*", "", text)
        for literal in PATH_LITERAL.findall(text):
            target = Path(os.path.normpath(path.parent / literal.rstrip("/")))
            if target == root or root.is_relative_to(target) or not target.is_relative_to(root):
                continue
            if target.relative_to(root).parts[0] in SKIPPED_DIRECTORIES:
                continue
            if target.is_dir() and not target.is_symlink():
                pending.extend(files_below(target))
            elif target.is_file():
                pending.append(target)
    return sorted(found)


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--null", action="store_true", help="separate the paths with NUL")
    args = parser.parse_args(argv)
    separator = "\0" if args.null else "\n"
    root = args.root.resolve()
    sys.stdout.write("".join(f"{path.relative_to(root)}{separator}" for path in input_files(root)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
