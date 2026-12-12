/* Host model for the four-byte NOR sector replacement protocol. */
#include "../../kernel/flash_spi1_nor.h"
#include "../../../../rom/flash/nor_write.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define HIGH_ADDRESS 0x01020000u
#define LOW_ALIAS 0x00020000u

static uint32_t high[P4_NOR_SECTOR / 4], low[P4_NOR_SECTOR / 4];
static uint32_t status;
static unsigned int erases, programs, polls, write_disables;
static int reject_enable, protected, bad_erase, corrupt_program, timeout;

static int command(unsigned int opcode, uint32_t address,
                   const uint32_t *out, uint32_t *in, unsigned int bytes)
{
    size_t index;
    switch (opcode)
    {
        case P4_NOR_WRITE_ENABLE:
            assert(!(status & P4_NOR_BUSY));
            if (!reject_enable)
                status |= P4_NOR_WEL;
            return 1;
        case P4_NOR_WRITE_DISABLE:
            assert(!(status & P4_NOR_BUSY));
            status &= ~P4_NOR_WEL;
            ++write_disables;
            return 1;
        case P4_NOR_READ_STATUS:
            assert(bytes == 1 && in && !out);
            *in = status;
            return 1;
    }

    assert(address != LOW_ALIAS);
    assert(address >= HIGH_ADDRESS && address < HIGH_ADDRESS + P4_NOR_SECTOR);
    index = (address - HIGH_ADDRESS) / 4;
    switch (opcode)
    {
        case P4_NOR_READ4:
            assert(in && !out && !(status & P4_NOR_BUSY));
            assert(bytes == P4_NOR_FIFO && address % P4_NOR_FIFO == 0);
            memcpy(in, high + index, bytes);
            return 1;
        case P4_NOR_ERASE4:
            assert(address == HIGH_ADDRESS && bytes == 0 && !in && !out);
            assert(status == P4_NOR_WEL);
            ++erases;
            if (protected)
                return 1;
            if (!bad_erase)
                memset(high, 0xff, sizeof(high));
            status = P4_NOR_BUSY;
            return 1;
        case P4_NOR_PROGRAM4:
            assert(out && !in && status == P4_NOR_WEL);
            assert(bytes == P4_NOR_FIFO && address % 256 + bytes <= 256);
            ++programs;
            for (size_t i = 0; i < bytes / 4; ++i)
                high[index + i] &= out[i];
            if (corrupt_program)
                high[index] ^= 1;
            status = P4_NOR_BUSY;
            return 1;
        default:
            assert(0);
            return 0;
    }
}

static int wait_ready(uint32_t *result)
{
    ++polls;
    if (timeout && (status & P4_NOR_BUSY))
        return 0;
    status &= ~P4_NOR_BUSY;
    *result = status;
    return 1;
}

static void reset_model(void)
{
    memset(high, 0x96, sizeof(high));
    memset(low, 0x6a, sizeof(low));
    status = erases = programs = polls = write_disables = 0;
    reject_enable = protected = bad_erase = corrupt_program = timeout = 0;
}

static int read_sector(void *context, uint64_t offset, void *sector)
{
    uint32_t *words = sector;
    (void)context;
    assert(offset == 0);
    for (unsigned int i = 0; i < P4_NOR_SECTOR; i += P4_NOR_FIFO)
        if (!command(P4_NOR_READ4, HIGH_ADDRESS + i, 0,
                     words + i / 4, P4_NOR_FIFO))
            return 0;
    return 1;
}

static int replace_sector(void *context, uint64_t offset, const void *sector)
{
    (void)context;
    assert(offset == 0);
    return p4_nor_replace(command, wait_ready, HIGH_ADDRESS, sector) == P4_NOR_READY;
}

static void test_partial_write(void)
{
    struct NorRegion region = {0, P4_NOR_SECTOR, P4_NOR_SECTOR,
                               read_sector, replace_sector};
    uint32_t scratch[P4_NOR_SECTOR / 4];
    unsigned char update[3] = {0x21, 0x45, 0xa3};
    const unsigned char *contents = (const unsigned char *)high;
    size_t written;

    reset_model();
    assert(nor_write(&region, 63, update, sizeof(update), scratch, &written));
    assert(written == sizeof(update) && erases == 1);
    assert(memcmp(contents + 63, update, sizeof(update)) == 0);
    for (size_t i = 0; i < P4_NOR_SECTOR; ++i)
        if (i < 63 || i >= 63 + sizeof(update))
            assert(contents[i] == 0x96);
    assert(nor_write(&region, 63, update, sizeof(update), scratch, &written));
    assert(written == sizeof(update) && erases == 1);

    corrupt_program = 1;
    update[0] ^= 1;
    assert(!nor_write(&region, 63, update, sizeof(update), scratch, &written));
    assert(written == 0 && erases == 2);
}

int main(void)
{
    uint32_t sector[P4_NOR_SECTOR / 4];
    memset(sector, 0xb5, sizeof(sector));
    memset(sector + P4_NOR_FIFO / 4, 0xff, P4_NOR_FIFO);

    reset_model();
    assert(p4_nor_replace(command, wait_ready, HIGH_ADDRESS, sector) == P4_NOR_READY);
    assert(erases == 1 && programs == P4_NOR_SECTOR / P4_NOR_FIFO - 1);
    assert(polls == programs + 2 && status == 0);
    assert(memcmp(high, sector, sizeof(high)) == 0);
    for (size_t i = 0; i < sizeof(low) / sizeof(low[0]); ++i)
        assert(low[i] == 0x6a6a6a6a);

    reset_model();
    assert(p4_nor_replace(command, wait_ready, HIGH_ADDRESS + 1, sector) == P4_NOR_ERROR);
    assert(!erases && !programs && !polls);

    reset_model();
    reject_enable = 1;
    assert(p4_nor_replace(command, wait_ready, HIGH_ADDRESS, sector) == P4_NOR_ERROR);
    assert(!erases && !programs && write_disables == 1);

    reset_model();
    protected = 1;
    assert(p4_nor_replace(command, wait_ready, HIGH_ADDRESS, sector) == P4_NOR_ERROR);
    assert(erases == 1 && !programs && write_disables == 1);
    assert(high[0] == 0x96969696);

    reset_model();
    bad_erase = 1;
    assert(p4_nor_replace(command, wait_ready, HIGH_ADDRESS, sector) == P4_NOR_ERROR);
    assert(erases == 1 && !programs && high[0] == 0x96969696);

    reset_model();
    corrupt_program = 1;
    assert(p4_nor_replace(command, wait_ready, HIGH_ADDRESS, sector) == P4_NOR_ERROR);
    assert(high[0] != sector[0] && status == 0);

    reset_model();
    timeout = 1;
    assert(p4_nor_replace(command, wait_ready, HIGH_ADDRESS, sector) == P4_NOR_UNSAFE);
    assert(erases == 1 && !programs && status == P4_NOR_BUSY);

    test_partial_write();
    puts("SPI1 NOR protocol tests passed.");
    return 0;
}
