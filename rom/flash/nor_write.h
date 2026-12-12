/* Internal NOR block update. The caller serializes access for the entire call.
 * replace() erases, programs and verifies one sector before returning success.
 */
#ifndef AROS_FLASH_NOR_WRITE_H
#define AROS_FLASH_NOR_WRITE_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

struct NorRegion
{
    void *context;
    uint64_t size;
    size_t erase_size;
    int (*read)(void *context, uint64_t offset, void *sector);
    int (*replace)(void *context, uint64_t offset, const void *sector);
};

static inline int nor_write(const struct NorRegion *region, uint64_t offset,
    const void *data, size_t length, void *scratch, size_t *completed)
{
    const unsigned char *src = data;
    unsigned char *sector = scratch;

    *completed = 0;
    if (!region->erase_size || region->size % region->erase_size ||
        offset > region->size || length > region->size - offset ||
        (length && (!data || !scratch)))
        return 0;
    while (length)
    {
        size_t within = offset % region->erase_size;
        uint64_t start = offset - within;
        size_t piece = region->erase_size - within;

        if (piece > length)
            piece = length;
        if (!region->read(region->context, start, sector))
            return 0;
        if (memcmp(sector + within, src, piece))
        {
            memcpy(sector + within, src, piece);
            if (!region->replace(region->context, start, sector))
                return 0;
        }
        offset += piece;
        src += piece;
        length -= piece;
        *completed += piece;
    }
    return 1;
}

#endif
