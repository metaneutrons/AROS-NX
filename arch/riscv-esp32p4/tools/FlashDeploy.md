# Flash and SD recovery on the Guition ESP32-P4

The Guition A/B profile stores the kernel and its matching BSP together in
one ESP-IDF OTA image. Both firmware slots boot the system from the SD card
when it is bootable. If DOS cannot boot the SD card, it tries the read-only
flash recovery volume. Recovery still needs one working OTA image. The
ESP-IDF bootloader handles rollback during a firmware trial.

## Build and one-time provisioning

Use a dedicated `esp32p4-riscv` build directory for each system volume.
Select the correct panel profile. These commands use the JC1060 v2:

```sh
make P4_BOARD=jc1060p470c-v2 P4_FLASH_LAYOUT=ab P4_WIFI=1 esp32p4-bootloader
make P4_BOARD=jc1060p470c-v2 P4_FLASH_LAYOUT=ab P4_WIFI=1 esp32p4-partition-table
make P4_BOARD=jc1060p470c-v2 P4_FLASH_LAYOUT=ab P4_WIFI=1 kernel-package-esp32p4-ab
make P4_BOARD=jc1060p470c-v2 P4_FLASH_LAYOUT=ab P4_WIFI=1 \
    BASE_SSH_AUTHORIZED_KEYS=/path/to/authorized_key.pub kernel-basevolume-esp32p4-riscv
python3 /path/to/flashdeploy.py seed-otadata otadata.bin
```

| Address | Size | Initial artifact |
| --- | ---: | --- |
| `0x2000` | | ESP-IDF `bootloader.bin` with AROS XIP and image-hash support |
| `0x20000` | 4 KiB | Generated `esp32p4-partition-table.bin` |
| `0x21000` | 24 KiB | ESP-IDF `nvs` for recovery settings |
| `0x27000` | 4 KiB | Reserved `nvs_key` partition |
| `0x28000` | 8 KiB | `otadata.bin` |
| `0x2a000` | 4 KiB | Reserved `phy_init` partition |
| `0x40000` | 5 MiB | `aros-esp32p4.bin` in `ota_0` |
| `0x540000` | 5 MiB | `ota_1`, available for the first update |
| `0xa40000` | 5.75 MiB | `aros-recovery.img` |

Use the verified board identity when provisioning the bootloader, table,
initial OTA metadata, slot A and recovery image over USB. The previous
split image layout requires USB migration because slot B and the recovery
volume move. Copy any old settings you need to retain from `arosenv` to the
SD installation before migrating. Recovery needs an empty or valid
unencrypted ESP-IDF `nvs` partition. If it contains other data, preserve
anything you need before explicitly initializing it. Normal AROS uses
`SYS:Prefs/Env-Archive` on the SD card.

Recovery uses Ethernet DHCP by default. Supply a public key when staging the
image to allow SSH access. The recovery SSH host key is generated on the
board and stored in `nvs`. The FAT volume remains read-only. You can run
`C:SDdeploy` from Recovery to update the SD card over the network while the
active system resides in flash.

## JC1060 v2 SD desktop

In a separate ESP32-P4 build directory:

```sh
make P4_BOARD=jc1060p470c-v2 P4_FLASH_LAYOUT=ab P4_WIFI=1 \
    P4_SYSTEM_VOLUME=sd kernel-distribution-esp32p4-riscv
```

The build produces `aros-desktop-sd.img` and the combined firmware under
`AROS/boot/esp32p4-smp/`. The desktop keeps its own `ENVARC:` on the card.
The WLAN is joined by WirelessManager; see `network/WLAN.md`.

## Firmware updates

Once the new layout is provisioned, use the host helper with a previously
trusted SSH host key:

```sh
python3 /path/to/flashdeploy.py deploy p4 aros-esp32p4.bin
```

The target writes and verifies the inactive app before making its OTA
record bootable. The confirmed slot is preserved in the other OTA metadata
sector. The host requests a cold reboot and confirms the trial after SSH
reports the expected image ID. `C:FlashDeploy STATUS` reports the slot,
state and image ID. Slots `0` and `1` mean A and B. State `1` means pending
and `2` means confirmed. Recovery, NVS and SD contents are independent of
firmware updates.
