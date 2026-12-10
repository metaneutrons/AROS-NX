# ESP32-P4 flash block device

`flashdisk.device` exposes flash partitions through synchronous
512-byte block I/O. It supports the trackdisk and NSD read, write, format,
geometry and protection requests. Format requests write the supplied
blocks. The device does not interpret their filesystem contents.

After Exec starts, both the block device and FlashDeploy open
the resident `flash.resource`. It owns the controller semaphore and the
erase-sector buffer. An OTA session holds a separate update semaphore and
releases the controller between sectors. A partial block write holds the
controller across its read, erase, program and verification. Early boot can
read the BSP before Exec has initialized the resource.

On the Guition, the kernel discovers whole AROS disk partitions (ESP-IDF
type `0x41`) in the active table at startup. The subtype is the unit number
(0–31). Labels and table order are independent of numbering. Removing an
entry leaves its unit unavailable. Duplicate unit numbers invalidate the
disk table. The block device and the optional boot registration both use
the same extents through `flash.resource`.

Unit 0 is read-only and retains its default boot priority of 5
(`P4_FLASHDISK_BOOTPRI`). Unit 1 retains priority -128. Units 2–31 are
available through OpenDevice without automatic boot registration. Writable
units require an erase-aligned extent and a clear read-only flag. Encrypted
partitions and unsupported flags make the corresponding unit unavailable.
The Guition A/B table exposes the read-only `recovery` volume as unit 0.
Both OTA app partitions and the ESP-IDF NVS partition use other types and
are never exposed here. The legacy factory table still exposes `arosdisk`
and `arosenv` as units 0 and 1.

The legacy D1001 stores its disk inside a BSP partition. That image keeps
its explicit read-only subrange. For images that require custom subranges,
`P4_FLASHDISK_CONFIG` still selects an explicit configuration in place of
discovery. Use a separate build directory when changing the header path.

For example, the following header exposes the whole `shared` partition as
unit 0 and the first 16 KiB of `scratch` as unit 1:

```c
FLASHDISK_UNIT(0x42, 0, "shared",  0, 0,      0, 128)
FLASHDISK_UNIT(0x42, 1, "scratch", 0, 0x4000, 1, 128)
```

Fields are the ESP-IDF partition type, subtype, label, byte offset within
the partition, byte length, write permission and native boot priority.
Entries are numbered in order, from zero, up to 32 units. A zero length
uses the remaining space. Priority 128 skips native boot registration.
The optional registration code is separate from block I/O. An image can
omit it with `P4_NO_FLASHDISK_BOOTNODE=1` and use its own mount policy.

Every unit must be 512-byte aligned and contained within its resolved
partition and the 16 MiB flash mapping limit. Conflicting units are left
unavailable. The kernel refuses malformed or overlapping partition
tables. Encrypted flash is outside the supported configuration.

In explicit configurations, writes also require permission in the header
and a custom data partition (type 0x41 through 0xfe). A
partition-table read-only flag always wins. The backend preserves
untouched blocks in a partial erase sector and verifies each changed
sector before reporting it written. NOR erase and program operations
are not atomic across loss of power.

The native A/B deployment command uses the version 2 vectors of `flash.resource`. A prebuilt
image that still carries the old `C:FlashDeploy` needs the new command
from the same build when switching to the new core. The new command can
also operate with the previous core.

The P4 SDK declares the synchronous OTA payloads in
`<resources/flash.h>` and the three calls in `<defines/flash.h>`.
Check the resident version before calling the vectors. A v1 resource has
no boot-control vectors. The read-only native test in
`../flash/tests/boot_api.c` exercises the v2 calls on an A/B boot.

To run the partition policy test on a host:

```sh
cc -std=c11 -Wall -Wextra -Werror -I ../kernel \
    tests/partitions.c ../kernel/flashdisk_partitions.c -o /tmp/flashdisk-partitions
/tmp/flashdisk-partitions
```

To exercise the shared NOR update algorithm with 4 KiB and 64 KiB erase
sectors on a host, run the following from the source root:

```sh
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    rom/flash/tests/nor_write.c -o /tmp/aros-nor-write
/tmp/aros-nor-write
```
