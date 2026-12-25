import fcntl
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

SCRIPTS = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DAY_SECONDS = 24 * 60 * 60

FAKE_NIX = """#!%s
import os
import sys
import time
import uuid

arguments = sys.argv[1:]
if arguments[:1] == ["develop"] and "--profile" in arguments:
    with open(os.environ["FAKE_NIX_LOG"], "a", encoding="utf-8") as handle:
        handle.write(" ".join(arguments) + "\\n")
    time.sleep(float(os.environ.get("FAKE_NIX_DELAY", "0")))
    profile = arguments[arguments.index("--profile") + 1]
    store = os.environ["FAKE_NIX_STORE"]
    os.makedirs(store, exist_ok=True)
    output = os.path.join(store, uuid.uuid4().hex + "-environment")
    open(output, "w", encoding="utf-8").close()
    os.symlink(output, profile + "-1-link")
    os.symlink(os.path.basename(profile) + "-1-link", profile)
elif arguments[:2] != ["profile", "wipe-history"]:
    sys.exit("unexpected nix call: %%s" %% arguments)
"""

FAKE_NIX_STORE = """#!%s
import os
import sys

print(os.path.realpath(sys.argv[-1]))
"""


def load(module_name, *parts):
    spec = importlib.util.spec_from_file_location(module_name, os.path.join(SCRIPTS, *parts))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


ensure_links = load("ensure_state_links", "ensure-state-links.py")


class ProfileCase(unittest.TestCase):
    def setUp(self):
        # The scripts print resolved paths; /tmp is a symlink to /private/tmp on macOS.
        self.tmp = os.path.realpath(tempfile.mkdtemp(prefix="incremental-profile-"))
        self.addCleanup(shutil.rmtree, self.tmp)
        self.state = os.path.join(self.tmp, "state")
        self.log = os.path.join(self.tmp, "nix.log")
        bin_dir = os.path.join(self.tmp, "bin")
        os.makedirs(bin_dir)
        for name, text in (("nix", FAKE_NIX), ("nix-store", FAKE_NIX_STORE)):
            path = os.path.join(bin_dir, name)
            with open(path, "w", encoding="utf-8") as handle:
                handle.write(text % sys.executable)
            os.chmod(path, 0o755)
        self.env = dict(os.environ)
        self.env.update(
            {
                "LIBREPAINT_STATE_ROOT": self.state,
                "PATH": bin_dir + os.pathsep + os.environ.get("PATH", ""),
                "FAKE_NIX_LOG": self.log,
                "FAKE_NIX_STORE": os.path.join(self.tmp, "store"),
                "GIT_CONFIG_GLOBAL": os.devnull,
                "GIT_CONFIG_SYSTEM": os.devnull,
            }
        )

    def worktree(self, *parts, inputs="{ }\n"):
        root = os.path.join(self.tmp, *parts)
        os.makedirs(os.path.join(root, "scripts", "platform"))
        os.makedirs(os.path.join(root, "nix"))
        for name in ("ensure-state-links.py", "worktree-gc.py", "new-worktree.py"):
            shutil.copy2(os.path.join(SCRIPTS, name), os.path.join(root, "scripts"))
        for name in ("incremental-profile.py", "nix-input-files.py"):
            shutil.copy2(os.path.join(SCRIPTS, "platform", name), os.path.join(root, "scripts", "platform"))
        for name, text in (
            ("flake.nix", "{ outputs = _: import ./nix/shell.nix; }\n"),
            ("flake.lock", "{}\n"),
            (os.path.join("nix", "shell.nix"), inputs),
        ):
            with open(os.path.join(root, name), "w", encoding="utf-8") as handle:
                handle.write(text)
        return root

    def set_inputs(self, root, inputs):
        with open(os.path.join(root, "nix", "shell.nix"), "w", encoding="utf-8") as handle:
            handle.write(inputs)

    def start(self, root, env=None):
        environment = dict(self.env)
        environment.update(env or {})
        return subprocess.Popen(
            [sys.executable, os.path.join(root, "scripts", "platform", "incremental-profile.py"),
             "windows", "librepaint-windows"],
            env=environment,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )

    def ensure(self, root):
        process = self.start(root)
        output, errors = process.communicate(timeout=60)
        self.assertEqual(process.returncode, 0, errors)
        return output.strip()

    def evaluations(self):
        if not os.path.exists(self.log):
            return []
        with open(self.log, encoding="utf-8") as handle:
            return handle.read().splitlines()

    def linked_profile(self, root):
        link = os.path.join(ensure_links.worktree_state_dir(root, self.env), "nix-profiles", "windows")
        return os.path.realpath(link)


