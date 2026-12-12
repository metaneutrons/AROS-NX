/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Reading flash from a kernel that is executing out of it.

    The kickstart runs XIP: its .text and .rodata are mapped from the app
    partition by the second stage bootloader and fetched through the cache.
    To load anything from another partition it has to reach flash that is
    not mapped, and there are two ways to do that.

    The ROM's SPI flash driver is one. It talks to the controller directly,
    so it needs the external memory cache off for the whole transfer, and
    with the cache off PSRAM is unreachable too - both go through the same
    L2 - so the destination has to be an internal SRAM staging buffer and
    the transfer has to be chunked. It also needs the ROM's chip
    descriptor, reached through a pointer at 0x4FF3FFE8 whose target may
    sit in memory this port hands to exec.

    The MMU is the other, and it is what this file does. One entry per
    64 KB page makes the partition byte addressable in the flash window,
    after which reading it is a load. The cache has to be off only for the
    entry writes, which is a handful of register stores rather than a
    megabyte of transfer, and the result is readable with the cache on and
    at cache speed.

    Flash mappings are limited to 16 MiB by the bootloader's cache setup.
    Runtime reads above that line use SPI1 on supported flash chips, with
    dedicated read, erase and program opcodes with four-byte addresses.

    The flash MMU is a different register block from the PSRAM MMU this
    port already programs, with a different entry layout. Reusing psram.h's
    constants here would be wrong in three ways at once: wrong base, wrong
    valid bit and one bit too few for the page number.
*/

#include <inttypes.h>

#include <asm/cpu.h>

#include "hardware.h"
#include "kernel_intern.h"
#include "flash_spi1_nor.h"

/*
 * components/soc/esp32p4/register/hw_ver1/soc/reg_base.h:52 and
 * spi_mem_c_reg.h:2630,2642. The PSRAM pair is +0x2000 from here, which is
 * how close these two are to being confused.
 */
#define P4_MSPI_FLASH_BASE      0x5008C000UL
#define P4_MMU_FLASH_CONTENT    (P4_MSPI_FLASH_BASE + 0x37C)
#define P4_MMU_FLASH_INDEX      (P4_MSPI_FLASH_BASE + 0x380)

/*
 * ext_mem_defs.h:57-78. SOC_MMU_FLASH_VALID is BIT(12) where PSRAM's is
 * BIT(11), and there is no access bit: SOC_MMU_ACCESS_FLASH is zero, so
 * bit 10 here is the top bit of an eleven bit page number rather than a
 * target selector.
 */
#define P4_MMU_FLASH_VALID      (1UL << 12)
#define P4_MMU_FLASH_SENSITIVE  (1UL << 13)
#define P4_MMU_FLASH_PAGE_MASK  0x7FFUL

#define P4_MMU_ENTRY_COUNT      1024UL
#define P4_MMU_PAGE_SIZE        0x10000UL
#define P4_MMU_PAGE_SHIFT       16
#define P4_MMU_VADDR_MASK       0x3FFFFFFUL     /* 1024 pages of 64 KB */

/* ext_mem_defs.h:22-23 and :31. Instruction and data share the window. */
#define P4_FLASH_WINDOW_LOW     0x40000000UL
#define P4_FLASH_WINDOW_HIGH    0x44000000UL

/* The line beyond which a mapped range is refused, see the file comment */
#define P4_FLASH_MMAP_LIMIT     0x1000000UL

/*
 * Where this file maps what it reads. Entry 512 of 1024, chosen to be far
 * from both the image's own mapping at the bottom and the boot partition
 * page the bootloader leaves at the top, and from entry 256, which the
 * boot-time copy in kernel_flash.c leaves mapped. krnP4FlashSurvey()
 * prints the map so that a clash shows up in the log.
 */
#define P4_FLASH_SCRATCH_VADDR  0x42000000UL

#define P4_PARTTABLE_OFFSET     P4_BOARD_PARTITION_OFFSET
#define P4_PARTTABLE_SIZE       0xC00UL
#define P4_PARTTABLE_ENTRIES    (P4_PARTTABLE_SIZE / 32)

#define P4_PART_MAGIC           0x50AA
#define P4_PART_MD5_MAGIC       0xEBEB
#define P4_PART_TERMINATOR      0xFFFF

#define P4_FLASH_SIZE           P4_BOARD_FLASH_BYTES /* board profile */

static unsigned long flash_scratch_paddr = ~0UL;
static unsigned long flash_scratch_pages;

__attribute__((always_inline)) static inline void mmu_wr(unsigned long entry, uint32_t val)
{
    *(volatile uint32_t *)P4_MMU_FLASH_INDEX = (uint32_t)entry;
    *(volatile uint32_t *)P4_MMU_FLASH_CONTENT = val;
}

__attribute__((always_inline)) static inline uint32_t mmu_rd(unsigned long entry)
{
    *(volatile uint32_t *)P4_MMU_FLASH_INDEX = (uint32_t)entry;
    return *(volatile uint32_t *)P4_MMU_FLASH_CONTENT;
}

__attribute__((always_inline)) static inline unsigned long mmu_entry_of(unsigned long vaddr)
{
    return (vaddr & P4_MMU_VADDR_MASK) >> P4_MMU_PAGE_SHIFT;
}

/*
 * Write the entries for a range. P4_SRAMCODE, and the only thing in this
 * file that is: it runs with the cache suspended, so every instruction it
 * executes and every byte it reads has to be somewhere other than the
 * window it is changing. Nothing in it prints, divides or copies a struct,
 * for the same reason.
 *
 * Reading entries needs none of this. ESP-IDF's own paddr-to-vaddr lookup
 * (esp_mm/esp_mmu_map.c:820) reads them under nothing but a mutex, because
 * selecting an entry with the index register does not change any mapping.
 */
