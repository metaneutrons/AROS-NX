/* Host regression test for erase geometry, failed writes and sector preservation. */
#include "../nor_write.h"
#include <assert.h>

struct Model
{
    unsigned char bytes[131072];
    size_t sector, writes, reads;
    int fail_second;
};

static int read_sector(void *context, uint64_t off, void *dest)
{
    struct Model *m = context;
    assert(off % m->sector == 0 && off + m->sector <= sizeof(m->bytes));
    memcpy(dest, m->bytes + off, m->sector);
    m->reads++;
    return 1;
}

static int replace_sector(void *context, uint64_t off, const void *src)
{
    struct Model *m = context;
    if (m->fail_second && off == m->sector)
        return 0;
    memcpy(m->bytes + off, src, m->sector);
    m->writes++;
    return 1;
}

static void check(size_t sector)
{
    struct Model m = {.sector = sector, .fail_second = 1};
    struct NorRegion region = {&m, 2 * sector, sector, read_sector, replace_sector};
    unsigned char scratch[65536], data[1024];
    size_t count;

    memset(data, 0x5a, sizeof(data));
    assert(!nor_write(&region, UINT64_MAX, data, sizeof(data), scratch, &count));
    assert(!count && !m.reads);
    assert(nor_write(&region, region.size, NULL, 0, scratch, &count));
    assert(!nor_write(&region, sector - 512, data, sizeof(data), scratch, &count));
    assert(count == 512 && m.writes == 1 && m.bytes[sector] == 0);
    m.fail_second = 0;
    assert(nor_write(&region, sector - 512, data, sizeof(data), scratch, &count));
    assert(count == sizeof(data) && m.writes == 2);
    for (size_t i = 0; i < region.size; ++i)
        assert(m.bytes[i] == ((i >= sector - 512 && i < sector + 512) ? 0x5a : 0));
}

int main(void)
{
    check(4096);
    check(65536);
    return 0;
}
