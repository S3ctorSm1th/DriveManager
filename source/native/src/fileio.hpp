// SPDX-License-Identifier: GPL-3.0-or-later
// One read interface for files on system-mounted volumes and on the app's own NTFS reader.
#pragma once
#include <cstddef>
#include <cstdint>
#include <sys/stat.h>
#include <sys/types.h>

namespace drive {
struct Reader {
    int fd = -1;
    bool ntfs = false;
    bool open(const char *path) noexcept;
    long read_at(void *buffer, std::size_t size, std::uint64_t offset) noexcept;
    bool stat(struct stat &info) noexcept;
    void close() noexcept;
    ~Reader() { close(); }
};
// Directory walk for either kind of volume. next() skips "." and "..".
struct DirReader {
    void *handle = nullptr;
    bool ntfs = false;
    bool open(const char *path) noexcept;
    const char *next() noexcept;
    void close() noexcept;
    ~DirReader() { close(); }
};
// stat() for either kind of path.
int path_stat(const char *path, struct stat &info) noexcept;
// True for paths served by the app's read-only NTFS reader.
bool ntfs_path(const char *path) noexcept;
}
