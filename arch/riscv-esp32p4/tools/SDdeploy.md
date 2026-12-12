# SDdeploy for ESP32-P4

Build `tools-sddeploy-esp32p4-riscv` in the configured AROS tree. This
produces `AROS/boot/esp32p4/SDdeploy`, which the host script uploads for
each deployment. The board needs a writable `sdcard.device` and an AROS
system that boots from flash.

Generate a FAT32 MBR image with `mkfat32.py`. The current card and the
image must each have one primary FAT32 partition with identical start
and size. The standard 64 MiB image starts at LBA 2048 and contains
129024 partition sectors. The gzip-compressed image must fit within
the 8 MiB staging limit.

Run the check first from the AROS source directory.

```sh
python3 arch/riscv-esp32p4/tools/sddeploy.py p4 test.img --writer /path/to/SDdeploy
```

`p4` is a host alias configured in OpenSSH. The host key must already
be trusted. Explicit key paths can be supplied with `--identity` and
`--known-hosts`.

Add `--apply` to replace the entire contents of the FAT32 partition and
issue `C:Reboot COLD` over SSH after readback. This requires an ESP32-P4
kernel with cold reboot support and `C:Reboot` on the board. The command
waits for SSH to return, the staging files in `RAM:` to disappear, and the
SD partition to remount read/write. To use USB for the reset, pass
`--reset-port /dev/cu.usbmodem1101` with `--apply`.

The writer validates the gzip before inhibiting the filesystem, then reads
back every changed sector. It skips sectors whose existing bytes match the
image. The MBR and the gap before the partition are outside the write range.

To verify a file after reboot, also pass `--verify-file SD_PATH LOCAL_FILE`.
For example, `--verify-file verification.bin content/verification.bin` uses
the source file included in the image as the reference. `SD_PATH` is relative
to the root of `SDCARD0P0:` and uses `/` between directories. The host hashes
the reference before deployment, then downloads the file over SCP after the
card remounts and compares the SHA-256 digests. A missing file, failed transfer
or mismatched digest makes the command fail.

After an I/O failure during an update, the writer keeps the volume
inhibited. Retry the deployment while the board is still running.
The SD volume becomes available again on the next boot.
