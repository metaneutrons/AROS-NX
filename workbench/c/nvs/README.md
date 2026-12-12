# NVS

`NVS` reads and writes named values in a nonvolatile key-value store.
The first backend supports unencrypted ESP-IDF NVS partitions on
ESP32-P4. It obtains a partition from `flash.resource` and uses only
partition-relative reads, NOR programming, and erases. The command
and its backend interface do not depend on ESP32-P4. This is an optional
maintenance command for manual use. The default AROS and Recovery builds
do not build it, and neither startup sequence uses ESP-IDF NVS. AROS
`nonvolatile.library` and `ENVARC:` are independent of this command.

Build `tools-nvs-esp32p4-riscv` in a configured ESP32-P4 AROS tree.
The explicit build target places the command in `C:`. The board needs
`flash.resource` version 3 or later. Omit `--partition` to select `nvs`. A named
partition must have the ESP-IDF NVS data subtype.

```text
NVS LIST recovery
NVS SET recovery net.mode dhcp
NVS GET recovery net.mode
NVS SETFILE recovery ssh.host RAM:host_key
NVS GETFILE recovery ssh.host RAM:restored_host_key
NVS DELETE recovery net.mode
```

`LIST` shows key names and types. `GET` prints a string. `SETFILE`
stores the exact bytes of a file and `GETFILE` creates a new file.
`SET` and `SETFILE` create a namespace when needed. Missing keys or
namespaces return DOS code 5. Other failures return code 20.
The command refuses encrypted partitions and rejects writable access when
the image would need repair during ESP-IDF initialization.

For host regression tests, compile the command and ESP backend with
`tests/image_io.c` in place of `nvs_flash.c`. Run
`tests/test_nvs.py` with that executable and an ESP-IDF source tree,
using a Python environment with ESP-IDF's partition generator installed.
The test uses disposable files and the ESP-IDF generator and parser.
