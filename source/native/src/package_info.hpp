// SPDX-License-Identifier: GPL-3.0-or-later
// Reads title metadata and the icon out of a PS4 or PS5 .pkg without unpacking it.
#pragma once
#include "artwork.hpp"
#include "storage.hpp"
#include <cstdint>

namespace drive {
struct PackageMeta {
    char title[name_size];
    char title_id[24];
    char content_id[48];
    char version[32];
    char required[32]; // Same hex form as param.json, e.g. 0x0750000000000000.
    const char *platform; // "PS5", "PS4" or nullptr when the file is not a package.
    std::uint64_t size;
};
// Fills meta and, when icon is given, decodes icon0.png. Returns false for non-packages.
bool read_package(const char *path, PackageMeta &meta, Image *icon = nullptr) noexcept;
// The same field readers, for param.json text and param.sfo bytes found outside a package.
void parse_param_json(const char *text, PackageMeta &meta) noexcept;
void parse_param_sfo(const unsigned char *data, std::uint32_t size, PackageMeta &meta) noexcept;
}
