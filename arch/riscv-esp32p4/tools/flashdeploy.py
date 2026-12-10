#!/usr/bin/env python3
"""Deploy and confirm a combined ESP32-P4 app image through SSH."""

import argparse
import hashlib
import re
import secrets
import struct
import subprocess
import tempfile
import time
import zlib
from pathlib import Path


APP_LIMIT = 0x500000
IMAGE_HEADER_BYTES = 24
SEGMENT_HEADER_BYTES = 8
MAX_SEGMENTS = 16
ESP32_P4_CHIP_ID = 18
SHA_BYTES = 32
PENDING = 1
VALID = 2
STATUS = re.compile(r"^FLASHDEPLOY STATUS ([01]) ([12]) ([0-9a-f]{64})$", re.MULTILINE)


def image_bytes(path, limit):
    with path.open("rb") as source:
        data = source.read(limit + 1)
    if not data or len(data) > limit:
        raise ValueError(f"{path} is empty or exceeds {limit:,} bytes")
    return data


def validate_image(data):
    if (len(data) < IMAGE_HEADER_BYTES + SEGMENT_HEADER_BYTES + 1 + SHA_BYTES or
            len(data) > APP_LIMIT or data[0] != 0xE9 or not data[1] or
            data[1] > MAX_SEGMENTS or data[12:14] != struct.pack("<H", ESP32_P4_CHIP_ID) or
            data[23] != 1):
        raise ValueError("Invalid ESP32-P4 image header, platform or appended SHA-256 flag")

    cursor = IMAGE_HEADER_BYTES
    checksum = 0xEF
    for _ in range(data[1]):
        if cursor + SEGMENT_HEADER_BYTES > len(data):
            raise ValueError("ESP32-P4 image has a truncated segment header")
        length = struct.unpack_from("<I", data, cursor + 4)[0]
        if not length or length > len(data) - cursor - SEGMENT_HEADER_BYTES:
            raise ValueError("ESP32-P4 image has an invalid segment length")
        cursor += SEGMENT_HEADER_BYTES
        for value in data[cursor:cursor + length]:
            checksum ^= value
        cursor += length

    image_end = (cursor + 1 + 15) & ~15
    if image_end > len(data) or not image_end or data[image_end - 1] != checksum:
        raise ValueError("ESP32-P4 image checksum does not match")
    if image_end + SHA_BYTES != len(data):
        raise ValueError("ESP32-P4 image length does not match its SHA-256 trailer")
    digest = data[image_end:]
    if hashlib.sha256(data[:image_end]).digest() != digest:
        raise ValueError("ESP32-P4 image SHA-256 digest does not match")
    return digest.hex()


def atomic_write(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as output:
        temporary = Path(output.name)
    try:
        temporary.write_bytes(data)
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def seed_otadata():
    """Initial A selection for a separately provisioned combined image."""
    record = bytearray(b"\xff" * 0x2000)
    struct.pack_into("<I", record, 0, 1)
    struct.pack_into("<II", record, 24, VALID, zlib.crc32(record[:4], 0xffffffff))
    return record


def parse_status(result):
    match = STATUS.search(result.stdout) if result.returncode == 0 else None
    if match is None:
        return None
    return int(match[1]), int(match[2]), match[3]


def deploy(args, app):
    app_data = image_bytes(app, APP_LIMIT)
    ident = validate_image(app_data)
    options = ["-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes",
               "-o", "ControlPath=none", "-o", "ConnectTimeout=10",
               "-o", "ServerAliveInterval=10", "-o", f"Port={args.port}"]
    if args.identity:
        options += ["-o", "IdentitiesOnly=yes", "-i", str(args.identity)]
    if args.known_hosts:
        options += ["-o", f"UserKnownHostsFile={args.known_hosts}"]

    def command(text, timeout=12):
        return subprocess.run(["ssh", "-T", *options, args.host, text],
                              stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=timeout)

    current = parse_status(command("C:FlashDeploy STATUS"))
    if current is None or current[1] != VALID:
        raise RuntimeError("The board must have FlashDeploy and a confirmed A/B boot")
    active = current[0]
    if current[2] == ident:
        print(f"Image {ident} already confirmed in slot {'AB'[active]}.")
        return

    nonce = secrets.token_hex(8)
    app_name = f"RAM:FlashDeploy-{nonce}.app"
    print(f"Staging {ident} for slot {'AB'[1 - active]}.", flush=True)
    try:
        # Upload the exact bytes that passed validation, even if a concurrent
        # build replaces the original file during this deployment.
        with tempfile.TemporaryDirectory(prefix="aros-flashdeploy-") as directory:
            staged = Path(directory) / "app.bin"
            staged.write_bytes(app_data)
            upload_timeout = max(180, 60 + (len(app_data) + 1023) // 1024)
            upload = ["scp", "-s", *options, str(staged), f"{args.host}:{app_name}"]
            for attempt in range(4):
                try:
                    subprocess.run(upload, check=True, timeout=upload_timeout)
                    break
                except subprocess.CalledProcessError as error:
                    if error.returncode != 255 or attempt == 3:
                        raise
                    time.sleep(3)
        installed = command(f"C:FlashDeploy INSTALL {app_name}", timeout=900)
        if installed.returncode or "FLASHDEPLOY INSTALLED" not in installed.stdout.splitlines():
            raise RuntimeError(installed.stderr.strip() or installed.stdout.strip() or "Install failed")

        print("Inactive app verified. Requesting the trial boot over SSH.", flush=True)
        try:
            reboot = command("C:Reboot COLD")
        except subprocess.TimeoutExpired:
            pass
        else:
            if reboot.returncode not in (0, 255):
                raise RuntimeError(reboot.stdout.strip() or "SSH reboot failed")

        deadline = time.monotonic() + 150
        while time.monotonic() < deadline:
            try:
                status = parse_status(command("C:FlashDeploy STATUS"))
                if status == (1 - active, PENDING, ident):
                    status = parse_status(command(f"C:FlashDeploy CONFIRM {ident}"))
                if status == (1 - active, VALID, ident):
                    print(f"Confirmed {ident} in slot {'AB'[1 - active]}.")
                    return
            except subprocess.TimeoutExpired:
                pass
            time.sleep(2)
        raise RuntimeError("Trial boot was not confirmed. Inspect the active slot before retrying.")
    finally:
        try:
            command(f"C:Delete {app_name} QUIET")
        except subprocess.TimeoutExpired:
            pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    seed = commands.add_parser("seed-otadata", help="make initial slot A metadata for USB provisioning")
    seed.add_argument("output", type=Path)
    flash = commands.add_parser("deploy", help="install and confirm the inactive app over SSH")
    flash.add_argument("host")
    flash.add_argument("app", type=Path)
    flash.add_argument("--identity", type=Path)
    flash.add_argument("--known-hosts", type=Path)
    flash.add_argument("--port", type=int, default=22)
    args = parser.parse_args()

    try:
        if args.command == "seed-otadata":
            atomic_write(args.output, seed_otadata())
        elif args.command == "deploy":
            if not re.fullmatch(r"(?:[\w][\w.-]*@)?[A-Za-z0-9][A-Za-z0-9.-]*", args.host):
                parser.error("expected an SSH alias or user@hostname")
            if not 1 <= args.port <= 65535:
                parser.error("invalid SSH port")
            deploy(args, args.app)
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"FlashDeploy: {error}\n")


if __name__ == "__main__":
    main()
