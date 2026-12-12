/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Inspect and change a nonvolatile key-value store.
*/

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include "nvs_platform.h"

enum Command { LIST, GET, GETFILE, SET, SETFILE, DELETE };

static const struct
{
    const char *name;
    int arguments;
    int writable;
} commands[] = {
    [LIST] = {"LIST", 1, 0},
    [GET] = {"GET", 2, 0},
    [GETFILE] = {"GETFILE", 3, 0},
    [SET] = {"SET", 3, 1},
    [SETFILE] = {"SETFILE", 3, 1},
    [DELETE] = {"DELETE", 2, 1}
};

static void usage(FILE *output)
{
    fputs("Usage: NVS [--partition NAME] LIST namespace\n"
          "       NVS [--partition NAME] GET namespace key\n"
          "       NVS [--partition NAME] GETFILE namespace key file\n"
          "       NVS [--partition NAME] SET namespace key text\n"
          "       NVS [--partition NAME] SETFILE namespace key file\n"
          "       NVS [--partition NAME] DELETE namespace key\n", output);
}

static const char *error_message(enum NvsResult error)
{
    switch (error)
    {
        case NVS_OK:          return "success";
        case NVS_INVALID:     return "invalid input";
        case NVS_NOT_FOUND:   return "namespace or key not found";
        case NVS_WRONG_TYPE:  return "value type is unsupported for this command";
        case NVS_TOO_SMALL:   return "value buffer is too small";
        case NVS_READ_ONLY:   return "partition is read-only";
        case NVS_NO_SPACE:    return "partition has insufficient space";
        case NVS_NO_MEMORY:   return "out of memory";
        case NVS_IO_ERROR:    return "storage or file I/O failed";
        case NVS_UNSUPPORTED: return "NVS format or partition is unsupported";
    }
    return "unknown error";
}

static void list_key(void *context, const char *key, enum NvsType type)
{
    int *failed = context;
    const char *name = type == AROS_NVS_STRING ? "string" :
                       type == AROS_NVS_BLOB ? "blob" : "other";

    if (printf("%s\t%s\n", key, name) < 0)
        *failed = 1;
}

static FILE *open_output(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    FILE *output;

    if (fd < 0)
        return NULL;
    output = fdopen(fd, "wb");
    if (!output)
    {
        close(fd);
        remove(path);
    }
    return output;
}

static enum NvsResult read_value(struct NvsStore *store, const char *key,
                                 const char *path)
{
    enum NvsType type;
    size_t size = 0;
    enum NvsResult result = aros_nvs_get(store, key, &type, NULL, &size);
    char *data;

    if (result != NVS_OK)
        return result;
    if (type != AROS_NVS_STRING && (type != AROS_NVS_BLOB || !path))
        return NVS_WRONG_TYPE;
    data = malloc(size ? size : 1);
    if (!data)
        return NVS_NO_MEMORY;
    result = aros_nvs_get(store, key, &type, data, &size);
    if (result == NVS_OK && type == AROS_NVS_STRING)
    {
        if (!size || data[size - 1] != '\0')
            result = NVS_INVALID;
        else
            --size;
    }
    if (result == NVS_OK)
    {
        FILE *output = path ? open_output(path) : stdout;

        if (!output)
            result = NVS_IO_ERROR;
        else
        {
            if (fwrite(data, 1, size, output) != size ||
                (!path && fputc('\n', output) == EOF))
                result = NVS_IO_ERROR;
            if ((path ? fclose(output) : fflush(output)) == EOF)
                result = NVS_IO_ERROR;
            if (path && result != NVS_OK)
                remove(path);
        }
    }
    free(data);
    return result;
}

static enum NvsResult write_file(struct NvsStore *store, const char *key,
                                 const char *path, size_t limit)
{
    FILE *input = fopen(path, "rb");
    enum NvsResult result = NVS_IO_ERROR;
    long length;

    if (!input)
        return NVS_IO_ERROR;
    if (fseek(input, 0, SEEK_END) == 0 && (length = ftell(input)) >= 0 &&
        fseek(input, 0, SEEK_SET) == 0)
    {
        if ((unsigned long)length > limit)
            result = NVS_NO_SPACE;
        else
        {
            unsigned char *data = malloc(length ? (size_t)length : 1);

            if (!data)
                result = NVS_NO_MEMORY;
            else
            {
                if (fread(data, 1, (size_t)length, input) == (size_t)length &&
                    fgetc(input) == EOF && !ferror(input))
                    result = aros_nvs_set(store, key, AROS_NVS_BLOB,
                                          data, (size_t)length);
                free(data);
            }
        }
    }
    fclose(input);
    return result;
}

static enum NvsResult run_command(enum Command command, struct NvsStore *store,
                                   char **args, size_t limit)
{
    int failed = 0;
    enum NvsResult result;

    switch (command)
    {
        case LIST:
            result = aros_nvs_list(store, list_key, &failed);
            return result == NVS_OK && (failed || fflush(stdout) == EOF)
                ? NVS_IO_ERROR : result;
        case GET:
            return read_value(store, args[1], NULL);
        case GETFILE:
            return read_value(store, args[1], args[2]);
        case SET:
            return aros_nvs_set(store, args[1], AROS_NVS_STRING,
                                 args[2], strlen(args[2]) + 1);
        case SETFILE:
            return write_file(store, args[1], args[2], limit);
        case DELETE:
            return aros_nvs_delete(store, args[1]);
    }
    return NVS_INVALID;
}

int main(int argc, char **argv)
{
    struct NvsIo io;
    struct NvsStore *store = NULL;
    const char *label = NULL;
    enum NvsResult result;
    size_t command;
    int first = 1;

    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "?")))
    {
        usage(stdout);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--partition"))
    {
        label = argv[2];
        first += 2;
    }
    for (command = 0; first < argc && command < sizeof(commands) / sizeof(*commands);
         ++command)
    {
        if (!strcasecmp(argv[first], commands[command].name))
            break;
    }
    if (first >= argc || command == sizeof(commands) / sizeof(*commands) ||
        argc - first - 1 != commands[command].arguments)
    {
        usage(stderr);
        return 20;
    }

    result = nvs_platform_open(label, commands[command].writable, &io);
    if (result == NVS_OK)
    {
        result = aros_nvs_open(&io, argv[first + 1], &store);
        if (result == NVS_OK)
        {
            result = run_command((enum Command)command, store, argv + first + 1, io.size);
            aros_nvs_close(store);
        }
        nvs_platform_close(&io);
    }
    if (result != NVS_OK)
        fprintf(stderr, "NVS %s: %s\n", commands[command].name, error_message(result));
    return result == NVS_OK ? 0 : result == NVS_NOT_FOUND ? 5 : 20;
}
