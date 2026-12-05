// SPDX-License-Identifier: GPL-3.0-or-later
#include "package_info.hpp"
#include "cJSON.h"
#include "fileio.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace drive {
namespace {
constexpr std::uint32_t max_entries = 512;
constexpr std::uint32_t max_blob = 4 * 1024 * 1024;

std::uint32_t be32(const unsigned char *p) noexcept {
    return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3];
}
std::uint32_t le32(const unsigned char *p) noexcept {
    return std::uint32_t(p[3]) << 24 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[1]) << 8 | p[0];
}
std::uint64_t le64(const unsigned char *p) noexcept {
    return std::uint64_t(le32(p + 4)) << 32 | le32(p);
}

struct Entry { std::uint32_t id, name, offset, size; };

struct Package {
    Reader file;
    std::uint64_t size = 0, base = 0;
    Entry entries[max_entries];
    std::uint32_t count = 0;
    char *names = nullptr;
    std::uint32_t names_size = 0;
    ~Package() { free(names); }

    bool exact(void *buffer, std::uint32_t length, std::uint64_t offset) noexcept {
        if (offset > size || length > size - offset) return false;
        auto *out = static_cast<unsigned char *>(buffer);
        while (length) {
            const auto got = file.read_at(out, length, offset);
            if (got <= 0) return false;
            out += got; offset += static_cast<std::uint64_t>(got); length -= static_cast<std::uint32_t>(got);
        }
        return true;
    }

    // Loads an entry into a fresh buffer with a terminating zero. Caller frees it.
    unsigned char *load(const Entry &entry) noexcept {
        if (!entry.size || entry.size > max_blob) return nullptr;
        auto *data = static_cast<unsigned char *>(malloc(entry.size + 1));
        if (!data) return nullptr;
        if (!exact(data, entry.size, base + entry.offset)) { free(data); return nullptr; }
        data[entry.size] = 0;
        return data;
    }

    const Entry *find(std::uint32_t id, const char *name) const noexcept {
        for (std::uint32_t i = 0; i < count; ++i)
            if (names && name && entries[i].name && entries[i].name < names_size &&
                !strcmp(names + entries[i].name, name)) return &entries[i];
        for (std::uint32_t i = 0; i < count; ++i)
            if (entries[i].id == id) return &entries[i];
        return nullptr;
    }

    bool open(const char *path) noexcept {
        struct stat info{};
        if (!file.open(path) || !file.stat(info) || info.st_size < 0x1000) return false;
        size = static_cast<std::uint64_t>(info.st_size);
        unsigned char head[0x60];
        if (!exact(head, sizeof(head), 0)) return false;
        if (!memcmp(head, "\x7f" "CNT", 4)) base = 0;
        else if (!memcmp(head, "\x7f" "FIH", 4)) {
            base = le64(head + 0x58);
            unsigned char magic[4];
            if (!exact(magic, 4, base) || memcmp(magic, "\x7f" "CNT", 4)) {
                // Older layouts: look for the content header on 64 KiB boundaries.
                base = 0;
                for (std::uint64_t at = 0x10000; at + 4 <= size && at < (1ULL << 30); at += 0x10000)
                    if (exact(magic, 4, at) && !memcmp(magic, "\x7f" "CNT", 4)) { base = at; break; }
                if (!base) return false;
            }
        } else return false;
        unsigned char header[0x20];
        if (!exact(header, sizeof(header), base)) return false;
        count = be32(header + 0x10);
        const auto table = be32(header + 0x18);
        if (count == 0 || count > max_entries) return false;
        unsigned char raw[0x20];
        for (std::uint32_t i = 0; i < count; ++i) {
            if (!exact(raw, sizeof(raw), base + table + i * 0x20ULL)) return false;
            entries[i] = {be32(raw), be32(raw + 4), be32(raw + 0x10), be32(raw + 0x14)};
        }
        if (const auto *table_entry = find(0x200, nullptr)) {
            names = reinterpret_cast<char *>(load(*table_entry));
            names_size = names ? table_entry->size : 0;
        }
        return true;
    }
};

