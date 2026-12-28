import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

SCRIPTS = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOCK_LIBRARY = os.path.join(SCRIPTS, "platform", "build-tree-lock.sh")


class TemporaryCase(unittest.TestCase):
    def setUp(self):
        # The scripts print resolved paths; /tmp is a symlink to /private/tmp on macOS.
        self.tmp = os.path.realpath(tempfile.mkdtemp(prefix="shared-build-cache-"))
        self.addCleanup(shutil.rmtree, self.tmp)
        self.state = os.path.join(self.tmp, "state")
        self.env = dict(os.environ, LIBREPAINT_STATE_ROOT=self.state)


class BuildEnvironmentTest(TemporaryCase):
    """Worktrees share the compiler cache and see the sources at one relative path."""

    def worktree(self, *parts):
        root = os.path.join(self.tmp, *parts)
        os.makedirs(os.path.join(root, "scripts"))
        shutil.copy2(os.path.join(SCRIPTS, "ensure-state-links.py"), os.path.join(root, "scripts"))
        return root

    def environment(self, root, platform="native"):
        result = subprocess.run(
            [sys.executable, os.path.join(root, "scripts", "ensure-state-links.py"),
             "--print-environment", platform],
            env=self.env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        values = {}
        for line in result.stdout.splitlines():
            self.assertTrue(line.startswith("export "), line)
            name, _, value = line[len("export "):].partition("=")
            values[name] = value.strip("'")
        return values

    def test_worktrees_share_the_cache_and_the_relative_source_path(self):
        primary = self.worktree("repo")
        secondary = self.worktree("repo-wt", "feature")
        first = self.environment(primary)
        second = self.environment(secondary)

        for name in ("CCACHE_DIR", "CCACHE_BASEDIR", "CCACHE_NOHASHDIR", "CCACHE_COMPILERCHECK"):
            self.assertEqual(first[name], second[name], name)
        self.assertEqual(first["CCACHE_DIR"], os.path.join(self.state, "ccache", "native"))
        self.assertEqual(first["CCACHE_BASEDIR"], self.state)

        relative_paths = set()
        for root, values in ((primary, first), (secondary, second)):
            link = values["LIBREPAINT_SOURCE_LINK"]
            self.assertTrue(os.path.islink(link))
            self.assertEqual(os.path.realpath(link), root)
            build_tree = os.path.join(os.path.realpath(os.path.join(root, "build")), "tdd-linux")
            self.assertTrue(build_tree.startswith(self.state + os.sep))
            relative_paths.add(os.path.relpath(link, build_tree))
        self.assertEqual(relative_paths, {os.path.join("..", "..", "source")})

    def test_platforms_have_separate_caches(self):
        root = self.worktree("repo")
        self.assertEqual(
            self.environment(root, "android-x86_64")["CCACHE_DIR"],
            os.path.join(self.state, "ccache", "android-x86_64"),
        )

    def test_android_platforms_share_the_gradle_and_android_homes(self):
        primary = self.worktree("repo")
        secondary = self.worktree("repo-wt", "feature")
        android_root = os.path.join(self.state, "android")
        expected = {
            "GRADLE_USER_HOME": os.path.join(android_root, "gradle"),
            "ANDROID_USER_HOME": os.path.join(android_root, "user-home"),
            "LIBREPAINT_ANDROID_TEST_SIGNING_DIR": os.path.join(android_root, "test-signing"),
        }
        for root in (primary, secondary):
            for platform in ("android", "android-x86_64"):
                values = self.environment(root, platform)
                for name, path in expected.items():
                    self.assertEqual(values[name], path, (root, platform, name))
        self.assertNotIn("GRADLE_USER_HOME", self.environment(primary, "windows"))

    def test_new_cache_gets_a_size_limit_and_keeps_a_changed_one(self):
        root = self.worktree("repo")
        configuration = os.path.join(self.environment(root)["CCACHE_DIR"], "ccache.conf")
        with open(configuration, encoding="utf-8") as handle:
            self.assertEqual(handle.read(), "max_size = 40G\n")
        with open(configuration, "w", encoding="utf-8") as handle:
            handle.write("max_size = 80G\n")
        self.environment(root)
        with open(configuration, encoding="utf-8") as handle:
            self.assertEqual(handle.read(), "max_size = 80G\n")

    def test_rejects_a_platform_name_that_is_a_path(self):
        root = self.worktree("repo")
        result = subprocess.run(
            [sys.executable, os.path.join(root, "scripts", "ensure-state-links.py"),
             "--print-environment", "../native"],
            env=self.env,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 2)
        self.assertIn("invalid platform name", result.stderr)

    def test_refuses_a_source_link_of_another_worktree(self):
        root = self.worktree("repo")
        link = self.environment(root)["LIBREPAINT_SOURCE_LINK"]
        os.unlink(link)
        os.symlink(self.tmp, link)
        result = subprocess.run(
            [sys.executable, os.path.join(root, "scripts", "ensure-state-links.py"), "--quiet"],
            env=self.env,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 1)
        self.assertIn("points to another worktree", result.stderr)


class BuildTreeLockTest(TemporaryCase):
    """One operation at a time works on a Ninja build tree."""

    def bash(self, body):
        script = 'set -euo pipefail\nsource "$1"\n' + body
        return subprocess.Popen(
            ["bash", "-c", script, "lock-test", LOCK_LIBRARY, os.path.join(self.tmp, "build", "tree")],
            env=self.env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )

    def test_second_operation_waits_for_the_first(self):
        first = self.bash('lock_build_tree "$2"\necho locked\nsleep 1.5\n')
        self.assertEqual(first.stdout.readline().strip(), "locked")
        started = time.monotonic()
        second = self.bash('lock_build_tree "$2"\necho locked\n')
        output, errors = second.communicate(timeout=30)
        waited = time.monotonic() - started
        first.communicate(timeout=30)
        self.assertEqual(second.returncode, 0, errors)
        self.assertEqual(output.strip(), "locked")
        self.assertIn("waiting for another operation on the build tree", errors)
        self.assertGreater(waited, 0.5)

    def test_nested_script_does_not_wait_for_its_caller(self):
        nested = self.bash(
            'lock_build_tree "$2"\n'
            'bash -c \'set -euo pipefail; source "$1"; lock_build_tree "$2"; echo inner\' '
            'nested "$1" "$2"\n'
        )
        output, errors = nested.communicate(timeout=30)
        self.assertEqual(nested.returncode, 0, errors)
        self.assertEqual(output.strip(), "inner")
        self.assertNotIn("waiting", errors)

    def test_lock_ends_with_the_owner(self):
        first = self.bash('lock_build_tree "$2"\necho locked\n')
        first.communicate(timeout=30)
        second = self.bash('lock_build_tree "$2"\necho locked\n')
        output, errors = second.communicate(timeout=30)
        self.assertEqual(second.returncode, 0, errors)
        self.assertEqual(output.strip(), "locked")


if __name__ == "__main__":
    unittest.main()
