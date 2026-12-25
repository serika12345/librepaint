#!/usr/bin/env python3
"""Keep mutable build state outside the repository.

The repository root's ``build``, ``.cache``, ``logs`` and ``build-ios``
entries are symbolic links into ``$LIBREPAINT_STATE_ROOT/<worktree>-<hash>/``.
A ``path:`` flake copies the whole repository root into the Nix store, so the
entries must not be real directories.

The worktree's state directory also holds ``source``, a symbolic link back to
the worktree.  The incremental builds configure CMake through that link and
place their build trees in the same state directory, so the relative path from
a build tree to the sources is the same in every worktree.  The compiler cache
sets ``CCACHE_BASEDIR`` to the state root and shares one cache directory per
platform, ``$LIBREPAINT_STATE_ROOT/ccache/<platform>``, among all worktrees.
The Android platforms also share the Gradle and Android user homes and the key
that signs the test packages, below ``$LIBREPAINT_STATE_ROOT/android``.

Without arguments the script creates missing links and refuses to touch real
directories.  ``--migrate`` moves real directories into the state root and
replaces them with links.  ``--check`` reports real directories without
changing anything.  ``--print-environment <platform>`` creates the links and
prints the shell assignments of the shared caches and the source link.
"""

import argparse
import contextlib
import fcntl
import hashlib
import os
import re
import shlex
import subprocess
import sys

STATE_NAMES = ("build", ".cache", "logs", "build-ios")
SOURCE_LINK_NAME = "source"
CCACHE_DIRECTORY = "ccache"
# Gradle and the Android tools lock their user homes, so concurrent builds of
# several worktrees can use one.
ANDROID_DIRECTORY = "android"
# The size limit written into a new shared cache; ccache's own default of 5 GB
# holds less than one native build with debug information.
CCACHE_MAX_SIZES = {"native": "40G"}
DEFAULT_CCACHE_MAX_SIZE = "20G"
PLATFORM_NAME = re.compile(r"^[a-z0-9][a-z0-9_-]*$")
DEFAULT_STATE_ROOT = "~/.local/state/librepaint"


class ConfigurationError(Exception):
    """Invalid configuration, reported with exit code 2."""


def repository_root():
    return os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def state_root(environ=None):
    environ = os.environ if environ is None else environ
    expanded = os.path.expanduser(environ.get("LIBREPAINT_STATE_ROOT", DEFAULT_STATE_ROOT))
    if not os.path.isabs(expanded):
        raise ConfigurationError(
            "LIBREPAINT_STATE_ROOT must be an absolute path: %s" % expanded
        )
    return os.path.normpath(expanded)


def worktree_state_dir(root, environ=None):
    real = os.path.realpath(root)
    digest = hashlib.sha256(real.encode("utf-8")).hexdigest()[:8]
    return os.path.join(state_root(environ), "%s-%s" % (os.path.basename(real), digest))


def state_path(root, name, environ=None):
    return os.path.join(worktree_state_dir(root, environ), name)


def _is_within(path, base):
    try:
        path = os.path.realpath(path)
        base = os.path.realpath(base)
        return os.path.commonpath([path, base]) == base
    except (OSError, ValueError):
        return False


