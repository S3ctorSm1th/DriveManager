// SPDX-License-Identifier: GPL-3.0-or-later
#include "apps.hpp"
#include "package_info.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

namespace drive {
namespace {
constexpr std::size_t path_max = 1024;

bool title_id(const char *name) noexcept {
    if (strlen(name) != 9) return false;
    for (int i = 0; i < 4; ++i) if (name[i] < 'A' || name[i] > 'Z') return false;
    for (int i = 4; i < 9; ++i) if (name[i] < '0' || name[i] > '9') return false;
    return true;
}

bool is_dir(const char *path) noexcept {
    struct stat st{};
    return !lstat(path, &st) && S_ISDIR(st.st_mode);
}

// Reads a small file into a malloc'd buffer. The caller frees it.
unsigned char *slurp(const char *path, std::size_t &size, std::size_t limit) noexcept {
    size = 0;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return nullptr;
    struct stat st{};
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || std::size_t(st.st_size) > limit) {
        close(fd);
        return nullptr;
    }
    auto *data = static_cast<unsigned char *>(malloc(std::size_t(st.st_size) + 1));
    while (data && size < std::size_t(st.st_size)) {
        const auto n = read(fd, data + size, std::size_t(st.st_size) - size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        size += std::size_t(n);
    }
    close(fd);
    if (data) data[size] = 0;
    return data;
}

std::uint64_t tree_bytes(const char *path, int depth) noexcept {
    struct stat st{};
    if (lstat(path, &st)) return 0;
    if (!S_ISDIR(st.st_mode)) return S_ISREG(st.st_mode) ? std::uint64_t(st.st_size) : 0;
    if (depth > 32) return 0;
    DIR *dir = opendir(path);
    if (!dir) return 0;
    std::uint64_t total = 0;
    while (dirent *entry = readdir(dir)) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char child[path_max];
        if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) < int(sizeof(child)))
            total += tree_bytes(child, depth + 1);
    }
    closedir(dir);
    return total;
}

int remove_tree(const char *path, int depth = 0) noexcept {
    struct stat st{};
    if (lstat(path, &st)) return errno == ENOENT ? 0 : errno;
    if (!S_ISDIR(st.st_mode)) return unlink(path) ? errno : 0;
    if (depth > 64) return ELOOP;
    DIR *dir = opendir(path);
    if (!dir) return errno;
    int error = 0;
    while (dirent *entry = readdir(dir)) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char child[path_max];
        if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >= int(sizeof(child))) { error = ENAMETOOLONG; break; }
        if ((error = remove_tree(child, depth + 1))) break;
    }
    closedir(dir);
    return error ? error : (rmdir(path) ? errno : 0);
}

int make_dirs(const char *path) noexcept {
    char partial[path_max];
    if (snprintf(partial, sizeof(partial), "%s", path) >= int(sizeof(partial))) return ENAMETOOLONG;
    for (char *p = partial + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(partial, 0777) && errno != EEXIST) return errno;
        *p = '/';
    }
    return mkdir(partial, 0777) && errno != EEXIST ? errno : 0;
}

int copy_file(const char *from, const char *to, mode_t mode) noexcept {
    const int in = open(from, O_RDONLY | O_CLOEXEC);
    if (in < 0) return errno;
    const int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode & 0777);
    if (out < 0) { const int e = errno; close(in); return e; }
    char *buffer = static_cast<char *>(malloc(65536));
    int error = buffer ? 0 : ENOMEM;
    while (!error) {
        const auto n = read(in, buffer, 65536);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { error = errno; break; }
        if (n == 0) break;
        for (ssize_t done = 0; done < n && !error;) {
            const auto w = write(out, buffer + done, std::size_t(n - done));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) error = errno ? errno : EIO;
            else done += w;
        }
    }
    free(buffer);
    close(in);
    if (close(out) && !error) error = errno;
    return error;
}

// Save folders for one title: every /user/home/<user>/<kind>/<ID> that exists.
// Calls visit(user, folder) for each and returns how many were found.
template <class Visit>
unsigned each_save(const char *root, const char *id, Visit visit) noexcept {
    char home[path_max];
    snprintf(home, sizeof(home), "%s/user/home", root);
    DIR *dir = opendir(home);
    if (!dir) return 0;
    unsigned found = 0;
    while (dirent *entry = readdir(dir)) {
        if (entry->d_name[0] == '.') continue;
        static const char *const kinds[] = {"savedata_prospero", "savedata"};
        for (const char *kind : kinds) {
            char folder[path_max];
            if (snprintf(folder, sizeof(folder), "%s/%s/%s/%s", home, entry->d_name, kind, id) >= int(sizeof(folder)))
                continue;
            if (!is_dir(folder)) continue;
            ++found;
            if (!visit(entry->d_name, kind, folder)) { closedir(dir); return found; }
        }
    }
    closedir(dir);
    return found;
}
} // namespace

int copy_tree(const char *from, const char *to, int depth) noexcept {
    struct stat st{};
    if (lstat(from, &st)) return errno;
    if (S_ISLNK(st.st_mode)) return 0;
    if (!S_ISDIR(st.st_mode)) return S_ISREG(st.st_mode) ? copy_file(from, to, st.st_mode) : 0;
    if (depth > 32) return ELOOP;
    if (mkdir(to, 0777) && errno != EEXIST) return errno;
    DIR *dir = opendir(from);
    if (!dir) return errno;
    int error = 0;
    while (dirent *entry = readdir(dir)) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char a[path_max], b[path_max];
        if (snprintf(a, sizeof(a), "%s/%s", from, entry->d_name) >= int(sizeof(a)) ||
            snprintf(b, sizeof(b), "%s/%s", to, entry->d_name) >= int(sizeof(b))) { error = ENAMETOOLONG; break; }
        if ((error = copy_tree(a, b, depth + 1))) break;
    }
    closedir(dir);
    return error;
}