/* Set when the other hart did not park for a window */
P4_SRAMDATA static volatile int flash_park_failed;

P4_SRAMCODE static void flash_map_entries(unsigned long entry,
                                          unsigned long page,
                                          unsigned long pages,
                                          unsigned long release,
                                          unsigned long flags)
{
    unsigned long status = csr_read(mstatus);
    unsigned long token;
    unsigned long i;

    /*
     * The timer is already live when the partition table is mapped. An
     * interrupt taken after L2 has been suspended would fetch the trap
     * entry and dispatcher from flash and stop before it could report why.
     * Preserve rather than assume the caller's interrupt state: this path
     * will later also be used after exec is running.
     */
    csr_clear(mstatus, MSTATUS_MIE);
    /* The other hart waits in SRAM meanwhile, or the window stays shut */
    if (!krnP4ParkOthers())
    {
        flash_park_failed = 1;
        if (status & MSTATUS_MIE)
            csr_set(mstatus, MSTATUS_MIE);
        return;
    }
    token = krnP4CacheOff();

    /* Whatever the scratch window held before, in the same window, so the
       cache is suspended once rather than twice */
    for (i = 0; i < release; i++)
        mmu_wr(entry + i, 0);

    for (i = 0; i < pages; i++)
        mmu_wr(entry + i, (uint32_t)(((page + i) & P4_MMU_FLASH_PAGE_MASK) |
                                     flags));

    krnP4CacheOn(token);
    krnP4UnparkOthers();

    if (status & MSTATUS_MIE)
        csr_set(mstatus, MSTATUS_MIE);
}

/*
 * Mirror the encryption-sensitive flag from a mapping the bootloader made.
 * The running XIP image guarantees that at least one valid flash entry
 * exists, and its flag says whether the cache decrypts mapped reads on this
 * board. Reading the eFuse a second way would add a silicon-revision-specific
 * dependency for information the live MMU already states unambiguously.
 */
static unsigned long flash_mapping_flags(void)
{
    unsigned long i;

    for (i = 0; i < P4_MMU_ENTRY_COUNT; i++)
    {
        uint32_t v = mmu_rd(i);

        if (v & P4_MMU_FLASH_VALID)
            return P4_MMU_FLASH_VALID | (v & P4_MMU_FLASH_SENSITIVE);
    }

    return P4_MMU_FLASH_VALID;
}

/*
 * Report every valid entry in the flash MMU, changing nothing.
 *
 * This is the first thing in this port to touch the flash controller's
 * register block at all, and what it prints is the map the bootloader left
 * behind: which pages of flash are reachable, at which addresses, and
 * therefore which entries are free for anything else. Deriving that from
 * the bootloader's source would be reasoning; reading it back is not.
 */
void krnP4FlashSurvey(void)
{
    unsigned long i;
    unsigned long valid = 0;

    krnP4PutStr("[flash] mmu   ");

    for (i = 0; i < P4_MMU_ENTRY_COUNT; i++)
    {
        uint32_t v = mmu_rd(i);

        if (!(v & P4_MMU_FLASH_VALID))
            continue;

        if (valid)
            krnP4PutStr(", ");

        krnP4PutStr("e");
        krnP4PutDec((uint32_t)i);
        krnP4PutStr(" -> page ");
        krnP4PutDec((uint32_t)(v & P4_MMU_FLASH_PAGE_MASK));
        valid++;
    }

    if (!valid)
        krnP4PutStr("no valid entries, which cannot be true while this "
                    "code is executing");

    krnP4PutStr("\n");
}

/*
 * Make a flash range readable at P4_FLASH_SCRATCH_VADDR.
 *
 * Returns the address the range starts at, or NULL. The range is rounded
 * out to whole 64 KB pages because that is the only granularity the MMU
 * has, so the caller gets back an address inside the first page rather
 * than at its start.
 */
void *krnP4FlashMap(unsigned long paddr, unsigned long len)
{
    unsigned long page;
    unsigned long last;
    unsigned long pages;
    unsigned long entry = mmu_entry_of(P4_FLASH_SCRATCH_VADDR);
    unsigned long i;

    /* Subtraction form, so an untrusted length cannot wrap the addition. */
    if (!len || paddr >= P4_FLASH_SIZE || len > P4_FLASH_SIZE - paddr)
        return NULL;

    /*
     * The 16 MB ceiling. Refusing here rather than creating an entry that
     * looks valid while the bootloader's 24-bit flash-address setup cannot
     * service it reliably.
     */
    if (paddr >= P4_FLASH_MMAP_LIMIT ||
        len > P4_FLASH_MMAP_LIMIT - paddr)
    {
        krnP4PutStr("[flash] range crosses the 16 MB cache mapping limit\n");
        return NULL;
    }

    page = paddr >> P4_MMU_PAGE_SHIFT;
    last = (paddr + len - 1) >> P4_MMU_PAGE_SHIFT;
    pages = last - page + 1;

    if (P4_FLASH_SCRATCH_VADDR + pages * P4_MMU_PAGE_SIZE > P4_FLASH_WINDOW_HIGH)
        return NULL;

    /*
     * Never write over a mapping that is already in use - the image's own
     * code is behind one of them. Entries this function mapped last time
     * are not in use, and are released rather than refused.
     */
    for (i = flash_scratch_pages; i < pages; i++)
    {
        if (mmu_rd(entry + i) & P4_MMU_FLASH_VALID)
        {
            krnP4PutStr("[flash] scratch entry ");
            krnP4PutDec((uint32_t)(entry + i));
            krnP4PutStr(" is already mapped\n");
            return NULL;
        }
    }

    flash_map_entries(entry, page, pages, flash_scratch_pages,
                      flash_mapping_flags());
    if (flash_park_failed)
    {
        flash_park_failed = 0;
        krnP4PutStr("[flash] the other hart did not park; not mapped\n");
        return NULL;
    }
    flash_scratch_pages = pages;

    /*
     * The range means something different now than whatever the cache last
     * held for it, so it has to be invalidated before the first read. This
     * is the data side of the same call the ELF loader needs for the
     * instruction side.
     */
    if (!krnP4CacheInvalidateFlash((void *)P4_FLASH_SCRATCH_VADDR,
                                   pages * P4_MMU_PAGE_SIZE))
    {
        krnP4PutStr("[flash] cache invalidate failed; not mapped\n");
        return NULL;
    }

    flash_scratch_paddr = page << P4_MMU_PAGE_SHIFT;

    return (void *)(P4_FLASH_SCRATCH_VADDR + (paddr - flash_scratch_paddr));
}

