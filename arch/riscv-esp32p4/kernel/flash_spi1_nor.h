/* Four-byte program/erase protocol for the W25Q256JV. */
#ifndef P4_FLASH_SPI1_NOR_H
#define P4_FLASH_SPI1_NOR_H

#include <stdint.h>

#define P4_NOR_SECTOR 4096u
#define P4_NOR_FIFO 64u
_Static_assert(256u % P4_NOR_FIFO == 0, "FIFO chunks must divide a NOR page");
#define P4_NOR_READY 0
#define P4_NOR_ERROR 1
#define P4_NOR_UNSAFE 2

#define P4_NOR_WRITE_DISABLE 0x04u
#define P4_NOR_READ_STATUS 0x05u
#define P4_NOR_WRITE_ENABLE 0x06u
#define P4_NOR_PROGRAM4 0x12u
#define P4_NOR_READ4 0x13u
#define P4_NOR_ERASE4 0x21u
#define P4_NOR_BUSY 1u
#define P4_NOR_WEL 2u

typedef int (*P4NorCommand)(unsigned int opcode, uint32_t address,
    const uint32_t *out, uint32_t *in, unsigned int bytes);
typedef int (*P4NorWaitReady)(uint32_t *status);

/* Inlined into the SRAM worker. The transport selects CS0 and holds the
 * cache off until the caller can prove that the chip is ready for XIP. */
static inline __attribute__((always_inline)) int p4_nor_mutate(
    P4NorCommand command, P4NorWaitReady wait_ready, unsigned int opcode,
    uint32_t address, const uint32_t *out, unsigned int bytes)
{
    uint32_t status;
    int submitted;

    if (!command(P4_NOR_WRITE_ENABLE, 0, 0, 0, 0) ||
        !command(P4_NOR_READ_STATUS, 0, 0, &status, 1) ||
        (status & (P4_NOR_BUSY | P4_NOR_WEL)) != P4_NOR_WEL)
    {
        if (!wait_ready(&status) ||
            !command(P4_NOR_WRITE_DISABLE, 0, 0, 0, 0))
            return P4_NOR_UNSAFE;
        return P4_NOR_ERROR;
    }

    submitted = command(opcode, address, out, 0, bytes);
    if (!wait_ready(&status))
        return P4_NOR_UNSAFE;
    if (!submitted || (status & P4_NOR_WEL))
    {
        if (!command(P4_NOR_WRITE_DISABLE, 0, 0, 0, 0))
            return P4_NOR_UNSAFE;
        return P4_NOR_ERROR;
    }
    return P4_NOR_READY;
}

static inline __attribute__((always_inline)) int p4_nor_replace(
    P4NorCommand command, P4NorWaitReady wait_ready, uint32_t address,
    const uint32_t *sector)
{
    uint32_t received[P4_NOR_FIFO / 4], status;
    unsigned int offset, i;
    int rc;

    if (address % P4_NOR_SECTOR)
        return P4_NOR_ERROR;
    if (!wait_ready(&status))
        return P4_NOR_UNSAFE;
    rc = p4_nor_mutate(command, wait_ready, P4_NOR_ERASE4, address, 0, 0);
    if (rc != P4_NOR_READY)
        return rc;

    for (offset = 0; offset < P4_NOR_SECTOR; offset += P4_NOR_FIFO)
    {
        if (!command(P4_NOR_READ4, address + offset, 0, received, P4_NOR_FIFO))
            return P4_NOR_ERROR;
        for (i = 0; i < P4_NOR_FIFO / 4; ++i)
            if (received[i] != UINT32_MAX)
                return P4_NOR_ERROR;
    }

    /* Each FIFO write stays within a single 256-byte page. */
    for (offset = 0; offset < P4_NOR_SECTOR; offset += P4_NOR_FIFO)
    {
        for (i = 0; i < P4_NOR_FIFO / 4; ++i)
            if (sector[offset / 4 + i] != UINT32_MAX)
                break;
        if (i == P4_NOR_FIFO / 4)
            continue;
        rc = p4_nor_mutate(command, wait_ready, P4_NOR_PROGRAM4,
                           address + offset, sector + offset / 4, P4_NOR_FIFO);
        if (rc != P4_NOR_READY)
            return rc;
    }

    for (offset = 0; offset < P4_NOR_SECTOR; offset += P4_NOR_FIFO)
    {
        if (!command(P4_NOR_READ4, address + offset, 0, received, P4_NOR_FIFO))
            return P4_NOR_ERROR;
        for (i = 0; i < P4_NOR_FIFO / 4; ++i)
            if (received[i] != sector[offset / 4 + i])
                return P4_NOR_ERROR;
    }
    return P4_NOR_READY;
}

#endif
