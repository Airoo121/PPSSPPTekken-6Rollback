"""Packaging and provenance checks; these do not compile or run iOS code."""
import json
from pathlib import Path
import plistlib
import struct
import tempfile
import unittest
import zipfile

import ios_build


class IOSKitTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="rollback-ios-test-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.kit = self.root / "kit"
        self.kit.mkdir()
        (self.kit / "test.patch").write_bytes(b"placeholder-test-only\n")
        self.manifest = {
            "format": 1, "files": {"test.patch": ios_build.digest(self.kit / "test.patch")},
            "source_commit": "fixture-not-an-ios-build", "bundle_id": "org.example.rollbacktest",
            "display_name": "Rollback test", "version": "1.0", "build": "1",
            "url_scheme": "rollbacktest",
        }
        ios_build.write_json(self.kit / "source-manifest.json", self.manifest)
        self.app = self.root / "fixture.app"
        self.app.mkdir()
        (self.app / "Info.plist").write_bytes(plistlib.dumps({
            "CFBundleExecutable": "Fixture", "CFBundleIdentifier": "org.example.original",
        }))
        (self.app / "Fixture").write_bytes(struct.pack("<II", 0xFEEDFACF, 0x0100000C))
        (self.app / "assets").mkdir()
        (self.app / "assets/test").write_bytes(b"fixture")

    def test_reject_modified_patch(self):
        (self.kit / "test.patch").write_bytes(b"tampered")
        with self.assertRaisesRegex(ValueError, "integrity"):
            ios_build.verify_kit(self.kit)

    def test_reject_simulator_executable(self):
        (self.app / "Fixture").write_bytes(struct.pack("<II", 0xFEEDFACF, 0x01000007))
        with self.assertRaisesRegex(ValueError, "ARM64"):
            ios_build.package_app(self.app, self.kit, self.root / "out")

    def test_reject_signed_input(self):
        (self.app / "_CodeSignature").mkdir()
        with self.assertRaisesRegex(ValueError, "unsigned"):
            ios_build.package_app(self.app, self.kit, self.root / "out")

    def test_preserve_original_identity_and_archive_test_identity(self):
        output = self.root / "out"
        ios_build.package_app(self.app, self.kit, output)
        original = plistlib.loads((self.app / "Info.plist").read_bytes())
        self.assertEqual(original["CFBundleIdentifier"], "org.example.original")
        with zipfile.ZipFile(next(output.glob("*.ipa"))) as archive:
            info = plistlib.loads(archive.read("Payload/PPSSPP.app/Info.plist"))
            self.assertEqual(info["CFBundleIdentifier"], "org.example.rollbacktest")
            self.assertEqual(info["CFBundleURLTypes"][0]["CFBundleURLSchemes"], ["rollbacktest"])
            self.assertIn("Payload/PPSSPP.app/RollbackSource.json", archive.namelist())
        report = json.loads((output / "build-report.json").read_text())
        self.assertEqual(report["device_test"], "not_run")
        with self.assertRaises(FileExistsError):
            ios_build.package_app(self.app, self.kit, output)


if __name__ == "__main__":
    unittest.main()
