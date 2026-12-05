// SPDX-License-Identifier: GPL-3.0-or-later
// Walks a whole drive or folder and sums sizes by top-level folder and by file type.
#pragma once
#include "storage.hpp"
#include <cstdint>

namespace drive {
enum Category : unsigned { cat_games, cat_packages, cat_video, cat_images, cat_audio, cat_archives, cat_other, category_count };
const char *category_name(unsigned category) noexcept;

struct Bucket {
    char name[name_size];
    std::uint64_t bytes;
    std::uint32_t files;
    bool folder;
};

constexpr unsigned top_limit = 32, largest_limit = 10;

struct Analysis {
    char root[path_size];
    std::uint64_t total, files, folders;
    std::uint64_t by_category[category_count];
    std::uint32_t count_category[category_count];
    Bucket top[top_limit];       // Direct children, biggest first.
    unsigned top_count;
    Bucket largest[largest_limit]; // Biggest single files; name is the path below root.
    unsigned largest_count;
    unsigned skipped;            // Entries that could not be read.
    bool running, done, canceled, limited;
    int error;
};

// progress is called every few hundred entries; return true to cancel.
using AnalysisProgress = bool (*)(const Analysis &, void *);
void analyze(const char *root, Analysis &out, AnalysisProgress progress = nullptr, void *context = nullptr) noexcept;
unsigned categorize(const char *name) noexcept;
}
