"""Host-side coverage for the combined FlashDeploy image and trial confirmation."""

import hashlib
import importlib.util
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch


SPEC = importlib.util.spec_from_file_location(
    "flashdeploy", Path(__file__).resolve().parents[1] / "flashdeploy.py")
FLASH = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(FLASH)


def app_image():
    header = bytearray(FLASH.IMAGE_HEADER_BYTES)
    header[0] = 0xE9
    header[1] = 1
    header[12:14] = struct.pack("<H", FLASH.ESP32_P4_CHIP_ID)
    header[23] = 1
    payload = b"combined app"
    segment = struct.pack("<II", 0x40000000, len(payload)) + payload
    body = bytes(header) + segment
    checksum = 0xEF
    for value in payload:
        checksum ^= value
    image_end = (len(body) + 1 + 15) & ~15
    image = body + bytes(image_end - len(body) - 1) + bytes([checksum])
    return image + hashlib.sha256(image).digest()


class FlashDeployTests(unittest.TestCase):
    def test_seed_matches_esp_idf_record(self):
        record = FLASH.seed_otadata()
        self.assertEqual(len(record), 8192)
        self.assertEqual(record[:4], b"\x01\0\0\0")
        self.assertEqual(record[24:32], b"\x02\0\0\0\x9a\x98\x43\x47")
        self.assertTrue(all(byte == 0xff for byte in record[32:]))

    def test_tampered_image_rejected_before_ssh(self):
        image = app_image()
        with tempfile.TemporaryDirectory() as directory:
            app = Path(directory) / "app.bin"
            app.write_bytes(image[:-1] + bytes([image[-1] ^ 1]))
            with patch.object(FLASH.subprocess, "run") as run:
                with self.assertRaisesRegex(ValueError, "SHA-256"):
                    FLASH.deploy(None, app)
                run.assert_not_called()

    def test_only_the_expected_pending_slot_is_confirmed(self):
        image = app_image()
        ident = FLASH.validate_image(image)
        other = "1" * 64
        statuses = iter(((0, 2, other), (1, 1, other), (0, 2, other), (1, 1, ident)))
        commands = []
        uploads = []

        def ssh(argv, **kwargs):
            if argv[0] == "scp":
                uploads.append(argv[-1])
                if len(uploads) == 1:
                    raise subprocess.CalledProcessError(255, argv)
                return subprocess.CompletedProcess(argv, 0)
            command = argv[-1]
            commands.append(command)
            if command == "C:FlashDeploy STATUS":
                output = "FLASHDEPLOY STATUS {} {} {}\n".format(*next(statuses))
            elif command.startswith("C:FlashDeploy INSTALL "):
                output = "FLASHDEPLOY INSTALLED\n"
            elif command == "C:Reboot COLD":
                return subprocess.CompletedProcess(argv, 255, "", "")
            elif command == f"C:FlashDeploy CONFIRM {ident}":
                output = f"FLASHDEPLOY STATUS 1 2 {ident}\n"
            else:
                output = ""
            return subprocess.CompletedProcess(argv, 0, output, "")

        with tempfile.TemporaryDirectory() as directory:
            app = Path(directory) / "app.bin"
            app.write_bytes(image)
            args = SimpleNamespace(host="p4", port=22, identity=None, known_hosts=None)
            with patch.object(FLASH.subprocess, "run", side_effect=ssh), patch.object(FLASH.time, "sleep"):
                FLASH.deploy(args, app)
        self.assertEqual(len(uploads), 2)
        self.assertEqual(uploads[0], uploads[1])
        self.assertTrue(uploads[0].endswith(".app"))
        install = next(command for command in commands if command.startswith("C:FlashDeploy INSTALL "))
        self.assertEqual(len(install.split()), 3)
        self.assertEqual(commands[-2], f"C:FlashDeploy CONFIRM {ident}")
        self.assertEqual(commands.count(f"C:FlashDeploy CONFIRM {ident}"), 1)
        self.assertFalse(any(command == f"C:FlashDeploy CONFIRM {other}" for command in commands))

    def test_rejects_non_p4_app_image(self):
        image = bytearray(app_image())
        image[12] = 0
        with self.assertRaisesRegex(ValueError, "platform"):
            FLASH.validate_image(image)


if __name__ == "__main__":
    unittest.main()