/*
 * The one scratch window is shared by every reader, so mapping and copying
 * are one step that no other hart or task may interleave with: the lock
 * holds interrupts masked on this hart and keeps the other out. A reader
 * that mapped the window and then lost it to the other hart's mapping
 * would copy from somebody else's range. The copy is bounded by the
 * caller's piece size (FLASHDISK_CHUNK). The boot-time callers of
 * krnP4FlashMap() run before the second hart exists and need no lock.
 */
P4_SRAMDATA static volatile ULONG flash_lock;

/* ESP32-P4 hw_ver1 SPI1 and eFuse read registers. */
#define SPI1_REG(off) (*(volatile uint32_t *)(0x5008D000UL + (off)))
#define SPI1_CMD        SPI1_REG(0x00)
#define SPI1_ADDR       SPI1_REG(0x04)
#define SPI1_CTRL       SPI1_REG(0x08)
#define SPI1_USER       SPI1_REG(0x18)
#define SPI1_USER1      SPI1_REG(0x1C)
#define SPI1_USER2      SPI1_REG(0x20)
#define SPI1_MOSI_DLEN  SPI1_REG(0x24)
#define SPI1_MISO_DLEN  SPI1_REG(0x28)
#define SPI1_MISC       SPI1_REG(0x34)
#define SPI1_CACHE_CTRL SPI1_REG(0x3C)
#define SPI1_DATA(n)    SPI1_REG(0x58 + 4 * (n))
#define SPI1_START      (1UL << 18)
#define SPI1_PROGRAM_ERASE (1UL << 17)
#define SPI1_BUSY       (SPI1_START | SPI1_PROGRAM_ERASE | 15UL)
#define SPI1_COMMAND    (1UL << 31)
#define SPI1_ADDRESS    (1UL << 30)
#define SPI1_MISO       (1UL << 28)
#define SPI1_MOSI       (1UL << 27)
#define SPI1_SINGLE_MASK ((7UL << 4) | (3UL << 8) | (3UL << 13) | \
                          (1UL << 20) | (3UL << 23))
#define SPI1_READ_ID    0x9FUL
#define SPI1_WINBOND_32M_ID 0x1940EFUL
#define SPI1_READ_CHUNK 512UL

#define P4_FLASH_SECTOR_SIZE P4_NOR_SECTOR
#define P4_LP_SYS_CTRL (*(volatile uint32_t *)0x50110008UL)
#define P4_LP_SYS_SW_RST (1UL << 1)

static int flash_spi1_supported;
P4_SRAMDATA static uint32_t flash_bounce[P4_FLASH_SECTOR_SIZE / 4]
    __attribute__((aligned(16)));
P4_SRAMDATA static uint32_t flash_spi1_buffer[SPI1_READ_CHUNK / 4];
P4_SRAMDATA static unsigned long flash_spi1_length;
P4_SRAMDATA static int flash_spi1_replace_sector;
P4_SRAMDATA static unsigned long flash_raw_length;
P4_SRAMDATA static unsigned long flash_sram_stack[768]
    __attribute__((aligned(16)));

int krnP4CallOnStack(int (*fn)(unsigned long), unsigned long arg,
                    void *stacktop);

static inline __attribute__((always_inline)) int spi1_wait(void)
{
    for (unsigned int n = 0; n < 100000; ++n)
        if (!(SPI1_CMD & SPI1_BUSY))
            return 1;
    return 0;
}

/* SPI1 can keep its state machine active while a program/erase runs.
 * Allow at least one second at the supported CPU clock rates, including
 * the W25Q256JV's 400 ms worst-case sector erase. */
#define SPI1_MUTATION_CYCLES 500000000UL
#define SPI1_MUTATION_POLLS  16000000UL

P4_SRAMCODE static int spi1_wait_mutation(void)
{
    uint32_t start = csr_read(mcycle);
    for (unsigned int polls = 0; polls < SPI1_MUTATION_POLLS; ++polls)
    {
        if (!(SPI1_CMD & SPI1_BUSY))
            return 1;
        if ((uint32_t)(csr_read(mcycle) - start) >= SPI1_MUTATION_CYCLES)
            break;
    }
    return 0;
}

