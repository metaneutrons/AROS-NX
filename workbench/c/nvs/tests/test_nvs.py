#!/usr/bin/env python3
"""Exercise the same NVS command against an ESP-IDF-generated NOR image."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    executable, idf = (Path(arg).resolve() for arg in sys.argv[1:])
    component = idf / "components/nvs_flash"
    generator = component / "nvs_partition_generator/nvs_partition_gen.py"
    parser = component / "nvs_partition_tool/nvs_tool.py"

    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        csv = root / "initial.csv"
        image = root / "nvs.bin"
        output = root / "output.bin"
        secret = root / "sample.bin"
        secret.write_bytes(bytes(range(256)) * 20)
        csv.write_text("key,type,encoding,value\n"
                       "recovery,namespace,,\n"
                       "net.mode,data,string,dhcp\n"
                       "legacy,data,u32,42\n"
                       "other,namespace,,\n"
                       "untouched,data,string,keep\n")
        subprocess.run([sys.executable, str(generator), "generate",
                        str(csv), str(image), "0x6000"], check=True,
                       stdout=subprocess.PIPE)
        environment = dict(os.environ, NVS_TEST_IMAGE=str(image))

        def nvs(*args, expected=0):
            command = [str(executable), *map(str, args)]
            result = subprocess.run(command, env=environment, capture_output=True)
            assert result.returncode == expected, (command, result)
            return result.stdout

        before = image.read_bytes()
        assert b"net.mode\tstring\n" in nvs("list", "recovery")
        assert b"legacy\tother\n" in nvs("list", "recovery")
        assert nvs("get", "recovery", "net.mode") == b"dhcp\n"
        assert image.read_bytes() == before, "read-only commands wrote to flash"
        nvs("delete", "missing", "key", expected=5)
        assert image.read_bytes() == before, "delete created a missing namespace"

        nvs("set", "recovery", "net.mode", "static")
        nvs("setfile", "recovery", "ssh.host", secret)
        assert nvs("get", "recovery", "net.mode") == b"static\n"
        nvs("getfile", "recovery", "ssh.host", output)
        assert output.read_bytes() == secret.read_bytes()
        nvs("getfile", "recovery", "ssh.host", output, expected=20)
        assert output.read_bytes() == secret.read_bytes()
        nvs("get", "recovery", "ssh.host", expected=20)

        # Reopen the store every time and force page reclamation.
        for value in range(400):
            nvs("set", "recovery", "revision", str(value))
        assert nvs("get", "recovery", "revision") == b"399\n"
        assert nvs("get", "other", "untouched") == b"keep\n"
        output.unlink()
        nvs("getfile", "recovery", "ssh.host", output)
        assert output.read_bytes() == secret.read_bytes()
        nvs("delete", "recovery", "net.mode")
        nvs("get", "recovery", "net.mode", expected=5)
        nvs("set", "new", "value", "created")
        assert nvs("get", "new", "value") == b"created\n"

        report = subprocess.check_output([sys.executable, str(parser),
                                          str(image), "--color", "never",
                                          "--dump", "minimal"], text=True)
        for expected in ("untouched", "keep", "revision", "399", "created"):
            assert expected in report, report
        assert "net.mode" not in report, report

        # A published entry with an invalid CRC must not trigger repair
        # writes, including when a partition has unencrypted page headers.
        damaged = bytearray(before)
        damaged[64 + 8] ^= 0x40
        image.write_bytes(damaged)
        nvs("set", "recovery", "net.mode", "blocked", expected=20)
        assert image.read_bytes() == damaged

        image.write_bytes(b"\xff" * 0x6000)
        nvs("get", "first", "key", expected=5)
        nvs("set", "first", "key", "from-erased")
        assert nvs("get", "first", "key") == b"from-erased\n"

    print("ESP-IDF input, read/program/erase, blobs, reclamation and ESP-IDF output passed")


if __name__ == "__main__":
    main()
