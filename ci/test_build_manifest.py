#!/usr/bin/env python3
"""Exercise the actual image-manifest CLI in an isolated bundle."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).with_name("build_manifest.py")
SHA = "0123456789abcdef0123456789abcdef01234567"


class ManifestTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        for f, data in {"kira-arm64.img": b"kernel", "kira-arm64.disk": b"disk"}.items():
            (self.root / f).write_bytes(data)

    def cli(self, mode, commit=SHA, profile="arm64-qemu"):
        return subprocess.run([sys.executable, str(TOOL), mode, "--root", str(self.root),
                               "--profile", profile, "--commit", commit],
                              text=True, capture_output=True, check=False)

    def test_roundtrip_is_stable(self):
        self.assertEqual(self.cli("create").returncode, 0)
        manifest = self.root / "arm64-qemu-manifest.json"
        payload = manifest.read_bytes()
        doc = json.loads(payload)
        self.assertEqual(doc["source_commit"], SHA)
        self.assertEqual(set(doc["files"]), {"kira-arm64.img", "kira-arm64.disk"})
        self.assertEqual(self.cli("verify").returncode, 0)
        self.assertEqual(self.cli("create").returncode, 0)
        self.assertEqual(manifest.read_bytes(), payload)

    def test_wrong_commit_and_same_size_change_are_rejected(self):
        self.assertEqual(self.cli("create").returncode, 0)
        self.assertIn("source commit", self.cli("verify", "b" * 40).stderr)
        (self.root / "kira-arm64.disk").write_bytes(b"data")
        mismatch = self.cli("verify")
        self.assertNotEqual(mismatch.returncode, 0)
        self.assertIn("kira-arm64.disk", mismatch.stderr)

    def test_missing_image_or_invalid_revision_cannot_be_recorded(self):
        (self.root / "kira-arm64.disk").unlink()
        self.assertNotEqual(self.cli("create").returncode, 0)
        self.assertNotEqual(self.cli("create", "main").returncode, 0)
        self.assertFalse((self.root / "arm64-qemu-manifest.json").exists())

    def test_wrong_bundle_kind_is_rejected(self):
        self.assertEqual(self.cli("create").returncode, 0)
        src = self.root / "arm64-qemu-manifest.json"
        src.rename(self.root / "x86-qemu-manifest.json")
        q = self.cli("verify", profile="x86-qemu")
        self.assertNotEqual(q.returncode, 0)
        self.assertIn("profile", q.stderr)

    def test_verify_accepts_read_only_download_without_git(self):
        self.assertEqual(self.cli("create").returncode, 0)
        cmd = [sys.executable, str(TOOL), "verify", "--root", str(self.root), "--profile", "arm64-qemu"]
        self.assertEqual(subprocess.run(cmd, check=False, capture_output=True).returncode, 0)


if __name__ == "__main__":
    unittest.main()