P4_SRAMCODE static int spi1_command(unsigned int opcode, uint32_t address,
    const uint32_t *out, uint32_t *in, unsigned int bytes)
{
    int mutating = opcode == P4_NOR_PROGRAM4 || opcode == P4_NOR_ERASE4;
    int addressed = mutating || opcode == P4_NOR_READ4;

    if (!spi1_wait())
        return 0;
    SPI1_USER = SPI1_COMMAND | (in ? SPI1_MISO : 0) |
                (out ? SPI1_MOSI : 0) | (addressed ? SPI1_ADDRESS : 0);
    SPI1_USER1 = addressed ? 31UL << 26 : 0;
    SPI1_USER2 = (7UL << 28) | opcode;
    SPI1_ADDR = address;
    if (in)
        SPI1_MISO_DLEN = bytes * 8 - 1;
    if (out)
    {
        SPI1_MOSI_DLEN = bytes * 8 - 1;
        for (unsigned int i = 0; i < (bytes + 3) / 4; ++i)
            SPI1_DATA(i) = out[i];
    }

    SPI1_CMD = SPI1_START | (mutating ? SPI1_PROGRAM_ERASE : 0);
    if (mutating ? !spi1_wait_mutation() : !spi1_wait())
        return 0;
    if (in)
        for (unsigned int i = 0; i < (bytes + 3) / 4; ++i)
            in[i] = SPI1_DATA(i);
    return 1;
}

/* Wait for the NOR itself after the controller has accepted the command. */
P4_SRAMCODE static int spi1_wait_ready(uint32_t *status)
{
    uint32_t start = csr_read(mcycle);
    for (unsigned int polls = 0; polls < SPI1_MUTATION_POLLS; ++polls)
    {
        if (spi1_command(P4_NOR_READ_STATUS, 0, NULL, status, 1) &&
            !(*status & P4_NOR_BUSY))
            return 1;
        if ((uint32_t)(csr_read(mcycle) - start) >= SPI1_MUTATION_CYCLES)
            break;
    }
    return 0;
}

/* The controller registers and staging buffer are touched only while
 * the other hart and L2 are quiescent. A zero-length read probes JEDEC. */
P4_SRAMCODE static int flash_spi1_transfer(unsigned long paddr)
{
    unsigned long length = flash_spi1_length;
    unsigned long ctrl, user, user1, user2, miso, mosi, misc, cache_ctrl, addr;
    int ok;

    if (!spi1_wait())
        return 0;
    ctrl = SPI1_CTRL;
    user = SPI1_USER;
    user1 = SPI1_USER1;
    user2 = SPI1_USER2;
    miso = SPI1_MISO_DLEN;
    mosi = SPI1_MOSI_DLEN;
    misc = SPI1_MISC;
    cache_ctrl = SPI1_CACHE_CTRL;
    addr = SPI1_ADDR;

    SPI1_CTRL = ctrl & ~SPI1_SINGLE_MASK;
    SPI1_MISC = (misc & ~1UL) | 2UL; /* Flash on CS0 */
    SPI1_CACHE_CTRL = length || flash_spi1_replace_sector ?
                     cache_ctrl | 2UL : cache_ctrl & ~2UL;

    if (flash_spi1_replace_sector)
    {
        int result = p4_nor_replace(spi1_command, spi1_wait_ready,
                                    paddr, flash_bounce);
        if (result == P4_NOR_UNSAFE)
        {
            /* The flash may still be busy. Never return to XIP in this state. */
            P4_LP_SYS_CTRL |= P4_LP_SYS_SW_RST;
            for (;;)
                asm volatile("wfi");
        }
        ok = result == P4_NOR_READY;
    }
    else if (!length)
        ok = spi1_command(SPI1_READ_ID, 0, NULL, flash_spi1_buffer, 3);
    else
    {
        ok = 1;
        for (unsigned long offset = 0; offset < length; offset += P4_NOR_FIFO)
        {
            unsigned long bytes = length - offset;
            if (bytes > P4_NOR_FIFO)
                bytes = P4_NOR_FIFO;
            if (!spi1_command(P4_NOR_READ4, paddr + offset, NULL,
                              flash_spi1_buffer + offset / 4, bytes))
            {
                ok = 0;
                break;
            }
        }
    }

    SPI1_ADDR = addr;
    SPI1_CACHE_CTRL = cache_ctrl;
    SPI1_MISC = misc;
    SPI1_MISO_DLEN = miso;
    SPI1_MOSI_DLEN = mosi;
    SPI1_USER2 = user2;
    SPI1_USER1 = user1;
    SPI1_USER = user;
    SPI1_CTRL = ctrl;
    return ok;
}

/* The caller holds flash_lock and has local interrupts masked. This
 * wrapper never touches the caller's stack while L2 is suspended. */
P4_SRAMCODE static int flash_spi1_window(unsigned long paddr)
{
    unsigned long token;
    int ok;

    if (!krnP4ParkOthers())
        return 0;
    token = krnP4CacheOff();
    ok = krnP4CallOnStack(flash_spi1_transfer, paddr,
                         flash_sram_stack + 768);
    krnP4CacheOn(token);
    krnP4UnparkOthers();
    return ok;
}

static int flash_detect_spi1(void)
{
    unsigned long state;
    unsigned long revision = *(const volatile uint32_t *)0x5012D04CUL;
    unsigned long crypt = (*(const volatile uint32_t *)0x5012D038UL >> 18) & 7;
    int supported;

    if (P4_FLASH_SIZE != 0x02000000UL ||
        (revision & ((1UL << 23) | (7UL << 4))) != (1UL << 4) ||
        ((crypt ^ (crypt >> 1) ^ (crypt >> 2)) & 1))
        return 0;

    state = krnP4LockTake(&flash_lock);
    flash_spi1_length = 0;
    supported = flash_spi1_window(0) &&
                (flash_spi1_buffer[0] & 0xFFFFFFUL) == SPI1_WINBOND_32M_ID;
    krnP4LockRelease(&flash_lock, state);
    return supported;
}

