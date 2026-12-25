#!/usr/bin/env python3
"""Tests for tools/write_manifest.py (ESP Web Tools manifest generation).

Runs the generator as a subprocess on synthetic release assets in a temp
directory and pins the structure that browser flashing depends on: one
manifest per profile, chipFamily selection, factory image at offset 0, bare
file-name paths (relative to the manifest), and hashes that match the bytes.
"""

import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GENERATOR = ROOT / "tools" / "write_manifest.py"
CONFIGS = ["nibemote-display", "nibemote-roomunit"]
VERSION = "v9.9.9"
RELEASE_URL = f"https://example.test/releases/tag/{VERSION}"
NOTES = "Release notes for the test release.\nSecond line.\n"


def digests(data):
    return (
        hashlib.md5(data, usedforsecurity=False).hexdigest(),
        hashlib.sha256(data).hexdigest(),
    )


class ManifestTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dist = Path(self.tmp.name)
        self.payloads = {}
        for config in CONFIGS:
            for kind in ("factory", "ota"):
                data = f"{config}-{kind}-payload\n".encode() * 64
                path = self.dist / f"{config}-{VERSION}.{kind}.bin"
                path.write_bytes(data)
                self.payloads[path.name] = data
        (self.dist / "RELEASE-NOTES.md").write_text(NOTES)

    def run_generator(self, *extra):
        cmd = [
            sys.executable,
            str(GENERATOR),
            "--version",
            VERSION,
            "--dist",
            str(self.dist),
            "--release-url",
            RELEASE_URL,
            "--summary-file",
            str(self.dist / "RELEASE-NOTES.md"),
        ]
        for config in CONFIGS:
            cmd += ["--config", config]
        cmd += list(extra)
        return subprocess.run(cmd, capture_output=True, text=True)

    def test_structure_and_hashes(self):
        result = self.run_generator()
        self.assertEqual(result.returncode, 0, result.stderr)

        for config in CONFIGS:
            path = self.dist / f"{config}.manifest.json"
            self.assertTrue(path.is_file(), f"missing {path}")
            manifest = json.loads(path.read_text())

            self.assertEqual(manifest["name"], config)  # = esphome device name
            self.assertEqual(manifest["version"], VERSION)
            self.assertEqual(manifest["home_assistant_domain"], "esphome")
            self.assertIs(manifest["new_install_prompt_erase"], True)

            self.assertEqual(len(manifest["builds"]), 1)
            build = manifest["builds"][0]
            self.assertEqual(build["chipFamily"], "ESP32-S3")

            self.assertEqual(len(build["parts"]), 1)
            part = build["parts"][0]
            factory_name = f"{config}-{VERSION}.factory.bin"
            self.assertEqual(part["path"], factory_name)
            self.assertEqual(part["offset"], 0)  # merged image: bootloader+partitions+app
            md5, sha256 = digests(self.payloads[factory_name])
            self.assertEqual(part["md5"], md5)
            self.assertEqual(part["sha256"], sha256)

            ota = build["ota"]
            ota_name = f"{config}-{VERSION}.ota.bin"
            self.assertEqual(ota["path"], ota_name)
            md5, sha256 = digests(self.payloads[ota_name])
            self.assertEqual(ota["md5"], md5)
            self.assertEqual(ota["sha256"], sha256)
            self.assertEqual(ota["summary"], NOTES)
            self.assertEqual(ota["release_url"], RELEASE_URL)

    def test_paths_are_bare_file_names(self):
        """Paths resolve relative to the manifest, as release asset and on Pages."""
        result = self.run_generator()
        self.assertEqual(result.returncode, 0, result.stderr)
        for config in CONFIGS:
            manifest = json.loads((self.dist / f"{config}.manifest.json").read_text())
            build = manifest["builds"][0]
            for entry in build["parts"] + [build["ota"]]:
                self.assertNotIn("/", entry["path"])
                self.assertTrue((self.dist / entry["path"]).is_file())

    def test_missing_binary_fails(self):
        (self.dist / f"nibemote-display-{VERSION}.ota.bin").unlink()
        result = self.run_generator()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("missing release asset", result.stderr)

    def test_chip_family_overridable(self):
        result = self.run_generator("--chip-family", "ESP32-C3")
        self.assertEqual(result.returncode, 0, result.stderr)
        manifest = json.loads((self.dist / "nibemote-display.manifest.json").read_text())
        self.assertEqual(manifest["builds"][0]["chipFamily"], "ESP32-C3")


if __name__ == "__main__":
    unittest.main()
