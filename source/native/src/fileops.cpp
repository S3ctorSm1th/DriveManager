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
// Works on paths: the *at() calls live in libkernel_sys, which a homebrew title may not load.
int remove_tree(const char *path, unsigned depth) noexcept {
    struct stat info{};
    if (lstat(path, &info) != 0) return errno;
    if (!S_ISDIR(info.st_mode)) return unlink(path) == 0 ? 0 : errno;
    if (depth > 64) return ELOOP;
    DIR *dir = opendir(path);
    if (!dir) return errno;
    int result = 0;
    while (const dirent *item = readdir(dir)) {
        if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, "..")) continue;
        char child[path_size];
        if (!child_path(path, item->d_name, child)) { result = ENAMETOOLONG; break; }
        result = remove_tree(child, depth + 1);
        if (result) break;
        rewinddir(dir); // The listing changed; start over until the folder is empty.
    }
    closedir(dir);
    if (result) return result;
    return rmdir(path) == 0 ? 0 : errno;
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
    char path[path_size];
    if (!child_path(folder, name, path)) return ENAMETOOLONG;
    return remove_tree(path, 0);
}

int make_folder(const char *folder, const char *name) noexcept {
    if (ntfs_path(folder)) return EROFS;
    if (!valid(name)) return EINVAL;
    char path[path_size];
    if (!child_path(folder, name, path)) return ENAMETOOLONG;
    return mkdir(path, 0777) == 0 ? 0 : errno;
}

} // namespace drive
