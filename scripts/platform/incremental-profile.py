#!/usr/bin/env python3
"""Share the pinned Nix development profiles of the incremental builds.

usage: incremental-profile.py <platform> <flake-shell>

The incremental builds of iOS, Android and Windows run in a Nix development
shell pinned to a profile, so an ordinary source edit does not evaluate the
flake again.  The profile depends only on the repository files that the Nix
expressions read, which nix-input-files.py lists, and on the shell name.  It
is kept once per platform and fingerprint of those inputs, as
``$LIBREPAINT_STATE_ROOT/nix-profiles/<platform>/<fingerprint>/profile``, so a
worktree whose inputs match those of another worktree uses the existing
profile without an evaluation.

The script prints the path of the profile for the worktree that contains the
script.  When the profile does not exist, the script creates
it with ``nix develop --profile``; an exclusive lock on ``<fingerprint>.lock``
lets one process create it while the others wait.  Every call updates the
``last-use`` file of the profile and points the link
``<worktree state directory>/nix-profiles/<platform>`` at the profile.
worktree-gc.py removes the profiles that no existing worktree links to and
that were not used for its number of days.
"""

import argparse
import fcntl
import hashlib
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

PROFILES_DIRECTORY = "nix-profiles"
LAST_USE_FILE = "last-use"
LOCK_SUFFIX = ".lock"
FINGERPRINT_SCHEMA = 3
DAY_SECONDS = 24 * 60 * 60
# A profile that retains the repository source would copy the source tree
# into the Nix store after every edit.
SOURCE_SUFFIXES = ("-librepaint-source", "-librepaint-policy-source", "-krita-ios-source")


def load_module(module_name, *parts):
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), *parts)
    spec = importlib.util.spec_from_file_location(module_name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


ensure_links = load_module("ensure_state_links", "..", "ensure-state-links.py")
nix_inputs = load_module("nix_input_files", "nix-input-files.py")


class ProfileError(Exception):
    """A profile that the builds must not use, reported with exit code 1."""


def repository_root():
    return os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))


def profiles_root(environ=None):
    return os.path.join(os.path.realpath(ensure_links.state_root(environ)), PROFILES_DIRECTORY)


