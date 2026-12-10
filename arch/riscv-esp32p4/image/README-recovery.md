# ESP32-P4 A/B recovery volume

For `P4_FLASH_LAYOUT=ab P4_SYSTEM_VOLUME=flash`,
`kernel-basevolume-esp32p4-riscv` builds the read-only FAT image at
`boot/esp32p4/recovery/aros-recovery.img`. Its byte size comes from
`P4_BOARD_FLASHDISK_SIZE_BYTES`. Legacy flash and SD image targets keep their
own staging paths.

Recovery starts with RAM-backed `T:`, `ENV:`, and `ENVARC:`. The packaged
Ethernet interface uses DHCP. SSH starts only after a host key is restored
from the ESP-IDF `nvs` partition or generated and stored there successfully.
The host key is never included in the recovery image. A missing namespace or
key permits first-use generation; unsupported, malformed, or unreadable NVS
data disables SSH and is reported at startup. Recovery does not erase or
repair the NVS partition. A board whose `nvs` partition is not a valid
unencrypted ESP-IDF NVS store must have that partition provisioned separately
before persistent SSH access is available.

Pass an OpenSSH public-key file with `RECOVERY_SSH_AUTHORIZED_KEYS` to allow
SSH login. The file is staged as `Prefs/Env-Archive/SSH/authorized_keys` and
copied into RAM at boot. No shared private host key is built into the image.

An optional Ethernet override is stored as a binary NVS blob containing the
complete AROSTCP `db/interfaces` file:

```text
C:NVS SETFILE recovery net.interfaces RAM:interfaces
```

Recovery copies the packaged `db` directory to RAM, replaces only
`interfaces` with that blob, and sets `ENV:AROSTCP/Config` to the RAM copy.
If the key is absent or unreadable, it uses the packaged DHCP configuration.
The override must use AROSTCP's `interfaces` syntax and should retain the
`dwmac.device` Ethernet device line. The packaged `services.d` directory is
also copied, with the SSH service left disabled until key provisioning
succeeds.

`C:SDdeploy` is included in the recovery volume so the existing host-side
`sddeploy.py` workflow can restore an SD image over SSH. `C:NVS` is available
for manual NVS inspection and repair.
