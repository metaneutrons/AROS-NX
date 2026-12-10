#ifndef ESP32P4_FLASH_LAYOUT_H
#define ESP32P4_FLASH_LAYOUT_H

#define P4_BOARD_BOOTLOADER_OFFSET      0x00002000UL

/*
 * Board headers describe the physical board and retain their historical
 * partition values. This header applies the opt-in flash layout afterward.
 * The A/B layout keeps the recovery volume outside both OTA apps.
 */
#if defined(P4_FLASH_LAYOUT_AB) && P4_FLASH_LAYOUT_AB

#undef P4_BOARD_PARTITION_OFFSET
#define P4_BOARD_PARTITION_OFFSET       0x00020000UL

#define P4_BOARD_BOOT_REGION_BYTES      0x00040000UL
#define P4_BOARD_OTADATA_OFFSET         0x00028000UL
#define P4_BOARD_OTADATA_BYTES          0x00002000UL

#undef P4_BOARD_FLASHDISK_PART_OFFSET
#undef P4_BOARD_FLASHDISK_SIZE
#undef P4_BOARD_FLASHDISK_PART_LABEL
#define P4_BOARD_FLASHDISK_PART_OFFSET  0x00000000UL
#define P4_BOARD_FLASHDISK_SIZE         0x005c0000UL
#define P4_BOARD_FLASHDISK_SIZE_BYTES   0x005c0000UL
#define P4_BOARD_FLASHDISK_PART_LABEL  "recovery"
#define P4_BOARD_FLASHDISK_PART_TYPE   0x41
#define P4_BOARD_FLASHDISK_PART_SUBTYPE 0x00

#else

/* In the legacy profile the existing board headers remain authoritative. */
#define P4_BOARD_PKG_LIMIT              0x003e0000UL
#define P4_BOARD_FLASHDISK_SIZE_BYTES   0x00400000UL

#endif

#endif