void copy_string(char *out, std::size_t size, const char *value) noexcept {
    snprintf(out, size, "%s", value ? value : "");
}

const char *json_string(const cJSON *object, const char *key) noexcept {
    const auto *item = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsString(item) ? item->valuestring : nullptr;
}

void read_json(const char *text, PackageMeta &meta) noexcept {
    cJSON *root = cJSON_Parse(text);
    if (!root) return;
    copy_string(meta.title_id, sizeof(meta.title_id), json_string(root, "titleId"));
    copy_string(meta.content_id, sizeof(meta.content_id), json_string(root, "contentId"));
    copy_string(meta.version, sizeof(meta.version), json_string(root, "contentVersion"));
    copy_string(meta.required, sizeof(meta.required), json_string(root, "requiredSystemSoftwareVersion"));
    const auto *local = cJSON_GetObjectItemCaseSensitive(root, "localizedParameters");
    const char *language = json_string(local, "defaultLanguage");
    const auto *strings = cJSON_GetObjectItemCaseSensitive(local, language ? language : "en-US");
    copy_string(meta.title, sizeof(meta.title), json_string(strings, "titleName"));
    cJSON_Delete(root);
}

// PS4 param.sfo: a little-endian key/value table.
void read_sfo(const unsigned char *data, std::uint32_t size, PackageMeta &meta) noexcept {
    if (size < 0x14 || memcmp(data, "\0PSF", 4)) return;
    const auto keys = le32(data + 8), values = le32(data + 12), count = le32(data + 16);
    if (keys >= size || values >= size || count > 256 || 0x14 + count * 16ULL > size) return;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto *index = data + 0x14 + i * 16;
        const std::uint32_t key = keys + (index[0] | index[1] << 8);
        const std::uint32_t format = index[2] | index[3] << 8;
        const auto length = le32(index + 4), at = values + le32(index + 12);
        if (key >= size || at >= size || length > size - at) continue;
        const char *name = reinterpret_cast<const char *>(data + key);
        if (strnlen(name, size - key) == size - key) continue;
        char value[name_size]{};
        if (format == 0x0204 || format == 0x0004)
            snprintf(value, sizeof(value), "%.*s", static_cast<int>(length), reinterpret_cast<const char *>(data + at));
        if (!strcmp(name, "TITLE")) copy_string(meta.title, sizeof(meta.title), value);
        else if (!strcmp(name, "TITLE_ID")) copy_string(meta.title_id, sizeof(meta.title_id), value);
        else if (!strcmp(name, "CONTENT_ID")) copy_string(meta.content_id, sizeof(meta.content_id), value);
        else if (!strcmp(name, "APP_VER") || (!strcmp(name, "VERSION") && !meta.version[0]))
            copy_string(meta.version, sizeof(meta.version), value);
        else if (!strcmp(name, "SYSTEM_VER") && format == 0x0404 && length >= 4)
            snprintf(meta.required, sizeof(meta.required), "0x%08X00000000", le32(data + at));
    }
}
} // namespace

bool read_package(const char *path, PackageMeta &meta, Image *icon) noexcept {
    meta = {};
    Package package;
    if (!package.open(path)) return false;
    meta.size = package.size;
    if (const auto *json = package.find(0x2000, "param.json")) {
        if (auto *text = package.load(*json)) { read_json(reinterpret_cast<char *>(text), meta); free(text); }
        meta.platform = "PS5";
    } else if (const auto *sfo = package.find(0x1000, "param.sfo")) {
        if (auto *data = package.load(*sfo)) { read_sfo(data, sfo->size, meta); free(data); }
        meta.platform = "PS4";
    } else meta.platform = package.base ? "PS5" : "PS4";
    if (icon) {
        *icon = {};
        if (const auto *png = package.find(0x1200, "icon0.png"))
            if (auto *data = package.load(*png)) { *icon = load_png_memory(data, png->size); free(data); }
    }
    return true;
}

void parse_param_json(const char *text, PackageMeta &meta) noexcept { read_json(text, meta); }
void parse_param_sfo(const unsigned char *data, std::uint32_t size, PackageMeta &meta) noexcept {
    read_sfo(data, size, meta);
}

} // namespace drive
