// SPDX-License-Identifier: GPL-3.0-or-later
#include "fileio.hpp"
#ifdef DM_NATIVE_NTFS
#include "ntfs.h"
#endif
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

namespace drive {

bool ntfs_path(const char *path) noexcept {
#ifdef DM_NATIVE_NTFS
    return usbntfs_path(path);
#else
    (void)path;
    return false;
#endif
}

bool Reader::open(const char *path) noexcept {
    close();
    ntfs = ntfs_path(path);
#ifdef DM_NATIVE_NTFS
    if (ntfs) { fd = usbntfs_open(path, O_RDONLY); return fd >= 0; }
#endif
    fd = ::open(path, O_RDONLY | O_CLOEXEC);
    return fd >= 0;
}

long Reader::read_at(void *buffer, std::size_t size, std::uint64_t offset) noexcept {
    if (fd < 0) return -1;
    for (;;) {
#ifdef DM_NATIVE_NTFS
        const auto count = ntfs ? usbntfs_pread(fd, buffer, size, static_cast<off_t>(offset))
                                : pread(fd, buffer, size, static_cast<off_t>(offset));
#else
        const auto count = pread(fd, buffer, size, static_cast<off_t>(offset));
#endif
        if (count < 0 && errno == EINTR) continue;
        return static_cast<long>(count);
    }
}

bool Reader::stat(struct stat &info) noexcept {
    if (fd < 0) return false;
#ifdef DM_NATIVE_NTFS
    if (ntfs) return usbntfs_fstat(fd, &info) == 0;
#endif
    return fstat(fd, &info) == 0;
}

void Reader::close() noexcept {
    if (fd < 0) return;
#ifdef DM_NATIVE_NTFS
    if (ntfs) usbntfs_close(fd); else ::close(fd);
#else
    ::close(fd);
#endif
    fd = -1;
}

bool DirReader::open(const char *path) noexcept {
    close();
    ntfs = ntfs_path(path);
#ifdef DM_NATIVE_NTFS
    if (ntfs) { handle = usbntfs_opendir(path); return handle != nullptr; }
#endif
    handle = opendir(path);
    return handle != nullptr;
}

const char *DirReader::next() noexcept {
    if (!handle) return nullptr;
    for (;;) {
#ifdef DM_NATIVE_NTFS
        if (ntfs) {
            const char *name = usbntfs_readdir_name(static_cast<usbntfs_dir_t *>(handle));
            if (name && (!strcmp(name, ".") || !strcmp(name, ".."))) continue;
            return name;
        }
#endif
        const dirent *item = readdir(static_cast<DIR *>(handle));
        if (!item) return nullptr;
        if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, "..")) continue;
        return item->d_name;
    }
}

void DirReader::close() noexcept {
    if (!handle) return;
#ifdef DM_NATIVE_NTFS
    if (ntfs) usbntfs_closedir(static_cast<usbntfs_dir_t *>(handle)); else closedir(static_cast<DIR *>(handle));
#else
    closedir(static_cast<DIR *>(handle));
#endif
    handle = nullptr;
}

int path_stat(const char *path, struct stat &info) noexcept {
#ifdef DM_NATIVE_NTFS
    if (usbntfs_path(path)) return usbntfs_stat(path, &info);
#endif
    return ::lstat(path, &info);
}

} // namespace drive
