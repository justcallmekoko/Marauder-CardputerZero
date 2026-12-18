"""Safety checks for the C5 release cache and app-only flash path."""

import hashlib
import importlib.machinery
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock


SCRIPT = Path(__file__).resolve().parents[1] / "src/platform/helpers/c5-wardriver-flash"
loader = importlib.machinery.SourceFileLoader("c5_wardriver_flash", str(SCRIPT))
spec = importlib.util.spec_from_loader(loader.name, loader)
tool = importlib.util.module_from_spec(spec)
loader.exec_module(tool)


def fixture():
    offsets = {"bootloader": 0x2000, "partition-table": 0x8000,
               "ota-data": 0xE000, "application": 0x10000}
    files = {role: (role.encode() * 3) for role in offsets}
    segments = [{"role": role, "offset": offset, "size": len(files[role]),
                 "sha256": hashlib.sha256(files[role]).hexdigest(), "fileName": role + ".bin"}
                for role, offset in offsets.items()]
    manifest = {"schemaVersion": 1, "kind": "esp32-c5-wardriver-installer-release",
                "metadataStatus": "authoritative", "sourceRepository": "justcallmekoko/ESP32DualBandWardriver",
                "sourceCommit": "a" * 40, "channel": "stable", "version": "v2.5.3",
                "targets": [{"id": "jcmk-c5-wardriver", "chipFamily": "ESP32-C5", "esptoolChip": "esp32c5",
                             "flash": {"sizeBytes": 4194304, "mode": "dio", "frequency": "80m",
                                       "factory": {"erase": True, "segments": segments},
                                       "update": {"erase": False, "segments": [segments[-1]]}}}]}
    return manifest, files


class C5FlasherSafetyTest(unittest.TestCase):
    def test_rejects_wrong_target_and_overlapping_segments(self):
        manifest, _ = fixture()
        with self.assertRaisesRegex(ValueError, "Unknown hardware"):
            tool.target_plan(manifest, "other")
        manifest["targets"][0]["flash"]["factory"]["segments"][1]["offset"] = 0x2000
        with self.assertRaisesRegex(ValueError, "Overlapping"):
            tool.target_plan(manifest, "jcmk-c5-wardriver")

    def test_corrupt_offline_cache_is_not_flashable(self):
        manifest, files = fixture()
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(tool, "ROOT", Path(temp)):
            directory = tool.cache_dir("v2.5.3", "jcmk-c5-wardriver")
            directory.mkdir(parents=True)
            (directory / "firmware-manifest.json").write_text(json.dumps(manifest))
            for name, content in files.items():
                (directory / (name + ".bin")).write_bytes(content)
            self.assertEqual(len(tool.verified_cache("v2.5.3", "jcmk-c5-wardriver")[2]), 4)
            (directory / "application.bin").write_bytes(b"tampered")
            with self.assertRaisesRegex(ValueError, "wrong size"):
                tool.verified_cache("v2.5.3", "jcmk-c5-wardriver")

    def test_app_update_refuses_wrong_partition_before_writing(self):
        manifest, files = fixture()
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(tool, "ROOT", Path(temp)), \
                mock.patch.object(tool, "PROGRESS", Path(temp) / "progress.txt"), \
                mock.patch.object(tool, "list_ports", return_value=["/dev/ttyUSB0"]), \
                mock.patch.dict(sys.modules, {"esptool": mock.Mock()}):
            directory = tool.cache_dir("v2.5.3", "jcmk-c5-wardriver")
            directory.mkdir(parents=True)
            (directory / "firmware-manifest.json").write_text(json.dumps(manifest))
            for name, content in files.items():
                (directory / (name + ".bin")).write_bytes(content)
            calls = []
            def fake_tool(port, *args):
                calls.append(args[0])
                if args[0] == "flash_id":
                    return "Detected flash size: 4MB"
                if args[0] == "read_flash":
                    Path(args[-1]).write_bytes(b"wrong partition")
            with mock.patch.object(tool, "tool", side_effect=fake_tool):
                with self.assertRaisesRegex(ValueError, "Partition layout differs"):
                    tool.flash("v2.5.3", "jcmk-c5-wardriver", "/dev/ttyUSB0", "app")
            self.assertEqual(calls, ["flash_id", "read_flash"])

    def test_app_update_writes_and_verifies_app_plus_ota_selector(self):
        manifest, files = fixture()
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(tool, "ROOT", Path(temp)), \
                mock.patch.object(tool, "PROGRESS", Path(temp) / "progress.txt"), \
                mock.patch.object(tool, "list_ports", return_value=["/dev/ttyUSB0"]), \
                mock.patch.dict(sys.modules, {"esptool": mock.Mock()}):
            directory = tool.cache_dir("v2.5.3", "jcmk-c5-wardriver")
            directory.mkdir(parents=True)
            (directory / "firmware-manifest.json").write_text(json.dumps(manifest))
            for name, content in files.items():
                (directory / (name + ".bin")).write_bytes(content)
            calls = []
            offsets = {segment["offset"]: segment["role"] for segment in
                       manifest["targets"][0]["flash"]["factory"]["segments"]}
            def fake_tool(port, *args):
                calls.append(args)
                if args[0] == "flash_id":
                    return "Detected flash size: 4MB"
                if args[0] == "read_flash":
                    Path(args[-1]).write_bytes(files[offsets[args[1]]])
            with mock.patch.object(tool, "tool", side_effect=fake_tool):
                tool.flash("v2.5.3", "jcmk-c5-wardriver", "/dev/ttyUSB0", "app")
            writes = [call for call in calls if call[0] == "write_flash"]
            self.assertEqual(len(writes), 2)
            self.assertIn("application.bin", str(writes[0]))
            self.assertIn("ota-data.bin", str(writes[1]))
            self.assertFalse(any(call[0] == "erase_flash" for call in calls))

    def test_full_install_refuses_small_flash_before_erase(self):
        manifest, files = fixture()
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(tool, "ROOT", Path(temp)), \
                mock.patch.object(tool, "PROGRESS", Path(temp) / "progress.txt"), \
                mock.patch.object(tool, "list_ports", return_value=["/dev/ttyUSB0"]), \
                mock.patch.dict(sys.modules, {"esptool": mock.Mock()}):
            directory = tool.cache_dir("v2.5.3", "jcmk-c5-wardriver")
            directory.mkdir(parents=True)
            (directory / "firmware-manifest.json").write_text(json.dumps(manifest))
            for name, content in files.items():
                (directory / (name + ".bin")).write_bytes(content)
            with mock.patch.object(tool, "tool", return_value="Detected flash size: 2MB") as called:
                with self.assertRaisesRegex(ValueError, "smaller"):
                    tool.flash("v2.5.3", "jcmk-c5-wardriver", "/dev/ttyUSB0", "full")
            self.assertEqual([call.args[1] for call in called.call_args_list], ["flash_id"])


if __name__ == "__main__":
    unittest.main()