def file_digest(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fingerprint(root, flake_shell):
    """Hash the shell name and every input file by its path relative to the
    worktree, so that worktrees with the same inputs get the same value."""
    root = os.path.realpath(root)
    digest = hashlib.sha256()
    digest.update(("schema=%d\nshell=%s\n" % (FINGERPRINT_SCHEMA, flake_shell)).encode("utf-8"))
    for path in nix_inputs.input_files(Path(root)):
        relative = os.path.relpath(str(path), root)
        digest.update(("%s  %s\n" % (file_digest(path), relative)).encode("utf-8"))
    return digest.hexdigest()


def acquire(path, blocking=True, wait_message=None):
    """Lock path exclusively and return the open file; return None when
    blocking is false and another process holds the lock.

    The cleanup deletes a lock file while it holds the lock, so a process that
    waited on the deleted file locks the file at the path again."""
    while True:
        handle = open(path, "a", encoding="utf-8")
        try:
            fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            if not blocking:
                handle.close()
                return None
            if wait_message:
                print(wait_message, file=sys.stderr)
                wait_message = None
            fcntl.flock(handle, fcntl.LOCK_EX)
        try:
            current = os.stat(path)
        except FileNotFoundError:
            current = None
        if current is not None and os.path.samestat(current, os.fstat(handle.fileno())):
            return handle
        handle.close()


def create_profile(root, platform, flake_shell, profile):
    print("creating pinned %s incremental environment: %s" % (platform, profile), file=sys.stderr)
    # Standard output carries only the printed profile path.
    subprocess.run(
        ["nix", "develop", ".#" + flake_shell, "--profile", profile, "--command", "true"],
        cwd=root,
        stdout=sys.stderr,
        check=True,
    )
    subprocess.run(
        ["nix", "profile", "wipe-history", "--profile", profile],
        cwd=root,
        stdout=subprocess.DEVNULL,
        check=True,
    )


def check_source_references(profile):
    result = subprocess.run(
        ["nix-store", "--query", "--requisites", profile],
        stdout=subprocess.PIPE,
        text=True,
        check=True,
    )
    for reference in result.stdout.splitlines():
        if os.path.basename(reference).endswith(SOURCE_SUFFIXES):
            raise ProfileError("incremental environment retains repository source: %s" % reference)


def touch(path):
    with open(path, "a", encoding="utf-8"):
        pass
    os.utime(path, None)


def point_link(link, target):
    if os.path.islink(link) and os.readlink(link) == target:
        return
    os.makedirs(os.path.dirname(link), exist_ok=True)
    temporary = "%s.%d.tmp" % (link, os.getpid())
    if os.path.lexists(temporary):
        os.unlink(temporary)
    os.symlink(target, temporary)
    os.replace(temporary, link)


def ensure_profile(root, platform, flake_shell, environ=None):
    """Return the profile for the current inputs of the worktree at root,
    creating it when it does not exist."""
    if not ensure_links.PLATFORM_NAME.match(platform):
        raise ensure_links.ConfigurationError("invalid platform name: %s" % platform)
    # The source link of the state directory marks the worktree as existing
    # for the cleanup of the profiles.
    ensure_links.ensure_repository(root, quiet=True, environ=environ)
    directory = os.path.join(profiles_root(environ), platform, fingerprint(root, flake_shell))
    profile = os.path.join(directory, "profile")
    os.makedirs(os.path.dirname(directory), exist_ok=True)
    handle = acquire(
        directory + LOCK_SUFFIX,
        wait_message="waiting for another process to create the profile: %s" % profile,
    )
    try:
        if not os.path.exists(profile):
            os.makedirs(directory, exist_ok=True)
            create_profile(root, platform, flake_shell, profile)
        check_source_references(profile)
        touch(os.path.join(directory, LAST_USE_FILE))
        state_dir = os.path.realpath(ensure_links.worktree_state_dir(root, environ))
        point_link(os.path.join(state_dir, PROFILES_DIRECTORY, platform), directory)
    finally:
        handle.close()
    return profile


def linked_profiles(environ=None):
    """The profile directories that the state directory of an existing
    worktree links to."""
    linked = set()
    for state_dir in ensure_links.existing_state_dirs(environ):
        links = os.path.join(state_dir, PROFILES_DIRECTORY)
        try:
            names = os.listdir(links)
        except OSError:
            continue
        for name in names:
            link = os.path.join(links, name)
            if os.path.islink(link):
                linked.add(os.path.realpath(link))
    return linked


def last_use(directory):
    for path in (os.path.join(directory, LAST_USE_FILE), directory):
        try:
            return os.stat(path).st_mtime
        except OSError:
            continue
    return 0.0


def unused_profiles(days, now=None, environ=None):
    """(directory, last use) of every profile that no existing worktree links
    to and that was not used for more than days."""
    now = time.time() if now is None else now
    base = profiles_root(environ)
    linked = linked_profiles(environ)
    unused = []
    try:
        platforms = sorted(os.listdir(base))
    except FileNotFoundError:
        return unused
    for platform in platforms:
        platform_dir = os.path.join(base, platform)
        if os.path.islink(platform_dir) or not os.path.isdir(platform_dir):
            continue
        for name in sorted(os.listdir(platform_dir)):
            directory = os.path.join(platform_dir, name)
            if name.endswith(LOCK_SUFFIX) or os.path.islink(directory) or not os.path.isdir(directory):
                continue
            if os.path.realpath(directory) in linked:
                continue
            used = last_use(directory)
            if now - used > days * DAY_SECONDS:
                unused.append((directory, used))
    return unused


def remove_profile(directory, days, environ=None):
    lock_path = directory + LOCK_SUFFIX
    handle = acquire(lock_path, blocking=False)
    if handle is None:
        return "kept profile in use: %s" % directory
    try:
        # A worktree may have used the profile since the listing.
        if (
            os.path.realpath(directory) in linked_profiles(environ)
            or time.time() - last_use(directory) <= days * DAY_SECONDS
        ):
            return "kept profile in use: %s" % directory
        shutil.rmtree(directory)
        os.unlink(lock_path)
    except OSError as error:
        return "cannot remove profile %s: %s" % (directory, error)
    finally:
        handle.close()
    return "removed profile: %s" % directory


def remove_unused_profiles(days, environ=None):
    return [
        remove_profile(directory, days, environ)
        for directory, _ in unused_profiles(days, environ=environ)
    ]


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("platform", help="platform name, such as android or windows")
    parser.add_argument("flake_shell", help="development shell of the flake")
    args = parser.parse_args(argv)
    try:
        profile = ensure_profile(repository_root(), args.platform, args.flake_shell)
    except ensure_links.ConfigurationError as error:
        print("error: %s" % error, file=sys.stderr)
        return 2
    except ProfileError as error:
        print("error: %s" % error, file=sys.stderr)
        return 1
    except subprocess.CalledProcessError as error:
        return error.returncode or 1
    print(profile)
    return 0


if __name__ == "__main__":
    sys.exit(main())
