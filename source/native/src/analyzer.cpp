// SPDX-License-Identifier: GPL-3.0-or-later
#include "analyzer.hpp"
#include "fileio.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <sys/stat.h>

namespace drive {
namespace {
constexpr unsigned depth_limit = 48;
constexpr std::uint64_t entry_cap = 4'000'000; // Stops runaway walks on huge or looping trees.

bool ends_with(const char *name, const char *ext) noexcept {
    const auto n = strlen(name), e = strlen(ext);
    return n >= e && !strcasecmp(name + n - e, ext);
}

bool any(const char *name, const char *const *list) noexcept {
    for (; *list; ++list) if (ends_with(name, *list)) return true;
    return false;
}

struct Walker {
    Analysis &out;
    AnalysisProgress progress;
    void *context;
    std::uint64_t seen = 0;
    char path[path_size]{};

    bool tick() noexcept {
        if (++seen % 256) return false;
        if (seen >= entry_cap) { out.limited = true; return true; }
        if (progress && progress(out, context)) { out.canceled = true; return true; }
        return false;
    }

    static bool is_game(const char *folder) noexcept {
        char probe[path_size];
        struct stat info{};
        return snprintf(probe, sizeof(probe), "%s/sce_sys/param.json", folder) < static_cast<int>(sizeof(probe)) &&
               path_stat(probe, info) == 0 && S_ISREG(info.st_mode);
    }

    void add_largest(const char *relative, std::uint64_t bytes) noexcept {
        unsigned at = out.largest_count;
        while (at > 0 && out.largest[at - 1].bytes < bytes) --at;
        if (at >= largest_limit) return;
        const unsigned last = out.largest_count < largest_limit ? out.largest_count : largest_limit - 1;
        for (unsigned i = last; i > at; --i) out.largest[i] = out.largest[i - 1];
        auto &slot = out.largest[at];
        snprintf(slot.name, sizeof(slot.name), "%s", relative);
        slot.bytes = bytes;
        slot.files = 1;
        slot.folder = false;
        if (out.largest_count < largest_limit) ++out.largest_count;
    }

    // Returns true to stop the whole walk. bucket collects totals for the top-level child.
    bool walk(std::size_t length, unsigned depth, bool game, Bucket *bucket) noexcept {
        DirReader dir;
        if (!dir.open(path)) { ++out.skipped; return false; }
        while (const char *name = dir.next()) {
            if (tick()) return true;
            const auto name_length = strlen(name);
            if (length + 1 + name_length >= sizeof(path)) { ++out.skipped; continue; }
            path[length] = '/';
            memcpy(path + length + 1, name, name_length + 1);
            struct stat info{};
            if (path_stat(path, info) != 0) { ++out.skipped; path[length] = 0; continue; }
            Bucket *target = bucket;
            if (depth == 0 && out.top_count < top_limit) {
                target = &out.top[out.top_count++];
                *target = {};
                snprintf(target->name, sizeof(target->name), "%s", name);
                target->folder = S_ISDIR(info.st_mode);
            }
            if (S_ISDIR(info.st_mode)) {
                ++out.folders;
                const bool inside = game || is_game(path);
                if (depth + 1 < depth_limit) {
                    if (walk(length + 1 + name_length, depth + 1, inside, target)) return true;
                } else ++out.skipped;
            } else if (S_ISREG(info.st_mode) && info.st_size > 0) {
                const auto bytes = static_cast<std::uint64_t>(info.st_size);
                const unsigned category = game ? cat_games : categorize(name);
                out.total += bytes;
                ++out.files;
                out.by_category[category] += bytes;
                ++out.count_category[category];
                if (target) { target->bytes += bytes; ++target->files; }
                add_largest(path + strlen(out.root) + (out.root[strlen(out.root) - 1] == '/' ? 0 : 1), bytes);
            }
            path[length] = 0;
        }
        return false;
    }
};

int by_size(const void *a, const void *b) noexcept {
    const auto x = static_cast<const Bucket *>(a)->bytes, y = static_cast<const Bucket *>(b)->bytes;
    return x < y ? 1 : x > y ? -1 : 0;
}
} // namespace

const char *category_name(unsigned category) noexcept {
    static const char *const names[category_count] = {"Games", "Packages", "Video", "Images", "Audio", "Archives", "Other"};
    return category < category_count ? names[category] : "";
}

unsigned categorize(const char *name) noexcept {
    static const char *const packages[] = {".pkg", nullptr};
    static const char *const video[] = {".mp4", ".mkv", ".avi", ".mov", ".webm", ".m4v", ".wmv", ".ts", nullptr};
    static const char *const images[] = {".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp", ".dds", ".tga", nullptr};
    static const char *const audio[] = {".mp3", ".flac", ".wav", ".aac", ".ogg", ".m4a", ".at9", ".opus", nullptr};
    static const char *const archives[] = {".zip", ".rar", ".7z", ".tar", ".gz", ".xz", ".iso", ".img", ".exfat",
                                           ".ffpkg", ".ffpfs", ".ffpfsc", nullptr};
    if (any(name, packages)) return cat_packages;
    if (any(name, video)) return cat_video;
    if (any(name, images)) return cat_images;
    if (any(name, audio)) return cat_audio;
    if (any(name, archives)) return cat_archives;
    return cat_other;
}

void analyze(const char *root, Analysis &out, AnalysisProgress progress, void *context) noexcept {
    out = {};
    out.running = true;
    snprintf(out.root, sizeof(out.root), "%s", root);
    Walker walker{out, progress, context, 0, {}};
    snprintf(walker.path, sizeof(walker.path), "%s", root);
    auto length = strlen(walker.path);
    while (length > 1 && walker.path[length - 1] == '/') walker.path[--length] = 0;
    DirReader probe;
    if (!probe.open(walker.path)) { out.error = 1; out.running = false; out.done = true; return; }
    probe.close();
    walker.walk(length, 0, Walker::is_game(walker.path), nullptr);
    qsort(out.top, out.top_count, sizeof(Bucket), by_size);
    out.running = false;
    out.done = !out.canceled;
}

} // namespace drive