def git_worktrees(root):
    try:
        result = subprocess.run(
            ["git", "-C", root, "worktree", "list", "--porcelain"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            check=False,
        )
    except OSError:
        return []
    if result.returncode != 0:
        return []
    return [
        line[len("worktree ") :]
        for line in result.stdout.splitlines()
        if line.startswith("worktree ")
    ]


def checked_roots(root):
    roots = [root]
    claude_worktrees = os.path.join(root, ".claude", "worktrees")
    if os.path.isdir(claude_worktrees):
        for name in sorted(os.listdir(claude_worktrees)):
            roots.append(os.path.join(claude_worktrees, name))
    roots.extend(git_worktrees(root))
    unique = []
    seen = set()
    for candidate in roots:
        real = os.path.realpath(candidate)
        if real in seen:
            continue
        seen.add(real)
        unique.append(candidate)
    return unique


def check_roots(root):
    violations = []
    for worktree in checked_roots(root):
        for name in STATE_NAMES:
            path = os.path.join(worktree, name)
            if os.path.isdir(path) and not os.path.islink(path):
                violations.append(path)
    return violations


def parse_lsof_cwd(text):
    # lsof -F emits "p<pid>" per process followed by "n<path>" lines.
    entries = []
    pid = None
    for line in text.splitlines():
        if line.startswith("p"):
            try:
                pid = int(line[1:])
            except ValueError:
                pid = None
        elif line.startswith("n") and pid is not None:
            entries.append((pid, line[1:]))
    return entries


def proc_cwd_entries(proc_root="/proc"):
    entries = []
    try:
        names = os.listdir(proc_root)
    except OSError:
        return entries
    for name in names:
        if not name.isdigit():
            continue
        link = os.path.join(proc_root, name, "cwd")
        try:
            cwd = os.readlink(link)
        except OSError:
            continue
        entries.append((int(name), cwd))
    return entries


def lsof_cwd_entries():
    try:
        result = subprocess.run(
            ["lsof", "-a", "-d", "cwd", "-F", "pn"],
            capture_output=True,
            text=True,
            timeout=30,
        )
    except (OSError, subprocess.SubprocessError) as error:
        print(
            "warning: cannot list working directories: %s" % error,
            file=sys.stderr,
        )
        return []
    return parse_lsof_cwd(result.stdout)


def process_cwd_entries(proc_root="/proc"):
    # /proc exists on Linux; macOS has no /proc and uses lsof.
    if os.path.isdir(proc_root):
        return proc_cwd_entries(proc_root)
    return lsof_cwd_entries()


@contextlib.contextmanager
def exclusive_lock(path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "a", encoding="utf-8") as handle:
        fcntl.flock(handle, fcntl.LOCK_EX)
        try:
            yield
        finally:
            fcntl.flock(handle, fcntl.LOCK_UN)


def nearest_existing(path):
    current = os.path.abspath(path)
    while not os.path.exists(current):
        parent = os.path.dirname(current)
        if parent == current:
            break
        current = parent
    return current


def _fail(message):
    print(message, file=sys.stderr)
    raise SystemExit(1)


def _link_target(link):
    destination = os.readlink(link)
    if not os.path.isabs(destination):
        destination = os.path.normpath(os.path.join(os.path.dirname(link), destination))
    return destination


def migrate_name(root, name, proc_entries, quiet=False, environ=None):
    link = os.path.join(root, name)
    target = state_path(root, name, environ)
    root_state = state_root(environ)
    with exclusive_lock(os.path.join(root_state, ".lock")):
        # A process working below the link would keep using the moved directory.
        blockers = [(pid, cwd) for pid, cwd in proc_entries() if _is_within(cwd, link)]
        if blockers:
            lines = ["processes have a working directory under %s:" % link]
            lines.extend("  %d %s" % (pid, cwd) for pid, cwd in blockers)
            _fail("\n".join(lines))
        if os.path.isdir(target) and os.listdir(target):
            _fail("state directory already exists and is not empty: %s" % target)
        source_device = os.stat(link).st_dev
        ancestor = nearest_existing(target)
        if os.stat(ancestor).st_dev != source_device:
            _fail(
                "refusing to migrate across filesystems: %s -> %s" % (link, target)
            )
        os.makedirs(os.path.dirname(target), exist_ok=True)
        if os.path.lexists(target):
            os.rmdir(target)
        os.rename(link, target)
        try:
            os.symlink(target, link)
        except OSError as error:
            os.rename(target, link)
            _fail("cannot create symbolic link %s: %s" % (link, error))
    if not quiet:
        print("migrated %s -> %s" % (link, target))


def ensure_name(root, name, migrate=False, proc_entries=process_cwd_entries, quiet=False, environ=None):
    link = os.path.join(root, name)
    target = state_path(root, name, environ)

    if os.path.islink(link):
        destination = _link_target(link)
        if os.path.isdir(destination):
            return
        if os.path.isfile(destination):
            _fail("%s points to a regular file: %s" % (link, destination))
        os.makedirs(destination, exist_ok=True)
        if not quiet:
            print("created %s for the dangling link %s" % (destination, link))
        return

    if os.path.isdir(link):
        if not migrate:
            _fail(
                "state directory is a real directory: %s\n"
                "run: python3 scripts/ensure-state-links.py --migrate" % link
            )
        migrate_name(root, name, proc_entries, quiet=quiet, environ=environ)
        return

    if os.path.lexists(link):
        _fail("%s exists and is not a directory" % link)

    os.makedirs(target, exist_ok=True)
    os.symlink(target, link)
    if not quiet:
        print("linked %s -> %s" % (link, target))


def source_link_path(root, environ=None):
    # The physical state directory: the build trees are configured through
    # their physical paths, and the relative path from them to this link must
    # not pass through another symbolic link.
    return os.path.join(
        os.path.realpath(worktree_state_dir(root, environ)), SOURCE_LINK_NAME
    )


def ensure_source_link(root, quiet=False, environ=None):
    link = source_link_path(root, environ)
    worktree = os.path.realpath(root)
    for _attempt in range(2):
        if os.path.islink(link):
            if os.path.realpath(_link_target(link)) == worktree:
                return
            _fail("%s points to another worktree: %s" % (link, _link_target(link)))
        if os.path.lexists(link):
            _fail("%s exists and is not a symbolic link" % link)
        os.makedirs(os.path.dirname(link), exist_ok=True)
        try:
            os.symlink(worktree, link)
        except FileExistsError:
            # Another process created it at the same time; check its target.
            continue
        if not quiet:
            print("linked %s -> %s" % (link, worktree))
        return


def existing_state_dirs(environ=None):
    """The state directories whose source link points to an existing
    worktree."""
    try:
        entries = sorted(os.scandir(os.path.realpath(state_root(environ))), key=lambda entry: entry.name)
    except FileNotFoundError:
        return []
    found = []
    for entry in entries:
        if not entry.is_dir(follow_symlinks=False):
            continue
        source = os.path.join(entry.path, SOURCE_LINK_NAME)
        if os.path.islink(source) and os.path.isdir(source):
            found.append(entry.path)
    return found


def build_environment(root, platform_name, environ=None):
    """The shell assignments that let worktrees share their caches."""
    if not PLATFORM_NAME.match(platform_name):
        raise ConfigurationError("invalid platform name: %s" % platform_name)
    shared_root = os.path.realpath(state_root(environ))
    assignments = [
        ("LIBREPAINT_SOURCE_LINK", source_link_path(root, environ)),
        ("CCACHE_DIR", os.path.join(shared_root, CCACHE_DIRECTORY, platform_name)),
        ("CCACHE_BASEDIR", shared_root),
        ("CCACHE_NOHASHDIR", "true"),
        ("CCACHE_COMPILERCHECK", "content"),
    ]
    if platform_name == "android" or platform_name.startswith("android-"):
        android_root = os.path.join(shared_root, ANDROID_DIRECTORY)
        assignments += [
            ("GRADLE_USER_HOME", os.path.join(android_root, "gradle")),
            ("ANDROID_USER_HOME", os.path.join(android_root, "user-home")),
            ("LIBREPAINT_ANDROID_TEST_SIGNING_DIR", os.path.join(android_root, "test-signing")),
        ]
    return assignments


def ensure_ccache_directory(directory, platform_name):
    """Create a shared cache with its size limit; keep an existing limit."""
    os.makedirs(directory, exist_ok=True)
    configuration = os.path.join(directory, "ccache.conf")
    if os.path.exists(configuration):
        return
    size = CCACHE_MAX_SIZES.get(platform_name, DEFAULT_CCACHE_MAX_SIZE)
    try:
        with open(configuration, "x", encoding="utf-8") as handle:
            handle.write("max_size = %s\n" % size)
    except FileExistsError:
        pass


def ensure_repository(root=None, migrate=False, quiet=False, proc_entries=process_cwd_entries, environ=None):
    root = repository_root() if root is None else root
    for name in STATE_NAMES:
        ensure_name(
            root,
            name,
            migrate=migrate,
            proc_entries=proc_entries,
            quiet=quiet,
            environ=environ,
        )
    ensure_source_link(root, quiet=quiet, environ=environ)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--migrate", action="store_true", help="move real directories into the state root")
    mode.add_argument("--check", action="store_true", help="report real directories without changing anything")
    mode.add_argument(
        "--print-environment",
        metavar="PLATFORM",
        help="create the links and print the shared compiler cache assignments",
    )
    parser.add_argument("--quiet", action="store_true", help="only print errors")
    args = parser.parse_args(argv)

    try:
        state_root()
        if args.print_environment is not None:
            assignments = build_environment(repository_root(), args.print_environment)
    except ConfigurationError as error:
        print("error: %s" % error, file=sys.stderr)
        return 2

    root = repository_root()

    if args.print_environment is not None:
        ensure_repository(root, quiet=True)
        ensure_ccache_directory(dict(assignments)["CCACHE_DIR"], args.print_environment)
        for name, value in assignments:
            print("export %s=%s" % (name, shlex.quote(value)))
        return 0

    if args.check:
        violations = check_roots(root)
        for path in violations:
            print("real state directory: %s" % path, file=sys.stderr)
        if violations:
            print(
                "run: python3 scripts/ensure-state-links.py --migrate "
                "while no build is running",
                file=sys.stderr,
            )
            return 1
        return 0

    ensure_repository(root, migrate=args.migrate, quiet=args.quiet)
    return 0


if __name__ == "__main__":
    sys.exit(main())
