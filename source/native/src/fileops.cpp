// SPDX-License-Identifier: GPL-3.0-or-later
#include "fileops.hpp"
#include "fileio.hpp"
#include "storage.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace drive {
namespace {
bool valid(const char *name) noexcept {
    return name && *name && !strchr(name, '/') && strcmp(name, ".") && strcmp(name, "..") &&
           strlen(name) < name_size;
}

// Removes a tree without following symbolic links. depth guards against runaway nesting.
int remove_tree(int parent, const char *name, unsigned depth) noexcept {
    struct stat info{};
    if (fstatat(parent, name, &info, AT_SYMLINK_NOFOLLOW) != 0) return errno;
    if (!S_ISDIR(info.st_mode)) return unlinkat(parent, name, 0) == 0 ? 0 : errno;
    if (depth > 64) return ELOOP;
    const int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return errno;
    DIR *dir = fdopendir(fd);
    if (!dir) { const int e = errno; close(fd); return e; }
    int result = 0;
    while (const dirent *item = readdir(dir)) {
        if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, "..")) continue;
        result = remove_tree(fd, item->d_name, depth + 1); // fdopendir keeps fd as the listing's descriptor.
        if (result) break;
        rewinddir(dir); // The listing changed; start over until the folder is empty.
    }
    closedir(dir);
    if (result) return result;
    return unlinkat(parent, name, AT_REMOVEDIR) == 0 ? 0 : errno;
}
} // namespace

int rename_entry(const char *folder, const char *from, const char *to) noexcept {
    if (ntfs_path(folder)) return EROFS;
    if (!valid(from) || !valid(to)) return EINVAL;
    char a[path_size], b[path_size];
    if (!child_path(folder, from, a) || !child_path(folder, to, b)) return ENAMETOOLONG;
    struct stat info{};
    if (lstat(b, &info) == 0) return EEXIST;
    return rename(a, b) == 0 ? 0 : errno;
}

int remove_entry(const char *folder, const char *name) noexcept {
    if (ntfs_path(folder)) return EROFS;
    if (!valid(name)) return EINVAL;
    const int fd = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return errno;
    const int result = remove_tree(fd, name, 0);
    close(fd);
    return result;
}

int make_folder(const char *folder, const char *name) noexcept {
    if (ntfs_path(folder)) return EROFS;
    if (!valid(name)) return EINVAL;
    char path[path_size];
    if (!child_path(folder, name, path)) return ENAMETOOLONG;
    return mkdir(path, 0777) == 0 ? 0 : errno;
}

} // namespace drive