static int flash_read4(unsigned long paddr, unsigned char *dest, unsigned long len)
{
    const unsigned char *staging = (const unsigned char *)flash_spi1_buffer;

    while (len)
    {
        unsigned long bytes = len > SPI1_READ_CHUNK ? SPI1_READ_CHUNK : len;
        unsigned long state = krnP4LockTake(&flash_lock);
        int ok;

        flash_spi1_length = bytes;
        ok = flash_spi1_window(paddr);
        if (ok)
            for (unsigned long i = 0; i < bytes; ++i)
                dest[i] = staging[i];
        krnP4LockRelease(&flash_lock, state);
        if (!ok)
            return 0;
        paddr += bytes;
        dest += bytes;
        len -= bytes;
    }
    return 1;
}

int krnP4FlashCopy(unsigned long paddr, void *dest, unsigned long len)
{
    unsigned long state;
    const unsigned char *src;

    if (!dest || !len || paddr >= P4_FLASH_SIZE || len > P4_FLASH_SIZE - paddr)
        return 0;
    if (paddr >= P4_FLASH_MMAP_LIMIT || len > P4_FLASH_MMAP_LIMIT - paddr)
        return flash_spi1_supported && flash_read4(paddr, dest, len);

    state = krnP4LockTake(&flash_lock);
    src = krnP4FlashMap(paddr, len);

    if (src != NULL)
    {
        unsigned long n;

        if ((((unsigned long)src | (unsigned long)dest | len) & 3) == 0)
        {
            const volatile uint32_t *s32 = (const volatile uint32_t *)src;
            uint32_t *d32 = dest;

            for (n = 0; n < len / 4; n++)
                d32[n] = s32[n];
        }
        else
        {
            unsigned char *d = dest;

            for (n = 0; n < len; n++)
                d[n] = src[n];
        }
    }
    krnP4LockRelease(&flash_lock, state);
    return src != NULL;
}

/*
 * Writing flash at run time, one 4 KB sector at a time.
 *
 * Callers use the bounded partition or A/B entry points below. The active
 * kernel and its BSP are outside either write path.
 *
 * The erase and program go through the mask ROM's legacy SPI flash routines
 * (esp32p4.rom.ld; identical in the base and the ECO5 ROM). While they run
 * the flash cannot be read, so the window is the one flash_map_entries()
 * uses: interrupts masked, the other hart parked in SRAM, L2 suspended.
 * The ROM routines push frames, and a task's stack is usually in PSRAM,
 * which the suspended L2 no longer reaches, so they run on a stack of
 * their own in SRAM (krnP4CallOnStack, sramstack.S). The source bytes are
 * copied to an SRAM bounce buffer first for the same reason.
 *
 * A sector erase holds both harts for tens of milliseconds. Each sector
 * leaves the cache-off window before the next one is compared or written.
 */
#define P4_ROM_SPIFLASH_ERASE_SECTOR    0x4FC0014CUL
#define P4_ROM_SPIFLASH_WRITE           0x4FC00154UL

typedef int (*rom_spiflash_erase_sector_t)(uint32_t sector);
typedef int (*rom_spiflash_write_t)(uint32_t dest, const uint32_t *src,
                                    int32_t len);

P4_SRAMCODE static int flash_sector_rom(unsigned long paddr)
{
    rom_spiflash_erase_sector_t erase =
        (rom_spiflash_erase_sector_t)P4_ROM_SPIFLASH_ERASE_SECTOR;
    rom_spiflash_write_t write = (rom_spiflash_write_t)P4_ROM_SPIFLASH_WRITE;
    int rc;

    rc = erase((uint32_t)(paddr / P4_FLASH_SECTOR_SIZE));
    if (rc == 0)
        rc = write((uint32_t)paddr, flash_bounce,
                   (int32_t)P4_FLASH_SECTOR_SIZE);
    return rc;
}

typedef int (*FlashRomWorker)(unsigned long paddr);

/* Run each ROM mutation on the SRAM stack with both harts/cache quiesced. */
P4_SRAMCODE static int flash_rom_window(unsigned long paddr,
                                        FlashRomWorker worker)
{
    unsigned long status = csr_read(mstatus);
    unsigned long token;
    int rc;

    csr_clear(mstatus, MSTATUS_MIE);
    if (!krnP4ParkOthers())
    {
        if (status & MSTATUS_MIE)
            csr_set(mstatus, MSTATUS_MIE);
        return -1;
    }
    token = krnP4CacheOff();

    rc = krnP4CallOnStack(worker, paddr,
                          &flash_sram_stack[sizeof(flash_sram_stack) /
                                            sizeof(flash_sram_stack[0])]);

    krnP4CacheOn(token);
    krnP4UnparkOthers();

    if (status & MSTATUS_MIE)
        csr_set(mstatus, MSTATUS_MIE);
    return rc;
}

/* NVS programs pre-erased bytes through the ROM's raw write entry point. */
P4_SRAMCODE static int flash_program_rom(unsigned long paddr)
{
    rom_spiflash_write_t write = (rom_spiflash_write_t)P4_ROM_SPIFLASH_WRITE;
    return write((uint32_t)paddr, flash_bounce, (int32_t)flash_raw_length);
}

P4_SRAMCODE static int flash_erase_rom(unsigned long paddr)
{
    rom_spiflash_erase_sector_t erase =
        (rom_spiflash_erase_sector_t)P4_ROM_SPIFLASH_ERASE_SECTOR;
    return erase((uint32_t)(paddr / P4_FLASH_SECTOR_SIZE));
}

