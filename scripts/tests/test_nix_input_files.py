import importlib.util
import os
from pathlib import Path
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "platform" / "nix-input-files.py"
spec = importlib.util.spec_from_file_location("nix_input_files", SCRIPT)
nix_input_files = importlib.util.module_from_spec(spec)
spec.loader.exec_module(nix_input_files)


class NixInputFilesTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name).resolve()

    def tearDown(self):
        self.directory.cleanup()

    def write(self, relative, text=""):
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def listed(self):
        return [path.relative_to(self.root).as_posix() for path in nix_input_files.input_files(self.root)]

    def test_follows_imports_outside_the_platform_directory(self):
        self.write("flake.nix", "{ windows = import ./nix/windows; source = ./.; }")
        self.write("flake.lock", "{}")
        self.write("nix/windows/default.nix", "import ../pyqt6.nix { src = ../..; patches = ./patches; }")
        self.write("nix/windows/patches/a.patch", "a")
        self.write("nix/pyqt6.nix", "{ deps = ../packaging/deps; }")
        self.write("packaging/deps/list.json", "[]")
        self.write("krita/main.cc", "int main() {}")
        self.write("nix/unused.nix", "{}")

        self.assertEqual(
            self.listed(),
            [
                "flake.lock",
                "flake.nix",
                "nix/pyqt6.nix",
                "nix/windows/default.nix",
                "nix/windows/patches/a.patch",
                "packaging/deps/list.json",
            ],
        )

    def test_leaves_out_comments_state_directories_and_links(self):
        self.write("flake.nix", "# ./nix/old.nix\n{ a = ./nix/live.nix; b = ./build; c = ./data; }")
        self.write("nix/old.nix", "{}")
        self.write("nix/live.nix", "{}")
        self.write("data/kept.txt", "kept")
        (self.root / "data" / "link").symlink_to(self.root / "nix")
        (self.root / "elsewhere").mkdir()
        self.write("elsewhere/huge.bin", "x")
        os.symlink(self.root / "elsewhere", self.root / "build")

        self.assertEqual(self.listed(), ["data/kept.txt", "flake.nix", "nix/live.nix"])


if __name__ == "__main__":
    unittest.main()