unsigned list_apps(const char *root, InstalledApp *out, unsigned capacity) noexcept {
    char apps[path_max];
    snprintf(apps, sizeof(apps), "%s/user/app", root);
    DIR *dir = opendir(apps);
    if (!dir) return 0;
    unsigned count = 0;
    while (dirent *entry = readdir(dir)) {
        if (count >= capacity) break;
        if (!title_id(entry->d_name)) continue;
        char folder[path_max];
        if (snprintf(folder, sizeof(folder), "%s/%s", apps, entry->d_name) >= int(sizeof(folder)) || !is_dir(folder))
            continue;
        InstalledApp app{};
        snprintf(app.id, sizeof(app.id), "%.9s", entry->d_name);
        app.ps4 = !strncmp(app.id, "CUSA", 4);
        PackageMeta meta{};
        char path[path_max];
        std::size_t size = 0;
        static const char *const meta_roots[] = {"user/appmeta", "system_data/priv/appmeta"};
        for (const char *meta_root : meta_roots) {
            snprintf(path, sizeof(path), "%s/%s/%s/param.json", root, meta_root, app.id);
            if (auto *text = slurp(path, size, 1 << 20)) {
                parse_param_json(reinterpret_cast<char *>(text), meta);
                free(text);
                break;
            }
            snprintf(path, sizeof(path), "%s/%s/%s/param.sfo", root, meta_root, app.id);
            if (auto *data = slurp(path, size, 1 << 20)) {
                parse_param_sfo(data, std::uint32_t(size), meta);
                free(data);
                app.ps4 = true;
                break;
            }
        }
        snprintf(app.title, sizeof(app.title), "%.127s", meta.title[0] ? meta.title : app.id);
        snprintf(app.version, sizeof(app.version), "%.15s", meta.version);
        app.bytes = tree_bytes(folder, 0);
        app.has_save = each_save(root, app.id, [](const char *, const char *, const char *) { return false; }) > 0;
        out[count++] = app;
    }
    closedir(dir);
    for (unsigned i = 1; i < count; ++i)
        for (unsigned j = i; j > 0 && strcasecmp(out[j - 1].title, out[j].title) > 0; --j) {
            InstalledApp swap = out[j]; out[j] = out[j - 1]; out[j - 1] = swap;
        }
    return count;
}

bool has_backup(const char *id, const char *backup_root) noexcept {
    char path[path_max];
    snprintf(path, sizeof(path), "%s/%s", backup_root, id);
    return is_dir(path);
}

int backup_saves(const char *root, const char *id, const char *backup_root) noexcept {
    if (!title_id(id)) return EINVAL;
    char staging[path_max], final_path[path_max], old_path[path_max];
    snprintf(final_path, sizeof(final_path), "%s/%s", backup_root, id);
    snprintf(staging, sizeof(staging), "%s/.%s.new", backup_root, id);
    snprintf(old_path, sizeof(old_path), "%s/.%s.old", backup_root, id);
    if (int error = make_dirs(backup_root)) return error;
    remove_tree(staging);
    if (mkdir(staging, 0777)) return errno;
    int error = 0;
    const unsigned found = each_save(root, id, [&](const char *user, const char *kind, const char *folder) {
        char target[path_max];
        if (snprintf(target, sizeof(target), "%s/%s", staging, user) >= int(sizeof(target))) { error = ENAMETOOLONG; return false; }
        if (mkdir(target, 0777) && errno != EEXIST) { error = errno; return false; }
        if (snprintf(target, sizeof(target), "%s/%s/%s", staging, user, kind) >= int(sizeof(target))) {
            error = ENAMETOOLONG;
            return false;
        }
        error = copy_tree(folder, target);
        return !error;
    });
    if (!error && !found) error = ENOENT;
    if (error) { remove_tree(staging); return error; }
    remove_tree(old_path);
    if (is_dir(final_path) && rename(final_path, old_path)) { error = errno; remove_tree(staging); return error; }
    if (rename(staging, final_path)) { error = errno; rename(old_path, final_path); return error; }
    remove_tree(old_path);
    return 0;
}

int restore_saves(const char *root, const char *id, const char *backup_root) noexcept {
    if (!title_id(id)) return EINVAL;
    char backup[path_max];
    snprintf(backup, sizeof(backup), "%s/%s", backup_root, id);
    DIR *users = opendir(backup);
    if (!users) return errno;
    int error = 0;
    unsigned restored = 0;
    while (dirent *user = readdir(users)) {
        if (user->d_name[0] == '.') continue;
        static const char *const kinds[] = {"savedata_prospero", "savedata"};
        for (const char *kind : kinds) {
            char from[path_max], to[path_max], parent[path_max];
            if (snprintf(from, sizeof(from), "%s/%s/%s", backup, user->d_name, kind) >= int(sizeof(from)) || !is_dir(from))
                continue;
            snprintf(parent, sizeof(parent), "%s/user/home/%s/%s", root, user->d_name, kind);
            // Only restore for users that exist on this console.
            char home[path_max];
            snprintf(home, sizeof(home), "%s/user/home/%s", root, user->d_name);
            if (!is_dir(home)) continue;
            if ((error = make_dirs(parent))) break;
            if (snprintf(to, sizeof(to), "%s/%s", parent, id) >= int(sizeof(to))) { error = ENAMETOOLONG; break; }
            if ((error = copy_tree(from, to))) break;
            ++restored;
        }
        if (error) break;
    }
    closedir(users);
    return error ? error : restored ? 0 : ENOENT;
}

} // namespace drive
