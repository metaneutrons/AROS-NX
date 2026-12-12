#!/usr/bin/env python3
"""Transfer a matching ESP32-P4 SD image through RAM: and verify on the board."""

import argparse
import gzip
import hashlib
import re
import secrets
import shutil
import subprocess
import tempfile
import time
from pathlib import Path


MAX_STAGED = 8 * 1024 * 1024
SD_PARTITION = "SDCARD0P0:"


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def reset_board(port):
    signal = ["devserial", "signal", "--dtr", "false", "--rts"]
    try:
        subprocess.run([*signal, "true", port], check=True, timeout=15)
        time.sleep(0.1)
    finally:
        subprocess.run([*signal, "false", port], check=True, timeout=15)


def deploy(args, staged, verification):
    options = [
        "-o", "BatchMode=yes",
        "-o", "StrictHostKeyChecking=yes",
        "-o", "ControlPath=none",
        "-o", "ConnectTimeout=5",
        "-o", "ServerAliveInterval=20",
        "-o", f"Port={args.port}",
    ]
    if args.known_hosts:
        options += ["-o", f"UserKnownHostsFile={args.known_hosts}"]
    if args.identity:
        options += ["-o", "IdentitiesOnly=yes", "-i", str(args.identity)]
    ssh = ["ssh", "-T", *options, args.host]
    scp = ["scp", *options]
    suffix = secrets.token_hex(6)
    writer = f"RAM:SDdeploy-{suffix}"
    image = f"RAM:SDdeploy-{suffix}.gz"

    def command(text, **kwargs):
        return subprocess.run([*ssh, text], stdin=subprocess.DEVNULL, text=True, **kwargs)

    if args.apply:
        if args.reset_port:
            ports = subprocess.check_output(["devserial", "list"], text=True, timeout=15)
            if args.reset_port not in ports.split():
                raise RuntimeError(f"Reset port {args.reset_port} is unavailable")
            subprocess.run(["devserial", "open", args.reset_port, "--baud", "115200"],
                           check=True, timeout=15)
        else:
            reboot = command("C:List C:Reboot LFORMAT=%N", capture_output=True, timeout=15)
            if reboot.returncode or "reboot" not in reboot.stdout.casefold().splitlines():
                raise RuntimeError("SSH reboot requires C:Reboot on the board")
    try:
        for path, target in ((args.writer, writer), (staged, image)):
            subprocess.run([*scp, str(path.resolve()), f"{args.host}:{target}"], check=True)
        mode = "APPLY" if args.apply else "CHECK"
        expected = "SDDEPLOY APPLIED " if args.apply else "SDDEPLOY CHECKED "
        with subprocess.Popen([*ssh, f"{writer} {image} {mode}"],
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              text=True) as process:
            completed = False
            for line in process.stdout:
                print(line, end="", flush=True)
                completed |= line.startswith(expected)
            if process.wait() or not completed:
                raise RuntimeError(f"Board did not complete {mode.lower()}")
        if not args.apply:
            return
        if args.reset_port:
            reset_board(args.reset_port)
        else:
            print("Requesting cold reboot over SSH.", flush=True)
            # A reset can close SSH without sending an exit status, or leave
            # the TCP session hanging. Verify that RAM: was cleared below.
            try:
                reboot = command("C:Reboot COLD", capture_output=True, timeout=15)
            except subprocess.TimeoutExpired:
                pass
            else:
                if reboot.returncode not in (0, 255):
                    reason = reboot.stdout.strip() or reboot.stderr.strip()
                    raise RuntimeError(f"SSH reboot failed (exit {reboot.returncode}): {reason}")
        until = time.monotonic() + 120
        while time.monotonic() < until:
            listing = command("C:List RAM: LFORMAT=%N", capture_output=True)
            if listing.returncode == 0 and not any(
                suffix in line for line in listing.stdout.splitlines()
            ):
                info = command("C:Info", capture_output=True)
                if info.returncode == 0 and any(
                    line.startswith(SD_PARTITION) and "read/write" in line
                    for line in info.stdout.splitlines()
                ):
                    print(f"Reboot verified. {SD_PARTITION} is mounted read/write.")
                    break
            time.sleep(2)
        else:
            raise RuntimeError("Image verified on disk, but reboot or SD mount was not confirmed")

        if verification is not None:
            sd_path, expected_sha256 = verification
            remote_path = SD_PARTITION + re.sub(r"([\[\]])", r"\\\1", sd_path)
            downloaded = staged.with_name("verification.bin")
            subprocess.run([*scp, "-s", f"{args.host}:{remote_path}", str(downloaded)], check=True)
            actual_sha256 = sha256_file(downloaded)
            if actual_sha256 != expected_sha256:
                raise RuntimeError(f"SHA-256 mismatch for {SD_PARTITION}{sd_path}: "
                                   f"expected {expected_sha256}, got {actual_sha256}")
            print(f"SHA-256 verified for {SD_PARTITION}{sd_path}: {actual_sha256}")
    finally:
        try:
            command(f"C:Delete {writer} {image} QUIET", capture_output=True, timeout=15)
        except subprocess.TimeoutExpired:
            pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", help="user@host or SSH host alias")
    parser.add_argument("image", type=Path, help="raw MBR image from mkfat32.py")
    parser.add_argument("--writer", type=Path, required=True, help="built AROS SDdeploy")
    parser.add_argument("--identity", type=Path)
    parser.add_argument("--known-hosts", type=Path)
    parser.add_argument("--port", type=int, default=22)
    parser.add_argument("--reset-port", help="use this devserial USB port instead of SSH to reboot")
    parser.add_argument("--apply", action="store_true",
                        help="replace the existing SD FAT32 volume and reboot")
    parser.add_argument("--verify-file", nargs=2, metavar=("SD_PATH", "LOCAL_FILE"),
                        help="compare the SD file with a local reference using SHA-256 after reboot")
    args = parser.parse_args()
    if not re.fullmatch(r"(?:[\w][\w.-]*@)?[A-Za-z0-9][A-Za-z0-9.-]*", args.host):
        parser.error("expected a host alias or user@hostname")
    if not 1 <= args.port <= 65535:
        parser.error("invalid SSH port")
    if args.verify_file is not None:
        if not args.apply:
            parser.error("--verify-file requires --apply")
        sd_path, local_file = args.verify_file
        if re.search(r"[:\\*?\x00-\x1f\x7f]", sd_path) or any(
            component in ("", ".", "..") for component in sd_path.split("/")
        ):
            parser.error("SD_PATH must be a file path relative to the SD partition root")

    try:
        verification = None
        if args.verify_file is not None:
            verification = sd_path, sha256_file(Path(local_file))
        with tempfile.TemporaryDirectory(prefix="aros-sddeploy-") as directory:
            staged = Path(directory) / "image.gz"
            with args.image.open("rb") as source, gzip.open(staged, "wb", compresslevel=6) as target:
                shutil.copyfileobj(source, target, 1024 * 1024)
            size = staged.stat().st_size
            if size > MAX_STAGED:
                raise RuntimeError(f"Compressed image is {size:,} bytes. RAM limit is {MAX_STAGED:,}.")
            print(f"Staging {size:,} compressed bytes in RAM:", flush=True)
            deploy(args, staged, verification)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"SD deployment: {error}\n")


if __name__ == "__main__":
    main()
