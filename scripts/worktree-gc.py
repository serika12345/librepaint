#!/usr/bin/env python3
"""List and remove unused git worktrees.

The script compares ``git worktree list --porcelain`` with the ledger written
by ``new-worktree.py`` and classifies every worktree except the main one.  The
default is a listing only.  ``--apply`` prunes missing worktrees and removes
the worktrees that are safe to delete, together with their ledger entry and
their state directory.

``--apply`` then removes two kinds of build state that no build uses any more
and that were not used for the same number of days: the shared Nix profiles of
the incremental builds that no existing worktree links to, and in the state
directory of every existing worktree the per-configuration build trees of
iOS, Android and Windows other than the most recently used one of each
platform.  A tree whose build holds its lock stays.  The listing shows them as
``unused-profile`` and ``superseded-tree``.
"""

import argparse
import glob
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import time

DEFAULT_DAYS = 3
STATE_SCAN_DEPTH = 3
CATEGORIES = ("prunable", "unregistered", "inside-repo", "eligible", "needs-review")
ACTIONABLE = ("prunable", "unregistered", "eligible")
DAY_SECONDS = 24 * 60 * 60
# The parents of the per-configuration build trees in a worktree state
# directory, and how the build locks a tree: an flock(2) on the file
# <tree>.lock, or on iOS the creation of the directory <tree>.lock.
CONFIGURATION_TREE_PARENTS = (
    (os.path.join("build", "android", "*"), "file"),
    (os.path.join("build", "windows", "x86_64"), "file"),
    (os.path.join("build-ios", "krita", "device-incremental"), "directory"),
)
CONFIGURATION_NAME = re.compile(r"^[0-9a-f]{16}$")


