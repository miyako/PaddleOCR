"""Version bumps and release preflight on this repository's own sources.

The fresh-template suites (test_bump_release, test_release_source) initialize a
copy of the template and skip here, because initialization removed cli-starters/.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import bump_release
import release_source

CONFIG = json.loads((ROOT / "template.json").read_text(encoding="utf-8"))
REPOSITORY = "miyako/" + CONFIG["repository"]
SURFACES = {"template.json", "package.json", "README.md", "cli/main.cpp", "tests/test_cli.py",
            "tests/host/contract.json", "tests/host/Project/Sources/Methods/Smoke.4dm",
            "component/PaddleOCR/Documentation/Classes/OCR.md"}


class DestinationReleaseTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="destination release ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve() / "work"
        self.root.mkdir()
        for name in ("component", "cli", "tests/host", ".github/workflows", "scripts", "tooling"):
            shutil.copytree(ROOT / name, self.root / name, ignore=shutil.ignore_patterns(
                "__pycache__", "models", "bin", "DerivedData", "Libraries"))
        for name in ("template.json", "package.json", "README.md", "release-policy.json", ".gitignore",
                     "workflow-contract.json", "tests/test_cli.py", "tests/cli-contract.json"):
            shutil.copy2(ROOT / name, self.root / name)
        self.git("init", "-q", "--initial-branch=main")
        self.git("config", "user.name", "Release fixture")
        self.git("config", "user.email", "release-fixture@example.invalid")
        self.git("remote", "add", "origin", "https://github.com/" + REPOSITORY + ".git")
        self.git("add", "--", ".")
        self.git("commit", "-q", "-m", "fixture")
        self.sha = self.git("rev-parse", "HEAD")
        environment = patch.dict(os.environ, {
            "GITHUB_REPOSITORY": REPOSITORY, "GITHUB_SHA": self.sha,
            "GITHUB_REF": "refs/heads/main", "GITHUB_EVENT_NAME": "workflow_dispatch"})
        environment.start()
        self.addCleanup(environment.stop)

    def git(self, *arguments):
        return subprocess.run(["git", *arguments], cwd=self.root, check=True, capture_output=True,
                              text=True, encoding="utf-8").stdout.strip()

    def test_surfaces_are_synchronized(self):
        self.assertEqual(bump_release.plan(self.root, CONFIG["version"], REPOSITORY)[1], {})

    def test_bump_changes_exactly_the_version_surfaces(self):
        new = bump_release.next_version(self.root, "minor", REPOSITORY, tags=[])["version"]
        result = bump_release.apply(self.root, new, REPOSITORY, stage=True)
        self.assertEqual(set(result["changed_paths"]), SURFACES)
        self.assertEqual(set(self.git("diff", "--cached", "--name-only").splitlines()), SURFACES)
        self.assertIn(f'kVersion = "{new}"', (self.root / "cli/main.cpp").read_text(encoding="utf-8"))
        self.assertEqual(bump_release.plan(self.root, new, REPOSITORY)[1], {})

    def test_upstream_pins_are_not_version_surfaces(self):
        before = (self.root / "cli/deps/upstream.json").read_bytes()
        bump_release.apply(self.root, "9.8.7", REPOSITORY)
        self.assertEqual((self.root / "cli/deps/upstream.json").read_bytes(), before)

    def test_dirty_source_is_refused(self):
        (self.root / "README.md").write_text("changed\n")
        with self.assertRaises(ValueError):
            release_source.preflight(self.root, REPOSITORY)


if __name__ == "__main__":
    unittest.main()