/* Shares flash_lock with the reader, so no copy interleaves with a write. */
static int flash_program_sector(unsigned long paddr, const void *src)
{
    unsigned long state;
    unsigned long n;
    int rc;
    int direct = paddr >= P4_FLASH_MMAP_LIMIT;

    if (paddr % P4_FLASH_SECTOR_SIZE ||
        paddr >= P4_FLASH_SIZE || P4_FLASH_SECTOR_SIZE > P4_FLASH_SIZE - paddr ||
        (direct && !flash_spi1_supported))
        return 0;

    state = krnP4LockTake(&flash_lock);

    if (((unsigned long)src & 3) == 0)
    {
        const uint32_t *s32 = src;

        for (n = 0; n < P4_FLASH_SECTOR_SIZE / 4; n++)
            flash_bounce[n] = s32[n];
    }
    else
    {
        const unsigned char *s = src;
        unsigned char *d = (unsigned char *)flash_bounce;

        for (n = 0; n < P4_FLASH_SECTOR_SIZE; n++)
            d[n] = s[n];
    }

    if (direct)
    {
        flash_spi1_replace_sector = 1;
        rc = !flash_spi1_window(paddr);
        flash_spi1_replace_sector = 0;
    }
    else
        rc = flash_rom_window(paddr, flash_sector_rom);
    if (!direct && !rc)
    {
        const volatile uint32_t *written = krnP4FlashMap(paddr, P4_FLASH_SECTOR_SIZE);

        if (!written)
            rc = -1;
        else
            for (n = 0; n < P4_FLASH_SECTOR_SIZE / sizeof(*written); n++)
                if (written[n] != flash_bounce[n])
                {
                    rc = -1;
                    break;
                }
    }

    krnP4LockRelease(&flash_lock, state);
    return rc == 0;
}

static int flash_source_in_scratch(const void *src, unsigned long length)
{
    unsigned long start = (unsigned long)(uintptr_t)src;
    unsigned long end;
    unsigned long scratch_end = P4_FLASH_SCRATCH_VADDR + P4_FLASH_MMAP_LIMIT;

    if (length > ~0UL - start)
        return 1;
    end = start + length;
    return start < scratch_end && end > P4_FLASH_SCRATCH_VADDR;
}

/*
 * Program an NVS range without erasing it. First check the whole range for
 * NOR-compatible 1-to-0 transitions under flash_lock, then program in
 * 4 KiB SRAM chunks and verify the resulting bytes. This keeps another
 * flash user from invalidating the preflight between checking and writing.
 */
int krnP4FlashNvsProgram(unsigned long paddr, const void *src,
                         unsigned long length)
{
    const unsigned char *input = src;
    const volatile unsigned char *mapped;
    unsigned long state, offset, i;
    int ok = 0;

    if (!src || !length || ((paddr | length) & 3) ||
        paddr >= P4_FLASH_MMAP_LIMIT ||
        length > P4_FLASH_MMAP_LIMIT - paddr ||
        paddr >= P4_FLASH_SIZE || length > P4_FLASH_SIZE - paddr ||
        flash_source_in_scratch(src, length))
        return 0;

    state = krnP4LockTake(&flash_lock);
    if (mmu_rd(mmu_entry_of(P4_FLASH_WINDOW_LOW)) & P4_MMU_FLASH_SENSITIVE)
        goto done;

    mapped = krnP4FlashMap(paddr, length);
    if (!mapped)
        goto done;
    for (i = 0; i < length; i++)
        if ((mapped[i] & input[i]) != input[i])
            goto done;

    for (offset = 0; offset < length; )
    {
        unsigned long bytes = length - offset;
        unsigned char *staging = (unsigned char *)flash_bounce;

        if (bytes > sizeof(flash_bounce))
            bytes = sizeof(flash_bounce);
        for (i = 0; i < bytes; i++)
            staging[i] = input[offset + i];
        flash_raw_length = bytes;
        if (flash_rom_window(paddr + offset, flash_program_rom) != 0)
            goto done;
        offset += bytes;
    }

    mapped = krnP4FlashMap(paddr, length);
    if (!mapped)
        goto done;
    for (i = 0; i < length; i++)
        if (mapped[i] != input[i])
            goto done;
    ok = 1;

done:
    krnP4LockRelease(&flash_lock, state);
    return ok;
}

/* Erase only whole 4096-byte NVS sectors, then verify the complete range. */
int krnP4FlashNvsErase(unsigned long paddr, unsigned long length)
{
    const volatile unsigned char *mapped;
    unsigned long state, offset, i;
    int ok = 0;

    if (!length || (paddr & (P4_FLASH_SECTOR_SIZE - 1)) ||
        (length & (P4_FLASH_SECTOR_SIZE - 1)) ||
        paddr >= P4_FLASH_MMAP_LIMIT ||
        length > P4_FLASH_MMAP_LIMIT - paddr ||
        paddr >= P4_FLASH_SIZE || length > P4_FLASH_SIZE - paddr)
        return 0;

    state = krnP4LockTake(&flash_lock);
    if (mmu_rd(mmu_entry_of(P4_FLASH_WINDOW_LOW)) & P4_MMU_FLASH_SENSITIVE)
        goto done;

    for (offset = 0; offset < length; offset += P4_FLASH_SECTOR_SIZE)
        if (flash_rom_window(paddr + offset, flash_erase_rom) != 0)
            goto done;

    mapped = krnP4FlashMap(paddr, length);
    if (!mapped)
        goto done;
    for (i = 0; i < length; i++)
        if (mapped[i] != 0xff)
            goto done;
    ok = 1;

done:
    krnP4LockRelease(&flash_lock, state);
    return ok;
}

#ifdef P4_FLASHDISK_CONFIG
#define FLASHDISK_UNIT(type, subtype, label, offset, length, writable, bootpri) \
    { type, subtype, label, offset, length, writable, bootpri },
