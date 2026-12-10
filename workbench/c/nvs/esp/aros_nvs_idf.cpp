/*
 * Copyright (c) 2026, The AROS Development Team. All rights reserved.
 *
 * C ABI adapter around the ESP-IDF NVS storage engine. ESP-IDF sources remain
 * under their original Apache-2.0 notices in idf/.
 */
#include "../nvs_backend.h"

#include "esp_rom_crc.h"
#include "nvs_storage.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

#if !defined(__BYTE_ORDER__) || !defined(__ORDER_LITTLE_ENDIAN__) || \
        (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "The ESP-IDF NVS storage engine requires a little-endian target"
#endif

class CallbackPartition;

struct NvsStore {
    NvsIo io;
    char name[NVS_NS_NAME_MAX_SIZE];
    bool writable;
    bool has_namespace;
    uint8_t namespace_index;
    CallbackPartition *partition;
    nvs::Storage *storage;
};

namespace {

static const size_t kPageSize = NVS_CONST_PAGE_SIZE;
static const size_t kEntryTableOffset = NVS_CONST_PAGE_ENTRY_TABLE_OFFSET;
static const size_t kEntryDataOffset = NVS_CONST_PAGE_ENTRY_DATA_OFFSET;

struct OverlayPage {
    size_t offset;
    OverlayPage *next;
    uint8_t bytes[NVS_CONST_PAGE_SIZE];
};

} // namespace

class CallbackPartition final : public nvs::Partition {
public:
    CallbackPartition(NvsStore *owner, bool overlay, bool writable)
        : mOwner(owner), mOverlay(overlay), mWritable(writable),
          mOverlayPages(nullptr), mOverlayWriteCount(0)
    {
    }

    ~CallbackPartition() override
    {
        OverlayPage *page = mOverlayPages;
        while (page != nullptr) {
            OverlayPage *next = page->next;
            std::free(page);
            page = next;
        }
    }

    const char *get_partition_name() override
    {
        return "aros-nvs";
    }

    esp_err_t read_raw(size_t offset, void *destination, size_t size) override
    {
        if (!range_valid(offset, size)) {
            return ESP_ERR_INVALID_ARG;
        }
        if (size == 0) {
            return ESP_OK;
        }
        if (!mOwner->io.read(mOwner->io.context, offset, destination, size)) {
            return ESP_ERR_FLASH_OP_FAIL;
        }
        if (mOverlay) {
            apply_overlay(offset, destination, size);
        }
        return ESP_OK;
    }

    esp_err_t read(size_t offset, void *destination, size_t size) override
    {
        return read_raw(offset, destination, size);
    }

    esp_err_t write_raw(size_t offset, const void *source, size_t size) override
    {
        return write_bytes(offset, source, size);
    }

    esp_err_t write(size_t offset, const void *source, size_t size) override
    {
        return write_bytes(offset, source, size);
    }

    esp_err_t erase_range(size_t offset, size_t size) override
    {
        if (!range_valid(offset, size)) {
            return ESP_ERR_INVALID_ARG;
        }
        if (size == 0) {
            return ESP_OK;
        }
        if (mWritable && !mOverlay) {
            if (mOwner->io.erase == nullptr ||
                    !mOwner->io.erase(mOwner->io.context, offset, size)) {
                return ESP_ERR_FLASH_OP_FAIL;
            }
            return ESP_OK;
        }
        return overlay_bytes(offset, nullptr, size, true);
    }

    uint32_t get_address() override
    {
        return 0;
    }

    uint32_t get_size() override
    {
        return static_cast<uint32_t>(mOwner->io.size);
    }

    bool get_readonly() override
    {
        return !mWritable;
    }

    size_t overlay_write_count() const
    {
        return mOverlayWriteCount;
    }

private:
    bool range_valid(size_t offset, size_t size) const
    {
        return offset <= mOwner->io.size && size <= mOwner->io.size - offset;
    }

    OverlayPage *find_overlay_page(size_t page_offset) const
    {
        for (OverlayPage *page = mOverlayPages; page != nullptr; page = page->next) {
            if (page->offset == page_offset) {
                return page;
            }
        }
        return nullptr;
    }

    OverlayPage *get_overlay_page(size_t page_offset, esp_err_t *error)
    {
        OverlayPage *page = find_overlay_page(page_offset);
        if (page != nullptr) {
            *error = ESP_OK;
            return page;
        }
        page = static_cast<OverlayPage *>(std::malloc(sizeof(OverlayPage)));
        if (page == nullptr) {
            *error = ESP_ERR_NO_MEM;
            return nullptr;
        }
        page->offset = page_offset;
        page->next = mOverlayPages;
        if (!mOwner->io.read(mOwner->io.context, page_offset, page->bytes, kPageSize)) {
            std::free(page);
            *error = ESP_ERR_FLASH_OP_FAIL;
            return nullptr;
        }
        mOverlayPages = page;
        *error = ESP_OK;
        return page;
    }

    void apply_overlay(size_t offset, void *destination, size_t size) const
    {
        uint8_t *output = static_cast<uint8_t *>(destination);
        const size_t end = offset + size;
        for (OverlayPage *page = mOverlayPages; page != nullptr; page = page->next) {
            const size_t page_end = page->offset + kPageSize;
            const size_t begin = std::max(offset, page->offset);
            const size_t overlap_end = std::min(end, page_end);
            if (begin < overlap_end) {
                std::memcpy(output + (begin - offset), page->bytes + (begin - page->offset),
                            overlap_end - begin);
            }
        }
    }

    esp_err_t write_bytes(size_t offset, const void *source, size_t size)
    {
        if (!range_valid(offset, size)) {
            return ESP_ERR_INVALID_ARG;
        }
        if (size == 0) {
            return ESP_OK;
        }
        if (mWritable && !mOverlay) {
            if (mOwner->io.program == nullptr ||
                    !mOwner->io.program(mOwner->io.context, offset, source, size)) {
                return ESP_ERR_FLASH_OP_FAIL;
            }
            return ESP_OK;
        }
        return overlay_bytes(offset, source, size, false);
    }

    esp_err_t overlay_bytes(size_t offset, const void *source, size_t size, bool erase)
    {
        const uint8_t *input = static_cast<const uint8_t *>(source);
        size_t remaining = size;
        ++mOverlayWriteCount;
        while (remaining != 0) {
            const size_t page_offset = offset - (offset % kPageSize);
            const size_t within_page = offset - page_offset;
            const size_t chunk = std::min(remaining, kPageSize - within_page);
            esp_err_t error = ESP_OK;
            OverlayPage *page = get_overlay_page(page_offset, &error);
            if (page == nullptr) {
                return error;
            }
            if (erase) {
                std::memset(page->bytes + within_page, 0xff, chunk);
            } else {
                std::memcpy(page->bytes + within_page, input, chunk);
                input += chunk;
            }
            offset += chunk;
            remaining -= chunk;
        }
        return ESP_OK;
    }

    NvsStore *mOwner;
    bool mOverlay;
    bool mWritable;
    OverlayPage *mOverlayPages;
    size_t mOverlayWriteCount;
};

namespace {

static bool all_bytes(const uint8_t *bytes, size_t size, uint8_t value)
{
    for (size_t i = 0; i < size; ++i) {
        if (bytes[i] != value) {
            return false;
        }
    }
    return true;
}

static uint32_t load_le32(const uint8_t *bytes)
{
    uint32_t value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

static int compare_u32(const void *left, const void *right)
{
    const uint32_t a = *static_cast<const uint32_t *>(left);
    const uint32_t b = *static_cast<const uint32_t *>(right);
    return (a > b) - (a < b);
}

static bool valid_item_key(const nvs::Item &item)
{
    return item.nsIndex != 0xff && item.key[0] != '\0' &&
            std::memchr(item.key, '\0', sizeof(item.key)) != nullptr;
}

static bool validate_item(const uint8_t *page, size_t entry_index, size_t *span,
                          bool validate_data_crc)
{
    const uint8_t *entry = page + kEntryDataOffset + entry_index * NVS_CONST_ENTRY_SIZE;
    nvs::Item item;
    std::memcpy(&item, entry, sizeof(item));
    if (!item.checkHeaderConsistency(static_cast<uint8_t>(entry_index)) ||
            !valid_item_key(item)) {
        return false;
    }

    if (validate_data_crc && nvs::isVariableLengthType(item.datatype)) {
        const uint32_t crc = esp_rom_crc32_le(0xffffffffu, entry + NVS_CONST_ENTRY_SIZE,
                                               item.varLength.dataSize);
        if (crc != item.varLength.dataCrc32) {
            return false;
        }
    }
    *span = item.span;
    return true;
}

/*
 * Reject non-IDF pages, unknown versions, torn entry states and encrypted or
 * damaged variable-length values before a writable engine instance is allowed
 * to reach the backing callbacks. The engine is still the authority for reads
 * and writes; this is a write-admission check, not an alternate parser.
 */
static NvsResult validate_image(const NvsIo *io, bool *all_erased)
{
    if (io->size < 2 * kPageSize || io->size > UINT32_MAX ||
            io->size % kPageSize != 0) {
        return NVS_INVALID;
    }

    const size_t page_count = io->size / kPageSize;
    if (page_count > SIZE_MAX / sizeof(uint32_t)) {
        return NVS_INVALID;
    }
    uint32_t *sequences = static_cast<uint32_t *>(std::malloc(page_count * sizeof(uint32_t)));
    uint8_t *page = static_cast<uint8_t *>(std::malloc(kPageSize));
    if (sequences == nullptr || page == nullptr) {
        std::free(sequences);
        std::free(page);
        return NVS_NO_MEMORY;
    }

    bool blank = true;
    size_t sequence_count = 0;
    size_t active_pages = 0;
    NvsResult result = NVS_OK;

    for (size_t page_index = 0; page_index < page_count; ++page_index) {
        const size_t base = page_index * kPageSize;
        if (!io->read(io->context, base, page, kPageSize)) {
            result = NVS_IO_ERROR;
            break;
        }
        if (all_bytes(page, kPageSize, 0xff)) {
            continue;
        }
        blank = false;

        const uint32_t state = load_le32(page);
        const uint32_t sequence = load_le32(page + 4);
        const uint8_t version = page[8];
        if (state == 0xffffffffu) {
            /* An uninitialized header is only valid when the whole page is erased. */
            result = NVS_INVALID;
            break;
        }
        if (state != 0xfffffffeu && state != 0xfffffffcu && state != 0xfffffff8u) {
            result = NVS_INVALID;
            break;
        }
        if (version != nvs::Page::NVS_VERSION) {
            result = NVS_UNSUPPORTED;
            break;
        }
        if (!all_bytes(page + 9, 19, 0xff) ||
                load_le32(page + 28) != esp_rom_crc32_le(0xffffffffu, page + 4, 24)) {
            result = NVS_INVALID;
            break;
        }
        if (state == 0xfffffffeu && ++active_pages > 1) {
            result = NVS_INVALID;
            break;
        }
        sequences[sequence_count++] = sequence;

        const uint8_t *table = page + kEntryTableOffset;
        const uint32_t last_word = load_le32(table + 7 * sizeof(uint32_t));
        if ((last_word & 0xf0000000u) != 0xf0000000u) {
            result = NVS_INVALID;
            break;
        }

        bool saw_empty = false;
        size_t skip_written = 0;
        size_t skip_erased = 0;
        for (size_t i = 0; i < NVS_CONST_ENTRY_COUNT; ++i) {
            const uint32_t word = load_le32(table + (i / 16) * sizeof(uint32_t));
            const uint8_t entry_state = static_cast<uint8_t>((word >> ((i % 16) * 2)) & 3u);
            const uint8_t *entry = page + kEntryDataOffset + i * NVS_CONST_ENTRY_SIZE;

            if (skip_written != 0) {
                if (entry_state != 2) {
                    result = NVS_INVALID;
                    break;
                }
                --skip_written;
                continue;
            }
            if (skip_erased != 0) {
                if (entry_state != 0) {
                    result = NVS_INVALID;
                    break;
                }
                --skip_erased;
                continue;
            }

            if (entry_state == 3) {
                saw_empty = true;
                if (!all_bytes(entry, NVS_CONST_ENTRY_SIZE, 0xff)) {
                    result = NVS_INVALID;
                    break;
                }
                continue;
            }
            if (entry_state == 1 || saw_empty) {
                result = NVS_INVALID;
                break;
            }

            if (entry_state == 2) {
                size_t span = 1;
                if (!validate_item(page, i, &span, true)) {
                    result = NVS_INVALID;
                    break;
                }
                skip_written = span - 1;
            } else { /* EntryState::ERASED */
                if (all_bytes(entry, NVS_CONST_ENTRY_SIZE, 0xff) ||
                        all_bytes(entry, NVS_CONST_ENTRY_SIZE, 0x00)) {
                    continue;
                }
                size_t span = 1;
                if (!validate_item(page, i, &span, false)) {
                    result = NVS_INVALID;
                    break;
                }
                skip_erased = span - 1;
            }
        }
        if (result != NVS_OK) {
            break;
        }
        if (skip_written != 0 || skip_erased != 0) {
            result = NVS_INVALID;
            break;
        }
    }

    if (result == NVS_OK && sequence_count > 1) {
        std::qsort(sequences, sequence_count, sizeof(uint32_t), compare_u32);
        for (size_t i = 1; i < sequence_count; ++i) {
            if (sequences[i] == sequences[i - 1]) {
                result = NVS_INVALID;
                break;
            }
        }
    }

    std::free(page);
    std::free(sequences);
    if (result == NVS_OK) {
        *all_erased = blank;
    }
    return result;
}

static NvsResult map_error(esp_err_t error)
{
    if (error == ESP_OK) return NVS_OK;
    if (error == ESP_ERR_NVS_NOT_FOUND) return NVS_NOT_FOUND;
    if (error == ESP_ERR_NVS_TYPE_MISMATCH) return NVS_WRONG_TYPE;
    if (error == ESP_ERR_NVS_INVALID_LENGTH) return NVS_TOO_SMALL;
    if (error == ESP_ERR_NVS_READ_ONLY) return NVS_READ_ONLY;
    if (error == ESP_ERR_NVS_NOT_ENOUGH_SPACE || error == ESP_ERR_NVS_PAGE_FULL ||
            error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_VALUE_TOO_LONG) {
        return NVS_NO_SPACE;
    }
    if (error == ESP_ERR_NO_MEM) return NVS_NO_MEMORY;
    if (error == ESP_ERR_NVS_NEW_VERSION_FOUND || error == ESP_ERR_NOT_SUPPORTED ||
            error == ESP_ERR_NVS_ENCR_NOT_SUPPORTED || error == ESP_ERR_NVS_WRONG_ENCRYPTION) {
        return NVS_UNSUPPORTED;
    }
    if (error == ESP_ERR_INVALID_ARG || error == ESP_ERR_NVS_INVALID_NAME ||
            error == ESP_ERR_NVS_KEY_TOO_LONG) {
        return NVS_INVALID;
    }
    if (error == ESP_ERR_FLASH_OP_FAIL || error == ESP_ERR_NVS_REMOVE_FAILED) {
        return NVS_IO_ERROR;
    }
    if (error == ESP_FAIL || error == ESP_ERR_INVALID_STATE ||
            error == ESP_ERR_NVS_INVALID_STATE || error == ESP_ERR_NVS_NOT_INITIALIZED ||
            error == ESP_ERR_NVS_CONTENT_DIFFERS) {
        return NVS_INVALID;
    }
    return NVS_IO_ERROR;
}

static bool valid_name(const char *name)
{
    if (name == nullptr || name[0] == '\0') {
        return false;
    }
    return std::strlen(name) < NVS_NS_NAME_MAX_SIZE;
}

static bool valid_key(const char *key)
{
    if (key == nullptr || key[0] == '\0') {
        return false;
    }
    return std::strlen(key) < NVS_KEY_NAME_MAX_SIZE;
}

static NvsResult init_storage(NvsStore *store, bool overlay, bool writable)
{
    store->partition = new (std::nothrow) CallbackPartition(store, overlay, writable);
    if (store->partition == nullptr) {
        return NVS_NO_MEMORY;
    }
    store->storage = new (std::nothrow) nvs::Storage(store->partition);
    if (store->storage == nullptr) {
        delete store->partition;
        store->partition = nullptr;
        return NVS_NO_MEMORY;
    }
    const uint32_t pages = static_cast<uint32_t>(store->io.size / kPageSize);
    return map_error(store->storage->init(0, pages));
}

static NvsResult cache_namespace(NvsStore *store)
{
    const esp_err_t error = store->storage->createOrOpenNamespace(
            store->name, false, store->namespace_index);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        store->has_namespace = false;
        return NVS_OK;
    }
    if (error != ESP_OK) {
        return map_error(error);
    }
    store->has_namespace = true;
    return NVS_OK;
}

static NvsType public_type(nvs::ItemType type)
{
    if (type == nvs::ItemType::SZ) return AROS_NVS_STRING;
    if (type == nvs::ItemType::BLOB || type == nvs::ItemType::BLOB_IDX ||
            type == nvs::ItemType::BLOB_DATA) return AROS_NVS_BLOB;
    return AROS_NVS_OTHER;
}

static bool primitive_size(nvs::ItemType type, size_t *size)
{
    switch (type) {
    case nvs::ItemType::U8:
    case nvs::ItemType::I8:
        *size = 1;
        return true;
    case nvs::ItemType::U16:
    case nvs::ItemType::I16:
        *size = 2;
        return true;
    case nvs::ItemType::U32:
    case nvs::ItemType::I32:
        *size = 4;
        return true;
    case nvs::ItemType::U64:
    case nvs::ItemType::I64:
        *size = 8;
        return true;
    default:
        return false;
    }
}

} // namespace

extern "C" enum NvsResult aros_nvs_open(const struct NvsIo *io, const char *name,
                                         struct NvsStore **output)
{
    if (output == nullptr) {
        return NVS_INVALID;
    }
    *output = nullptr;
    if (io == nullptr || io->read == nullptr || !valid_name(name) ||
            (io->writable && (io->program == nullptr || io->erase == nullptr))) {
        return NVS_INVALID;
    }

    bool all_erased = false;
    NvsResult result = validate_image(io, &all_erased);
    if (result != NVS_OK) {
        return result;
    }

    NvsStore *store = new (std::nothrow) NvsStore();
    if (store == nullptr) {
        return NVS_NO_MEMORY;
    }
    store->io = *io;
    std::strncpy(store->name, name, sizeof(store->name) - 1);
    store->writable = io->writable != 0;

    /*
     * Run IDF initialization against a sparse RAM overlay first. A mutable
     * instance is admitted only if initialization made no repair writes. The
     * all-erased case is also safe: Storage::init only activates its first
     * page in RAM; the first SET performs the normal on-flash initialization.
     */
    result = init_storage(store, true, store->writable);
    if (result != NVS_OK) {
        aros_nvs_close(store);
        return result;
    }
    if (store->writable) {
        const size_t writes = store->partition->overlay_write_count();
        if (writes != 0) {
            aros_nvs_close(store);
            return NVS_INVALID;
        }
        delete store->storage;
        store->storage = nullptr;
        delete store->partition;
        store->partition = nullptr;

        result = init_storage(store, false, true);
        if (result != NVS_OK) {
            aros_nvs_close(store);
            return result;
        }
    }

    result = cache_namespace(store);
    if (result != NVS_OK) {
        aros_nvs_close(store);
        return result;
    }
    *output = store;
    return NVS_OK;
}

extern "C" void aros_nvs_close(struct NvsStore *store)
{
    if (store == nullptr) {
        return;
    }
    delete store->storage;
    delete store->partition;
    delete store;
}

extern "C" enum NvsResult aros_nvs_list(struct NvsStore *store, NvsVisit visit,
                                         void *context)
{
    if (store == nullptr || visit == nullptr) {
        return NVS_INVALID;
    }
    if (!store->has_namespace) {
        return NVS_OK;
    }

    nvs_opaque_iterator_t iterator = {};
    iterator.type = NVS_TYPE_ANY;
    if (!store->storage->findEntryNs(&iterator, store->namespace_index)) {
        return NVS_OK;
    }
    do {
        const nvs_entry_info_t &entry = iterator.entry_info;
        enum NvsType type = AROS_NVS_OTHER;
        if (entry.type == NVS_TYPE_STR) type = AROS_NVS_STRING;
        else if (entry.type == NVS_TYPE_BLOB) type = AROS_NVS_BLOB;
        visit(context, entry.key, type);
    } while (store->storage->nextEntry(&iterator));
    return NVS_OK;
}

extern "C" enum NvsResult aros_nvs_get(struct NvsStore *store, const char *key,
                                        enum NvsType *type, void *data, size_t *size)
{
    if (store == nullptr || !valid_key(key) || size == nullptr) {
        return NVS_INVALID;
    }
    if (!store->has_namespace) {
        return NVS_NOT_FOUND;
    }

    nvs::ItemType actual_type;
    esp_err_t error = store->storage->findKey(store->namespace_index, key, &actual_type);
    if (error != ESP_OK) {
        return map_error(error);
    }
    if (actual_type == nvs::ItemType::BLOB_IDX || actual_type == nvs::ItemType::BLOB_DATA) {
        actual_type = nvs::ItemType::BLOB;
    }
    if (type != nullptr) {
        *type = public_type(actual_type);
    }

    size_t required = 0;
    if (actual_type == nvs::ItemType::SZ || actual_type == nvs::ItemType::BLOB) {
        error = store->storage->getItemDataSize(store->namespace_index, actual_type, key, required);
        if (error != ESP_OK) {
            return map_error(error);
        }
    } else if (!primitive_size(actual_type, &required)) {
        return NVS_UNSUPPORTED;
    }

    if (data == nullptr) {
        *size = required;
        return NVS_OK;
    }
    if (*size < required) {
        *size = required;
        return NVS_TOO_SMALL;
    }

    error = store->storage->readItem(store->namespace_index, actual_type, key, data, *size);
    if (error != ESP_OK) {
        return map_error(error);
    }
    *size = required;
    return NVS_OK;
}

extern "C" enum NvsResult aros_nvs_set(struct NvsStore *store, const char *key,
                                        enum NvsType type, const void *data, size_t size)
{
    if (store == nullptr || !valid_key(key) ||
            (type != AROS_NVS_STRING && type != AROS_NVS_BLOB) ||
            (data == nullptr && (size != 0 || type == AROS_NVS_STRING))) {
        return NVS_INVALID;
    }
    if (!store->writable) {
        return NVS_READ_ONLY;
    }
    if (type == AROS_NVS_STRING && (size == 0 ||
            static_cast<const char *>(data)[size - 1] != '\0')) {
        return NVS_INVALID;
    }

    if (!store->has_namespace) {
        const esp_err_t error = store->storage->createOrOpenNamespace(
                store->name, true, store->namespace_index);
        if (error != ESP_OK) {
            return map_error(error);
        }
        store->has_namespace = true;
    }
    const nvs::ItemType item_type = type == AROS_NVS_STRING ?
            nvs::ItemType::SZ : nvs::ItemType::BLOB;
    static const uint8_t empty_blob = 0;
    const void *value = data == nullptr ? &empty_blob : data;
    return map_error(store->storage->writeItem(store->namespace_index, item_type, key,
                                                value, size, false));
}

extern "C" enum NvsResult aros_nvs_delete(struct NvsStore *store, const char *key)
{
    if (store == nullptr || !valid_key(key)) {
        return NVS_INVALID;
    }
    if (!store->writable) {
        return NVS_READ_ONLY;
    }
    if (!store->has_namespace) {
        return NVS_NOT_FOUND;
    }
    return map_error(store->storage->eraseItem(store->namespace_index, key, false));
}