class SharedProfileTest(ProfileCase):
    def test_worktrees_with_the_same_inputs_share_one_profile(self):
        primary = self.worktree("repo")
        secondary = self.worktree("repo-wt", "feature")
        profile = self.ensure(primary)
        self.assertEqual(self.ensure(secondary), profile)
        self.assertEqual(len(self.evaluations()), 1)
        self.assertTrue(profile.startswith(os.path.join(self.state, "nix-profiles", "windows") + os.sep))
        for root in (primary, secondary):
            self.assertEqual(self.linked_profile(root), os.path.dirname(profile))

        changed = self.worktree("repo-wt", "update", inputs="{ changed = true; }\n")
        self.assertNotEqual(self.ensure(changed), profile)
        self.assertEqual(len(self.evaluations()), 2)

    def test_concurrent_first_use_creates_the_profile_once(self):
        roots = [self.worktree("repo"), self.worktree("repo-wt", "feature")]
        processes = [self.start(root, {"FAKE_NIX_DELAY": "1"}) for root in roots]
        results = [process.communicate(timeout=60) for process in processes]
        for process, (_, errors) in zip(processes, results):
            self.assertEqual(process.returncode, 0, errors)
        self.assertEqual(results[0][0], results[1][0])
        self.assertEqual(len(self.evaluations()), 1)


class CleanupTest(ProfileCase):
    """worktree-gc.py --apply removes only build state that no build uses."""

    def setUp(self):
        super().setUp()
        self.repo = self.worktree("repo")
        subprocess.run(["git", "init", "--quiet", self.repo], env=self.env, check=True)

    def age(self, path, days):
        stamp = time.time() - days * DAY_SECONDS
        paths = [path]
        if os.path.isdir(path) and not os.path.islink(path):
            paths += [os.path.join(path, name) for name in os.listdir(path)]
        for current in paths:
            os.utime(current, (stamp, stamp), follow_symlinks=False)

    def apply(self):
        result = subprocess.run(
            [sys.executable, os.path.join(self.repo, "scripts", "worktree-gc.py"), "--apply"],
            cwd=self.repo,
            env=self.env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_unused_profiles_are_removed(self):
        replaced = os.path.dirname(self.ensure(self.repo))
        self.set_inputs(self.repo, "{ version = 2; }\n")
        current = os.path.dirname(self.ensure(self.repo))
        gone_root = self.worktree("repo-wt", "gone", inputs="{ version = 3; }\n")
        gone = os.path.dirname(self.ensure(gone_root))
        recent_root = self.worktree("repo-wt", "recent", inputs="{ version = 4; }\n")
        recent = os.path.dirname(self.ensure(recent_root))
        shutil.rmtree(gone_root)
        shutil.rmtree(recent_root)
        for directory in (replaced, current, gone):
            self.age(os.path.join(directory, "last-use"), 10)

        self.apply()
        self.assertFalse(os.path.exists(replaced))
        self.assertFalse(os.path.exists(gone))
        self.assertTrue(os.path.exists(os.path.join(current, "profile")))
        self.assertTrue(os.path.exists(os.path.join(recent, "profile")))

    def tree(self, relative_parent, name, days):
        state = os.path.realpath(ensure_links.worktree_state_dir(self.repo, self.env))
        path = os.path.join(state, relative_parent, name)
        os.makedirs(os.path.join(path, "CMakeFiles"))
        with open(os.path.join(path, ".ninja_log"), "w", encoding="utf-8") as handle:
            handle.write("log\n")
        self.age(path, days)
        return path

    def test_superseded_configuration_trees_are_removed(self):
        subprocess.run(
            [sys.executable, os.path.join(self.repo, "scripts", "ensure-state-links.py"), "--quiet"],
            env=self.env,
            check=True,
        )
        android = os.path.join("build", "android", "arm64-v8a")
        ios = os.path.join("build-ios", "krita", "device-incremental")
        current = self.tree(android, "a" * 16, 10)
        superseded = self.tree(android, "b" * 16, 20)
        locked = self.tree(android, "c" * 16, 20)
        ios_current = self.tree(ios, "d" * 16, 10)
        ios_building = self.tree(ios, "e" * 16, 20)
        os.mkdir(ios_building + ".lock")
        self.age(ios_building + ".lock", 20)
        ios_superseded = self.tree(ios, "f" * 16, 20)

        with open(locked + ".lock", "a", encoding="utf-8") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            self.age(locked + ".lock", 20)
            self.apply()

        self.assertFalse(os.path.exists(superseded))
        self.assertFalse(os.path.exists(ios_superseded))
        for kept in (current, locked, ios_current, ios_building):
            self.assertTrue(os.path.isdir(kept), kept)


if __name__ == "__main__":
    unittest.main()