static const struct P4FlashDiskConfig disk_config[] =
{
#include P4_FLASHDISK_CONFIG
    {0}
};
#undef FLASHDISK_UNIT

#define FLASHDISK_COUNT (sizeof(disk_config) / sizeof(*disk_config) - 1)
_Static_assert(FLASHDISK_COUNT <= P4_FLASHDISK_MAX_UNITS, "too many flashdisk units");
#else
#define disk_config NULL
#define FLASHDISK_COUNT P4_FLASHDISK_MAX_UNITS
#endif
static struct P4FlashDiskExtent disk_extents[P4_FLASHDISK_MAX_UNITS];

void krnP4FlashDiskInit(void)
{
    const unsigned char *table = krnP4FlashMap(P4_PARTTABLE_OFFSET, P4_PARTTABLE_SIZE);
    int encrypted = (mmu_rd(mmu_entry_of(P4_FLASH_WINDOW_LOW)) & P4_MMU_FLASH_SENSITIVE) != 0;
    uint32_t readable = P4_FLASH_SIZE < P4_FLASH_MMAP_LIMIT ?
                        P4_FLASH_SIZE : P4_FLASH_MMAP_LIMIT;

    flash_spi1_supported = !encrypted && flash_detect_spi1();
    if (flash_spi1_supported)
        readable = P4_FLASH_SIZE;

    if (!p4_flashdisk_resolve(table, P4_PARTTABLE_SIZE, P4_PARTTABLE_OFFSET,
                             P4_FLASH_SIZE, readable, encrypted, disk_config,
                             disk_extents, FLASHDISK_COUNT))
    {
        krnP4PutStr("[flashdisk] cannot use the flash partition table\n");
        return;
    }
#if !defined(P4_FLASHDISK_CONFIG) && defined(P4_BOARD_D1001) && !defined(P4_FLASH_LAYOUT_AB)
    /* Preserve legacy D1001 unit 0 when its disk is embedded in the BSP.
     * Other units still come from the partition table. */
    static const struct P4FlashDiskConfig legacy_bsp =
    {
        0x40, 0, "arosbsp", P4_BOARD_FLASHDISK_PART_OFFSET,
        P4_BOARD_FLASHDISK_SIZE, 0, P4_FLASHDISK_BOOTPRI
    };
    struct P4FlashDiskExtent legacy;
    if (p4_flashdisk_resolve(table, P4_PARTTABLE_SIZE, P4_PARTTABLE_OFFSET,
                            P4_FLASH_SIZE, readable, encrypted,
                            &legacy_bsp, &legacy, 1) && legacy.size)
        disk_extents[0] = legacy;
#endif
}

const struct P4FlashDiskExtent *krnP4FlashDiskUnit(unsigned long unit)
{
    if (unit >= FLASHDISK_COUNT || !disk_extents[unit].size)
        return NULL;
    return &disk_extents[unit];
}

int krnP4FlashDiskWriteSector(unsigned long unit, unsigned long offset, const void *src)
{
    const struct P4FlashDiskExtent *extent = krnP4FlashDiskUnit(unit);

    if (!extent || !extent->writable || !src || (offset & (P4_FLASH_SECTOR_SIZE - 1)) ||
        offset >= extent->size || P4_FLASH_SECTOR_SIZE > extent->size - offset)
        return 0;
    return flash_program_sector(extent->base + offset, src);
}

int krnP4FlashNvsResolve(const char *label, int writable,
                         struct P4FlashDiskExtent *region)
{
    const unsigned char *table;
    unsigned long state;
    uint32_t write_limit = P4_FLASH_SIZE < P4_FLASH_MMAP_LIMIT ?
                           P4_FLASH_SIZE : P4_FLASH_MMAP_LIMIT;
    uint32_t mapped_limit;
    int secure_mapping, ok;

    if (!region)
        return 0;
    *region = (struct P4FlashDiskExtent){0};

    state = krnP4LockTake(&flash_lock);
    secure_mapping =
        (mmu_rd(mmu_entry_of(P4_FLASH_WINDOW_LOW)) & P4_MMU_FLASH_SENSITIVE) != 0;
    /* Reads may use SPI1 above 16 MiB; NVS writes initially stay MMU-mapped. */
    mapped_limit = writable ? write_limit :
        (flash_spi1_supported ? P4_FLASH_SIZE : write_limit);
    table = krnP4FlashMap(P4_PARTTABLE_OFFSET, P4_PARTTABLE_SIZE);
    ok = table && p4_flashdisk_resolve_nvs(table, P4_PARTTABLE_SIZE,
        P4_PARTTABLE_OFFSET, P4_FLASH_SIZE, mapped_limit, secure_mapping,
        label, writable, region);
    krnP4LockRelease(&flash_lock, state);
    return ok;
}

