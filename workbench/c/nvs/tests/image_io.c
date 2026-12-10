/* Host-only test adapter that models a 4 KiB erase NOR partition. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../nvs_platform.h"

static int image_read(void *context, size_t offset, void *data, size_t size)
{
    FILE *image = context;
    return fseek(image, offset, SEEK_SET) == 0 &&
           fread(data, 1, size, image) == size;
}

static int image_program(void *context, size_t offset, const void *data,
                         size_t size)
{
    FILE *image = context;
    const unsigned char *src = data;
    unsigned char *old = malloc(size ? size : 1);
    int ok;

    if (!old)
        return 0;
    ok = image_read(context, offset, old, size);
    for (size_t i = 0; ok && i < size; ++i)
        if ((old[i] & src[i]) != src[i])
            ok = 0;
    if (ok)
        ok = fseek(image, offset, SEEK_SET) == 0 &&
             fwrite(data, 1, size, image) == size && fflush(image) == 0;
    free(old);
    return ok;
}

static int image_erase(void *context, size_t offset, size_t size)
{
    static unsigned char empty[4096];
    FILE *image = context;

    if ((offset | size) % sizeof(empty) || fseek(image, offset, SEEK_SET) != 0)
        return 0;
    memset(empty, 0xff, sizeof(empty));
    while (size)
    {
        if (fwrite(empty, 1, sizeof(empty), image) != sizeof(empty))
            return 0;
        size -= sizeof(empty);
    }
    return fflush(image) == 0;
}

enum NvsResult nvs_platform_open(const char *label, int writable, struct NvsIo *io)
{
    const char *path = getenv("NVS_TEST_IMAGE");
    FILE *image;
    long size;

    if (label && strcmp(label, "nvs"))
        return NVS_NOT_FOUND;
    if (!path || !(image = fopen(path, writable ? "r+b" : "rb")))
        return NVS_IO_ERROR;
    if (fseek(image, 0, SEEK_END) || (size = ftell(image)) <= 0)
    {
        fclose(image);
        return NVS_IO_ERROR;
    }
    *io = (struct NvsIo){image, (size_t)size, writable,
                        image_read, image_program, image_erase};
    return NVS_OK;
}

void nvs_platform_close(struct NvsIo *io)
{
    fclose(io->context);
}