def load_module(module_name, filename):
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), filename)
    spec = importlib.util.spec_from_file_location(module_name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


new_worktree = load_module("new_worktree", "new-worktree.py")
ensure_links = load_module("ensure_state_links", "ensure-state-links.py")
profiles = load_module("incremental_profile", os.path.join("platform", "incremental-profile.py"))


def repository_root():
    return os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def run_git(root, arguments):
    try:
        return subprocess.run(
            ["git", "-C", root] + list(arguments),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            check=False,
        )
    except OSError as error:
        return subprocess.CompletedProcess([], 1, "", str(error))


def git_worktrees(root):
    result = run_git(root, ["worktree", "list", "--porcelain"])
    if result.returncode != 0:
        return []
    entries = []
    current = None
    for line in result.stdout.splitlines():
        if line.startswith("worktree "):
            if current is not None:
                entries.append(current)
            current = {"path": line[len("worktree ") :]}
            continue
        if current is None:
            continue
        if line.startswith("HEAD "):
            current["head"] = line[len("HEAD ") :]
        elif line.startswith("branch "):
            current["branch"] = line[len("branch ") :]
        elif line == "detached":
            current["detached"] = True
        elif line.startswith("prunable"):
            current["prunable"] = True
        elif line.startswith("locked"):
            current["locked"] = True
    if current is not None:
        entries.append(current)
    return entries


def branch_name(entry):
    ref = entry.get("branch")
    if ref and ref.startswith("refs/heads/"):
        return ref[len("refs/heads/") :]
    return None


def working_tree_state(path):
    result = run_git(path, ["status", "--porcelain"])
    if result.returncode != 0:
        return True, False
    lines = [line for line in result.stdout.splitlines() if line.strip()]
    modified = any(not line.startswith("??") for line in lines)
    untracked = any(line.startswith("??") for line in lines)
    return modified, untracked


def head_contains_pushed_commit(path, entry):
    head = entry.get("head")
    branch = branch_name(entry)
    if branch:
        result = run_git(path, ["rev-parse", "--verify", "refs/remotes/origin/%s" % branch])
        return result.returncode == 0 and result.stdout.strip() == head
    result = run_git(path, ["branch", "-r", "--contains", head or "HEAD"])
    return result.returncode == 0 and bool(result.stdout.strip())


def last_commit_time(path):
    result = run_git(path, ["log", "-1", "--format=%ct"])
    if result.returncode != 0:
        return None
    try:
        return int(result.stdout.strip())
    except ValueError:
        return None


def newest_mtime(directory, depth):
    newest = 0.0
    try:
        with os.scandir(directory) as entries:
            for entry in entries:
                try:
                    newest = max(newest, entry.stat(follow_symlinks=False).st_mtime)
                    if depth > 1 and entry.is_dir(follow_symlinks=False):
                        newest = max(newest, newest_mtime(entry.path, depth - 1))
                except OSError:
                    continue
    except OSError:
        pass
    return newest


def last_use_time(path, committed, environ=None):
    """The newer of the last commit and the newest entry near the top of the
    worktree's state directory. A build or a measurement updates files there
    long before the next commit."""
    state = ensure_links.worktree_state_dir(path, environ)
    used = newest_mtime(state, STATE_SCAN_DEPTH) if os.path.isdir(state) else 0.0
    return max(committed, used)


def processes_below(path, proc_entries):
    return [(pid, cwd) for pid, cwd in proc_entries() if ensure_links._is_within(cwd, path)]


def ledger_keys_for(ledger, worktrees):
    real_paths = {os.path.realpath(entry["path"]) for entry in worktrees}
    return [key for key in ledger if os.path.realpath(key) in real_paths]


def classify(root=None, days=DEFAULT_DAYS, environ=None, proc_entries=None, now=None):
    root = repository_root() if root is None else os.path.realpath(root)
    proc_entries = ensure_links.process_cwd_entries if proc_entries is None else proc_entries
    now = time.time() if now is None else now

    try:
        ledger = new_worktree.load_ledger(environ)
    except new_worktree.ConfigurationError:
        ledger = {}

    worktrees = git_worktrees(root)
    registered = {os.path.realpath(key) for key in ledger}
    main_root = worktrees[0]["path"] if worktrees else root
    report = {
        "repository": root,
        "main": main_root,
        "entries": [],
        "ledger": ledger_keys_for(ledger, worktrees),
    }

    for entry in worktrees[1:]:
        path = entry["path"]
        result = {
            "path": path,
            "branch": branch_name(entry),
            "category": None,
            "reasons": [],
            "hint": "",
        }

        if not os.path.isdir(path):
            result["category"] = "prunable"
        elif os.path.realpath(path) not in registered:
            result["category"] = "unregistered"
            result["hint"] = "new-worktree.py --adopt で登録するか、利用者に確認"
        elif ensure_links._is_within(path, report["main"]):
            result["category"] = "inside-repo"
            result["hint"] = "check-store-hygiene.py が違反にする"
        else:
            reasons = result["reasons"]
            modified, untracked = working_tree_state(path)
            if modified:
                reasons.append("変更あり")
            if untracked:
                reasons.append("未追跡のファイルあり")
            if not head_contains_pushed_commit(path, entry):
                reasons.append("push されていない")
            committed = last_commit_time(path)
            if committed is None:
                reasons.append("最終コミットが不明")
            elif now - last_use_time(path, committed, environ) <= days * DAY_SECONDS:
                reasons.append("最後の使用が %d 日以内" % days)
            if entry.get("locked"):
                reasons.append("ロックあり")
            blockers = processes_below(path, proc_entries)
            if blockers:
                reasons.append("プロセスあり")
            result["category"] = "needs-review" if reasons else "eligible"

        report["entries"].append(result)

    return report


def by_category(report):
    grouped = {category: [] for category in CATEGORIES}
    for entry in report["entries"]:
        grouped[entry["category"]].append(entry)
    return grouped


def format_report(report):
    lines = []
    grouped = by_category(report)
    for category in CATEGORIES:
        for entry in grouped[category]:
            line = "%s: %s" % (category, entry["path"])
            if entry["reasons"]:
                line += " (%s)" % ", ".join(entry["reasons"])
            lines.append(line)
            if entry.get("hint"):
                lines.append("  %s" % entry["hint"])
    if not lines:
        lines.append("worktree-gc: no worktrees other than the main one")
    return lines


def remove_ledger_entry(path, environ):
    target = os.path.realpath(path)

    def mutate(data):
        for key in [key for key in data if os.path.realpath(key) == target]:
            del data[key]

    new_worktree.update_ledger(environ, mutate)


def state_dir_in_use(state_dir, path, report):
    target = os.path.realpath(state_dir)
    others = [entry["path"] for entry in report["entries"] if entry["path"] != path]
    if report.get("main"):
        others.append(report["main"])
    for other in others:
        if not os.path.isdir(other):
            continue
        for name in ensure_links.STATE_NAMES:
            link = os.path.join(other, name)
            if not os.path.islink(link):
                continue
            if os.path.realpath(ensure_links._link_target(link)) == target:
                return other
    return None


def remove_state_dir(path, report, environ):
    state_dir = ensure_links.worktree_state_dir(path, environ)
    if not os.path.isdir(state_dir):
        return ""
    root = ensure_links.state_root(environ)
    if not ensure_links._is_within(state_dir, root) or os.path.realpath(state_dir) == os.path.realpath(root):
        return "kept state directory outside the state root: %s" % state_dir
    in_use = state_dir_in_use(state_dir, path, report)
    if in_use:
        return "kept state directory used by %s: %s" % (in_use, state_dir)
    try:
        shutil.rmtree(state_dir)
    except OSError as error:
        return "cannot remove state directory %s: %s" % (state_dir, error)
    return "removed state: %s" % state_dir


def remove_worktree(path, report, environ):
    result = run_git(report["repository"], ["worktree", "remove", path])
    if result.returncode != 0:
        links = [os.path.join(path, name) for name in ensure_links.STATE_NAMES]
        if not all(os.path.islink(link) for link in links):
            return ["failed: %s (%s)" % (path, (result.stderr or "").strip())]
        for link in links:
            os.unlink(link)
        result = run_git(report["repository"], ["worktree", "remove", path])
        if result.returncode != 0:
            return ["failed: %s (%s)" % (path, (result.stderr or "").strip())]

    lines = ["removed: %s" % path]
    remove_ledger_entry(path, environ)
    message = remove_state_dir(path, report, environ)
    if message:
        lines.append(message)
    return lines


def apply_report(report, environ=None):
    lines = []
    failures = 0

    prunable = [entry for entry in report["entries"] if entry["category"] == "prunable"]
    if prunable:
        result = run_git(report["repository"], ["worktree", "prune"])
        if result.returncode != 0:
            failures += 1
            lines.append("failed to prune: %s" % (result.stderr or "").strip())
        else:
            lines.extend("pruned: %s" % entry["path"] for entry in prunable)

    for entry in [entry for entry in report["entries"] if entry["category"] == "eligible"]:
        result = remove_worktree(entry["path"], report, environ)
        lines.extend(result)
        if any(line.startswith("failed:") for line in result):
            failures += 1

    return lines, failures


def tree_last_use(tree, include_lock=True):
    """The newest of the tree, its top-level entries and its lock; the build
    updates the lock file whenever it takes the lock."""
    used = newest_mtime(tree, 1)
    for path in (tree, tree + ".lock") if include_lock else (tree,):
        try:
            used = max(used, os.stat(path).st_mtime)
        except OSError:
            continue
    return used


def superseded_trees(days, now=None, environ=None):
    """(tree, last use, lock kind) of every configuration tree of an existing
    worktree that is not the most recently used tree of its platform and that
    was not used for more than days."""
    now = time.time() if now is None else now
    found = []
    for state_dir in ensure_links.existing_state_dirs(environ):
        for pattern, lock_kind in CONFIGURATION_TREE_PARENTS:
            for parent in sorted(glob.glob(os.path.join(glob.escape(state_dir), pattern))):
                if os.path.islink(parent) or not os.path.isdir(parent):
                    continue
                trees = []
                for name in os.listdir(parent):
                    tree = os.path.join(parent, name)
                    if CONFIGURATION_NAME.match(name) and os.path.isdir(tree) and not os.path.islink(tree):
                        trees.append((tree_last_use(tree), tree))
                trees.sort()
                # The most recently used tree belongs to the current configuration.
                for used, tree in trees[:-1]:
                    if now - used > days * DAY_SECONDS:
                        found.append((tree, used, lock_kind))
    return found


def remove_tree(tree, days, lock_kind):
    lock_path = tree + ".lock"
    # Taking the lock below may create the lock; only a lock that a build
    # created tells of a use.
    build_lock = lock_kind == "file" and os.path.exists(lock_path)
    if lock_kind == "directory":
        try:
            os.mkdir(lock_path)
        except FileExistsError:
            return "kept tree in use: %s" % tree
        except OSError as error:
            return "cannot remove tree %s: %s" % (tree, error)
        handle = None
    else:
        handle = profiles.acquire(lock_path, blocking=False)
        if handle is None:
            return "kept tree in use: %s" % tree
    try:
        # A build may have used the tree since the listing.
        if time.time() - tree_last_use(tree, build_lock) <= days * DAY_SECONDS:
            return "kept tree in use: %s" % tree
        shutil.rmtree(tree)
        if handle is not None:
            os.unlink(lock_path)
    except OSError as error:
        return "cannot remove tree %s: %s" % (tree, error)
    finally:
        if handle is None:
            os.rmdir(lock_path)
        else:
            handle.close()
    return "removed tree: %s" % tree


def remove_superseded_trees(days, environ=None):
    return [
        remove_tree(tree, days, lock_kind)
        for tree, _, lock_kind in superseded_trees(days, environ=environ)
    ]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apply", action="store_true", help="prune missing worktrees and remove eligible ones")
    parser.add_argument("--days", type=int, default=DEFAULT_DAYS, help="minimum age of the last use, in days")
    args = parser.parse_args(argv)

    try:
        report = classify(days=args.days)
    except new_worktree.ConfigurationError as error:
        print("worktree-gc: %s" % error, file=sys.stderr)
        return 2

    if args.apply:
        lines, failures = apply_report(report)
        # The profiles of the worktrees removed above are unused from now on.
        removed = profiles.remove_unused_profiles(args.days) + remove_superseded_trees(args.days)
        failures += sum(1 for line in removed if line.startswith("cannot remove"))
        for line in lines + removed:
            print(line)
        return 1 if failures else 0

    for line in format_report(report):
        print(line)
    now = time.time()
    for directory, used in profiles.unused_profiles(args.days, now):
        print("unused-profile: %s (最後の使用から %d 日)" % (directory, (now - used) // DAY_SECONDS))
    for tree, used, _ in superseded_trees(args.days, now):
        print("superseded-tree: %s (最後の使用から %d 日)" % (tree, (now - used) // DAY_SECONDS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