static inline uint16_t rd16(const unsigned char *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* A partition label is 16 bytes, NUL padded rather than NUL terminated */
static int label_match(const unsigned char *label, const char *want)
{
    int i;

    for (i = 0; i < 16; i++)
    {
        if (want[i] != (char)label[i])
            return 0;
        if (!want[i])
            return 1;
    }

    return want[16] == 0;
}

static void put_label(const unsigned char *p)
{
    int i;

    for (i = 0; i < 16 && p[i]; i++)
        krnP4PutC((char)p[i]);
    for (; i < 16; i++)
        krnP4PutC(' ');
}

/*
 * Walk the partition table and report it, optionally resolving one entry.
 *
 * The format is a run of 32 byte records at flash offset 0x8000: magic
 * 0x50AA is a partition, 0xEBEB is the MD5 marker that ends the run, and
 * magic 0xFFFF with type and subtype 0xFF is the terminator the bootloader
 * accepts at any index above the first. Anything else means the table is
 * not a table, and that is treated as fatal rather than skipped: a
 * mis-parse here would resolve the package to an arbitrary flash offset.
 *
 * The MD5 is deliberately not verified. The ROM's MD5 entry points move
 * between silicon revisions - 0x4FC005EC in the base ROM linker script
 * against 0x4FC005E0 in the ECO5 one - so hardcoding them would tie this
 * port to pre-ECO5 parts for a check against a corruption mode the build
 * already prevents. The magics and the terminator are checked instead.
 *
 * Returns 1 when a wanted partition was found, 0 when the table parsed but
 * held no such entry, and -1 when the table did not parse.
 */
int krnP4PartitionScan(unsigned char want_type, const char *want_label,
                       unsigned long *out_off, unsigned long *out_size,
                       int report)
{
    const unsigned char *tbl;
    unsigned long i;
    int found = 0;

    tbl = krnP4FlashMap(P4_PARTTABLE_OFFSET, P4_PARTTABLE_SIZE);
    if (!tbl)
    {
        krnP4PutStr("[flash] could not map the partition table\n");
        return -1;
    }

    for (i = 0; i < P4_PARTTABLE_ENTRIES; i++)
    {
        const unsigned char *e = tbl + i * 32;
        uint16_t magic = rd16(e);
        unsigned long off, size;
        int match;

        if (magic == P4_PART_MD5_MAGIC)
            break;

        if (magic == P4_PART_TERMINATOR && e[2] == 0xFF && e[3] == 0xFF)
        {
            if (i == 0)
            {
                krnP4PutStr("[flash] the partition table is empty\n");
                return -1;
            }
            break;
        }

        if (magic != P4_PART_MAGIC)
        {
            krnP4PutStr("[flash] entry ");
            krnP4PutDec((uint32_t)i);
            krnP4PutStr(" has magic ");
            krnP4PutHex32(magic);
            krnP4PutStr(", not a partition table\n");
            return -1;
        }

        off = rd32(e + 4);
        size = rd32(e + 8);

        if (!size || off >= P4_FLASH_SIZE || size > P4_FLASH_SIZE - off)
        {
            krnP4PutStr("[flash] entry ");
            krnP4PutDec((uint32_t)i);
            krnP4PutStr(" does not fit the chip\n");
            return -1;
        }

        match = (e[2] == want_type) && want_label &&
                label_match(e + 12, want_label);

        if (report)
        {
            krnP4PutStr("[flash] part  ");
            put_label(e + 12);
            krnP4PutStr(" type ");
            krnP4PutHex32(e[2]);
            krnP4PutStr(" sub ");
            krnP4PutHex32(e[3]);
            krnP4PutStr(" at ");
            krnP4PutHex32((uint32_t)off);
            krnP4PutStr(" size ");
            krnP4PutHex32((uint32_t)size);
            if (match)
                krnP4PutStr("  <- wanted");
            krnP4PutStr("\n");
        }

        if (match && !found)
        {
            if (out_off)
                *out_off = off;
            if (out_size)
                *out_size = size;
            found = 1;
        }
    }

    return found;
}

/* Only the first instruction mapping identifies the running app. OTA metadata
 * states a requested boot, not which image the bootloader actually loaded
 * after a fallback. No read modifies an MMU entry here. Boot-time only, before
 * the other hart can contend for the index register. */
#if defined(P4_FLASH_LAYOUT_AB)
static struct P4ABLayout update_layout;
static int update_ready;

int krnP4ABLayout(struct P4ABLayout *layout)
{
    uint32_t entry = mmu_rd(mmu_entry_of(P4_FLASH_WINDOW_LOW));
    unsigned long ota_offset, ota_size;
    const unsigned char *table;
    int result;

    if (!(entry & P4_MMU_FLASH_VALID) || (entry & P4_MMU_FLASH_SENSITIVE))
        return P4_AB_LAYOUT_WRONG_SLOT;
    if (krnP4PartitionScan(1, "otadata", &ota_offset, &ota_size, 0) != 1 ||
        ota_offset != P4_BOARD_OTADATA_OFFSET || ota_size != P4_BOARD_OTADATA_BYTES)
        return P4_AB_LAYOUT_BAD_TABLE;
    table = krnP4FlashMap(P4_PARTTABLE_OFFSET, P4_PARTTABLE_SIZE);
    result = p4_ab_layout_resolve(table, P4_PARTTABLE_SIZE, P4_PARTTABLE_OFFSET,
        P4_FLASH_SIZE, P4_FLASH_MMAP_LIMIT,
        (entry & P4_MMU_FLASH_PAGE_MASK) << P4_MMU_PAGE_SHIFT, layout);
    if (result == P4_AB_LAYOUT_OK)
    {
        update_layout = *layout;
        update_ready = 1;
    }
    return result;
}

static int flash_within_sector(unsigned long pos, const struct P4ABExtent *extent)
{
    return pos >= extent->offset && pos - extent->offset <= extent->size - P4_FLASH_SECTOR_SIZE;
}

int krnP4FlashUpdateSector(unsigned long pos, const void *data)
{
    static const struct P4ABExtent ota = { P4_BOARD_OTADATA_OFFSET, P4_BOARD_OTADATA_BYTES };
    unsigned inactive = 1U - update_layout.active_slot;

    if (!update_ready || (pos & (P4_FLASH_SECTOR_SIZE - 1)) ||
        (!flash_within_sector(pos, &update_layout.app[inactive]) &&
         !flash_within_sector(pos, &ota)))
        return 0;
    return flash_program_sector(pos, data);
}
#endif
