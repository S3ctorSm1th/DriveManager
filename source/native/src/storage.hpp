// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace drive {

constexpr std::size_t path_size = 1024;
constexpr std::size_t name_size = 256;
constexpr unsigned entry_limit = 2048;

enum class Kind { folder, game_folder, pkg_candidate, file };
enum class Order { name, largest };
enum class CopyState { waiting, copying, syncing, verifying, complete, committed_warning, canceled, failed };

struct Entry {
    char name[name_size];
    std::uint64_t bytes;
    Kind kind;
};

struct Storage {
    std::uint64_t capacity;
    std::uint64_t available;
    char filesystem[32];
};

struct Listing {
    Entry entries[entry_limit];
    unsigned count;
    unsigned skipped;
    bool limited;
    int error;
};

struct Metadata {
    char title[name_size];
    char title_id[24];
    char version[32];
    char required[32];
};

struct CopyReport {
    CopyState state;
    std::uint64_t processed;
    std::uint64_t total;
    int error;
};

using CopyObserver = bool (*)(const CopyReport &, void *);

bool child_path(const char *parent, const char *name, char (&path)[path_size]) noexcept;
bool volume(const char *path, Storage &result, bool exact_mount = false) noexcept;
void list(const char *path, Order order, Listing &result) noexcept;
bool metadata(const char *folder, Metadata &result) noexcept;
bool artwork(const char *folder, bool background, char (&path)[path_size]) noexcept;
CopyReport copy_file(const char *source, const char *destination_folder,
                     const char *name, CopyObserver observe = nullptr,
                     void *context = nullptr) noexcept;
// Re-reads a finished copy and its source and compares every byte. A difference reports
// failed/EBADMSG; a cancel reports committed_warning/ECANCELED. The copy is never removed.
CopyReport verify_copy(const char *source, const char *copy, CopyObserver observe = nullptr,
                       void *context = nullptr) noexcept;

} // namespace drive
