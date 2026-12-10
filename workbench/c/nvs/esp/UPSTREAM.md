# ESP-IDF NVS backend

This directory adapts the ESP-IDF NVS storage engine for the native AROS NVS
command. The on-flash format and its page, item, namespace, blob, and recovery
logic come from Espressif's implementation; this adapter supplies partition
callbacks and the `aros_nvs_*` C ABI.

## Pinned source and license

- Upstream: ESP-IDF `v6.0.1`
- Commit: `8c19b156084a0753687347cca1f5355782893533`
- Component: `components/nvs_flash`
- The vendored component files match that commit. The IDF checkout had changes
  outside `components/nvs_flash` when checked.
- License: Apache-2.0. The complete upstream license is in [LICENSE](LICENSE),
  and each vendored source retains its Espressif SPDX copyright and license
  notice.

## Source files

Compile these C++ files:

```text
workbench/c/nvs/esp/aros_nvs_idf.cpp
workbench/c/nvs/esp/compat/esp_rom_crc.cpp
workbench/c/nvs/esp/idf/src/nvs_types.cpp
workbench/c/nvs/esp/idf/src/nvs_item_hash_list.cpp
workbench/c/nvs/esp/idf/src/nvs_page.cpp
workbench/c/nvs/esp/idf/src/nvs_pagemanager.cpp
workbench/c/nvs/esp/idf/src/nvs_storage.cpp
```

Required include paths:

```text
-Iworkbench/c/nvs
-Iworkbench/c/nvs/esp/compat
-Iworkbench/c/nvs/esp/idf/include
-Iworkbench/c/nvs/esp/idf/private_include
-Iworkbench/c/nvs/esp/idf/src
```

Required compile options:

```text
-std=gnu++11
-fno-exceptions
-fno-rtti
-DNO_DEBUG_STORAGE
-DESP_TEE_BUILD=1
-DCONFIG_NVS_ASSERT_ERROR_CHECK=0
```

The host build was also compiled with `-Wall -Wextra -Werror`. The AROS build
uses the compiler's C++ headers for templates and links with the C driver.
`compat/aros_cpp_alloc.cpp` provides the nonthrowing allocation functions for
that build. Host builds use the host C++ runtime. The other `compat/` files
provide the ESP error, logging, CRC, heap, attribute, and mmap interfaces.

## Image admission and write safety

The backend accepts unencrypted IDF NVS images with 4 KiB pages and the pinned
format version. It checks page states and CRCs, entry-state consistency, every
published item-header CRC, and variable-length payload CRCs before opening the
engine. Unknown versions, torn/invalid entries, damaged data, and layouts the
adapter cannot identify are rejected.

Before a writable open reaches the supplied `program` or `erase` callbacks, the
IDF initializer runs against a sparse RAM overlay. If initialization performs
any repair, writable access is rejected. A valid erased partition is admitted;
its first page is initialized by the first SET. Read-only opens keep any IDF
repair writes in the RAM overlay and discard them on close.

The IDF engine reads on-flash integers in native byte order. This adapter has a
compile-time guard for little-endian targets. The current AROS ESP32-P4 RV32
target and the host build satisfy that requirement; big-endian AROS targets do
not.
