// SPDX-License-Identifier: GPL-3.0-or-later
#include "storage.hpp"
#include "syslib.hpp"
#include "cJSON.h"
#ifdef DM_NATIVE_NTFS
#include "ntfs.h"
#endif

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#if defined(__linux__)
#include <sys/vfs.h>
#else
#include <sys/mount.h>
#endif
#include <unistd.h>

namespace drive {
namespace {

struct Descriptor {
    int value;
    ~Descriptor() { if (value >= 0) close(value); }
};

bool valid_name(const char *name) noexcept {
    return name && *name && !strchr(name, '/') && strcmp(name, ".") != 0 &&
           strcmp(name, "..") != 0 && strlen(name) < name_size;
}

bool regular_file(const char *path) noexcept {
    struct stat info{};
    return lstat(path, &info) == 0 && S_ISREG(info.st_mode);
}

bool directory_child(const char *root, const char *name, char (&path)[path_size]) noexcept {
    struct stat info{};
    return child_path(root, name, path) && lstat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool content_file(const char *root, const char *name, char (&path)[path_size]) noexcept {
    char system[path_size];
    if (directory_child(root, "sce_sys", system) &&
        child_path(system, name, path) && regular_file(path)) return true;
    return child_path(root, name, path) && regular_file(path);
}

bool suffix(const char *name, const char *ext) noexcept {
    const auto length = strlen(name);
    const auto extension = strlen(ext);
    return length >= extension && strcasecmp(name + length - extension, ext) == 0;
}

int compare_name(const void *a, const void *b) noexcept {
    const auto &left = *static_cast<const Entry *>(a);
    const auto &right = *static_cast<const Entry *>(b);
    const bool left_dir = left.kind == Kind::folder || left.kind == Kind::game_folder;
    const bool right_dir = right.kind == Kind::folder || right.kind == Kind::game_folder;
    if (left_dir != right_dir) return left_dir ? -1 : 1;
    const int folded = strcasecmp(left.name, right.name);
    return folded != 0 ? folded : strcmp(left.name, right.name);
}

int compare_size(const void *a, const void *b) noexcept {
    const auto &left = *static_cast<const Entry *>(a);
    const auto &right = *static_cast<const Entry *>(b);
    if (left.bytes != right.bytes) return left.bytes > right.bytes ? -1 : 1;
    return compare_name(a, b);
}

void json_text(const cJSON *object, const char *key, char *out, std::size_t limit) noexcept {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
    if (cJSON_IsString(value) && value->valuestring)
        snprintf(out, limit, "%s", value->valuestring);
}

bool notify(CopyObserver observe, const CopyReport &report, void *context) noexcept {
    return observe && observe(report, context);
}

} // namespace

bool child_path(const char *parent, const char *name, char (&path)[path_size]) noexcept {
    if (!parent || !*parent || !valid_name(name)) return false;
    const bool trailing = parent[strlen(parent) - 1] == '/';
    const int count = snprintf(path, path_size, "%s%s%s", parent, trailing ? "" : "/", name);
    return count >= 0 && static_cast<std::size_t>(count) < path_size;
}

bool volume(const char *path, Storage &result, bool exact_mount) noexcept {
    result = {};
    struct statfs stats{};
#ifdef __PROSPERO__
    // statfs lives in libkernel_sys, which a homebrew title may not be allowed to load, so it
    // is looked up at run time. Without it, drives show no size but the app still starts.
    using StatfsFunction = int (*)(const char *, struct statfs *);
    static const StatfsFunction statfs_function = [] {
        void *found = system_symbol("libkernel.sprx", "statfs");
        if (!found) found = system_symbol("libkernel_sys.sprx", "statfs");
        return reinterpret_cast<StatfsFunction>(found);
    }();
    if (!statfs_function || statfs_function(path, &stats) != 0 || stats.f_bsize == 0 ||
#else
    if (statfs(path, &stats) != 0 || stats.f_bsize == 0 ||
#endif
        stats.f_blocks <= 0)
        return false;
#if defined(__linux__)
    if (exact_mount) return false;
#else
    if (exact_mount && strncmp(path, stats.f_mntonname, sizeof(stats.f_mntonname)) != 0)
        return false;
#endif
    const auto block = static_cast<std::uint64_t>(stats.f_bsize);
    if (static_cast<std::uint64_t>(stats.f_blocks) > UINT64_MAX / block) return false;
    result.capacity = static_cast<std::uint64_t>(stats.f_blocks) * block;
    const auto available = static_cast<std::uint64_t>(stats.f_bavail);
    if (available <= static_cast<std::uint64_t>(stats.f_blocks))
        result.available = available * block;
#if defined(__linux__)
    snprintf(result.filesystem, sizeof(result.filesystem), "0x%lx",
             static_cast<unsigned long>(stats.f_type));
#else
    snprintf(result.filesystem, sizeof(result.filesystem), "%.31s", stats.f_fstypename);
#endif
    return true;
}

void list(const char *path, Order order, Listing &result) noexcept {
    result.count = result.skipped = 0;
    result.error = 0;
    result.limited = false;
#ifdef DM_NATIVE_NTFS
    if (!strcmp(path, "/mnt")) {
        char roots[32][48]{};
        result.count = static_cast<unsigned>(usbntfs_roots(roots, 32));
        for (unsigned i = 0; i < result.count; ++i) {
            auto &entry = result.entries[i];
            snprintf(entry.name, sizeof(entry.name), "%s", strrchr(roots[i], '/') + 1);
            entry.kind = Kind::folder;
            entry.bytes = 0;
        }
        return;
    }
    if (usbntfs_path(path)) {
        auto *dir = usbntfs_opendir(path);
        if (!dir) { result.error = errno; return; }
        while (const char *name = usbntfs_readdir_name(dir)) {
            char child[path_size];
            struct stat info{};
            if (!child_path(path, name, child) || usbntfs_stat(child, &info)) { ++result.skipped; continue; }
            const bool folder = S_ISDIR(info.st_mode);
            if (!folder && (!S_ISREG(info.st_mode) || !suffix(name, ".pkg"))) continue;
            if (result.count == entry_limit) { result.limited = true; break; }
            auto &entry = result.entries[result.count++];
            snprintf(entry.name, sizeof(entry.name), "%s", name);
            entry.kind = folder ? Kind::folder : Kind::pkg_candidate;
            entry.bytes = folder ? 0 : static_cast<std::uint64_t>(info.st_size);
        }
        usbntfs_closedir(dir);
        qsort(result.entries, result.count, sizeof(Entry), order == Order::name ? compare_name : compare_size);
        return;
    }
#endif
    Descriptor fd{open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (fd.value < 0) { result.error = errno; return; }
    DIR *directory = fdopendir(fd.value);
    if (!directory) { result.error = errno; return; }
    fd.value = -1;
    for (;;) {
        errno = 0;
        const dirent *item = readdir(directory);
        if (!item) { result.error = errno; break; }
        if (!valid_name(item->d_name)) continue;
        struct stat info{};
        char item_path[path_size];
        if (!child_path(path, item->d_name, item_path) || lstat(item_path, &info) != 0) {
            ++result.skipped;
            continue;
        }
        if ((!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) || info.st_size < 0) continue;
        if (result.count == entry_limit) { result.limited = true; break; }
        auto &entry = result.entries[result.count++];
        snprintf(entry.name, sizeof(entry.name), "%s", item->d_name);
        entry.bytes = 0;
        if (S_ISDIR(info.st_mode)) {
            char child[path_size], sidecar[path_size];
            entry.kind = child_path(path, entry.name, child) &&
                         content_file(child, "param.json", sidecar) ? Kind::game_folder : Kind::folder;
        } else {
            entry.bytes = static_cast<std::uint64_t>(info.st_size);
            entry.kind = suffix(entry.name, ".pkg") ? Kind::pkg_candidate : Kind::file;
        }
    }
    closedir(directory);
    qsort(result.entries, result.count, sizeof(Entry),
          order == Order::name ? compare_name : compare_size);
}

bool metadata(const char *folder, Metadata &result) noexcept {
    result = {};
    char path[path_size];
    if (!content_file(folder, "param.json", path)) return false;
    Descriptor fd{open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    struct stat info{};
    constexpr std::size_t max_metadata = 128 * 1024;
    if (fd.value < 0 || fstat(fd.value, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size <= 0 || static_cast<std::uint64_t>(info.st_size) > max_metadata)
        return false;
    const auto size = static_cast<std::size_t>(info.st_size);
    auto *text = static_cast<char *>(malloc(size + 1));
    if (!text) return false;
    std::size_t filled = 0;
    while (filled < size) {
        const auto amount = read(fd.value, text + filled, size - filled);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) { free(text); return false; }
        filled += static_cast<std::size_t>(amount);
    }
    text[size] = 0;
    cJSON *root = cJSON_ParseWithLengthOpts(text, size + 1, nullptr, 1);
    free(text);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return false; }
    json_text(root, "titleId", result.title_id, sizeof(result.title_id));
    json_text(root, "contentVersion", result.version, sizeof(result.version));
    json_text(root, "requiredSystemSoftwareVersion", result.required, sizeof(result.required));
    const cJSON *locales = cJSON_GetObjectItemCaseSensitive(root, "localizedParameters");
    char language[48]{};
    json_text(locales, "defaultLanguage", language, sizeof(language));
    const cJSON *locale = cJSON_GetObjectItemCaseSensitive(locales, language);
    json_text(locale, "titleName", result.title, sizeof(result.title));
    if (!result.title[0]) json_text(root, "titleName", result.title, sizeof(result.title));
    cJSON_Delete(root);
    return result.title[0] || result.title_id[0];
}

bool artwork(const char *folder, bool background, char (&path)[path_size]) noexcept {
    if (background &&
        (content_file(folder, "pic0.png", path) || content_file(folder, "pic1.png", path)))
        return true;
    return content_file(folder, "icon0.png", path);
}

CopyReport copy_file(const char *source, const char *destination_folder, const char *name,
                     CopyObserver observe, void *context) noexcept {
    CopyReport report{CopyState::failed, 0, 0, EINVAL};
    if (!source || !destination_folder || !valid_name(name)) return report;

    Descriptor input{open(source, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
    struct stat before{};
    if (input.value < 0 || fstat(input.value, &before) != 0) {
        report.error = errno;
        return report;
    }
    if (!S_ISREG(before.st_mode) || before.st_size < 0) return report;
    report.total = static_cast<std::uint64_t>(before.st_size);
    Descriptor directory{open(destination_folder, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (directory.value < 0) { report.error = errno; return report; }
    // Path-based calls throughout: the *at() calls live in libkernel_sys, which a homebrew
    // title may not be allowed to load.
    char final_path[path_size];
    if (!child_path(destination_folder, name, final_path)) { report.error = ENAMETOOLONG; return report; }
    struct stat existing{};
    if (lstat(final_path, &existing) == 0) {
        report.error = EEXIST;
        return report;
    }
    if (errno != ENOENT) { report.error = errno; return report; }
    Storage space{};
    if (!volume(destination_folder, space)) { report.error = EIO; return report; }
    if (report.total > space.available) { report.error = ENOSPC; return report; }

    char temporary[64], temporary_path[path_size];
    int target = -1;
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        snprintf(temporary, sizeof(temporary), ".drivemanager-%d-%u.part", getpid(), attempt);
        if (!child_path(destination_folder, temporary, temporary_path)) { errno = ENAMETOOLONG; break; }
        target = open(temporary_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (target >= 0 || errno != EEXIST) break;
    }
    if (target < 0) { report.error = errno; return report; }
    Descriptor output{target};
    constexpr std::size_t chunk = 256 * 1024;
    auto *buffer = static_cast<unsigned char *>(malloc(chunk));
    report.state = CopyState::copying;
    report.error = buffer ? 0 : ENOMEM;
    while (!report.error && report.processed < report.total) {
        if (notify(observe, report, context)) { report.error = ECANCELED; break; }
        const auto remaining = report.total - report.processed;
        const auto amount = read(input.value, buffer, remaining < chunk ? remaining : chunk);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) { report.error = amount == 0 ? EIO : errno; break; }
        std::size_t written = 0;
        while (written < static_cast<std::size_t>(amount)) {
            const auto count = write(output.value, buffer + written,
                                     static_cast<std::size_t>(amount) - written);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) { report.error = count == 0 ? EIO : errno; break; }
            written += static_cast<std::size_t>(count);
            report.processed += static_cast<std::uint64_t>(count);
        }
    }
    free(buffer);
    if (!report.error && notify(observe, report, context)) report.error = ECANCELED;
    struct stat after{};
    if (!report.error && fstat(input.value, &after) != 0) report.error = errno;
    if (!report.error &&
        (before.st_size != after.st_size || before.st_mtim.tv_sec != after.st_mtim.tv_sec ||
         before.st_mtim.tv_nsec != after.st_mtim.tv_nsec ||
         before.st_ctim.tv_sec != after.st_ctim.tv_sec || before.st_ctim.tv_nsec != after.st_ctim.tv_nsec))
        report.error = EIO;
    if (!report.error) {
        report.state = CopyState::syncing;
        if (notify(observe, report, context)) report.error = ECANCELED;
        else if (fsync(output.value) != 0) report.error = errno;
    }
    const int close_result = close(output.value);
    output.value = -1;
    if (!report.error && close_result != 0) report.error = errno;
    if (!report.error && notify(observe, report, context)) report.error = ECANCELED;
    bool committed = false;
    if (!report.error) {
        // No link() in libkernel: check again for a clash, then rename into place.
        if (lstat(final_path, &existing) == 0) report.error = EEXIST;
        else if (rename(temporary_path, final_path) == 0) committed = true;
        else report.error = errno;
    }
    if (!committed && unlink(temporary_path) != 0 && !report.error)
        report.error = errno;
    if (!report.error && fsync(directory.value) != 0) report.error = errno;
    report.state = !report.error ? CopyState::complete :
                   committed ? CopyState::committed_warning :
                   report.error == ECANCELED ? CopyState::canceled : CopyState::failed;
    notify(observe, report, context);
    return report;
}

CopyReport verify_copy(const char *source, const char *copy, CopyObserver observe,
                       void *context) noexcept {
    CopyReport report{CopyState::failed, 0, 0, EINVAL};
    if (!source || !copy) return report;
    Descriptor original{open(source, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
    if (original.value < 0) { report.error = errno; return report; }
    Descriptor saved{open(copy, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
    if (saved.value < 0) { report.error = errno; return report; }
    struct stat left{}, right{};
    if (fstat(original.value, &left) != 0 || fstat(saved.value, &right) != 0) {
        report.error = errno;
        return report;
    }
    if (!S_ISREG(left.st_mode) || !S_ISREG(right.st_mode)) return report;
    report.total = static_cast<std::uint64_t>(left.st_size);
    if (left.st_size != right.st_size) { report.error = EBADMSG; return report; }

    constexpr std::size_t chunk = 256 * 1024;
    auto *first = static_cast<unsigned char *>(malloc(chunk));
    auto *second = static_cast<unsigned char *>(malloc(chunk));
    report.state = CopyState::verifying;
    report.error = first && second ? 0 : ENOMEM;
    auto fill = [](int descriptor, unsigned char *buffer, std::size_t amount) noexcept -> int {
        std::size_t done = 0;
        while (done < amount) {
            const auto count = read(descriptor, buffer + done, amount - done);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return count == 0 ? EIO : errno;
            done += static_cast<std::size_t>(count);
        }
        return 0;
    };
    while (!report.error && report.processed < report.total) {
        if (notify(observe, report, context)) { report.error = ECANCELED; break; }
        const auto remaining = report.total - report.processed;
        const auto amount = static_cast<std::size_t>(remaining < chunk ? remaining : chunk);
        report.error = fill(original.value, first, amount);
        if (!report.error) report.error = fill(saved.value, second, amount);
        if (!report.error && memcmp(first, second, amount) != 0) report.error = EBADMSG;
        if (!report.error) report.processed += amount;
    }
    free(first);
    free(second);
    if (!report.error && notify(observe, report, context)) report.error = ECANCELED;
    report.state = !report.error ? CopyState::complete :
                   report.error == ECANCELED ? CopyState::committed_warning : CopyState::failed;
    notify(observe, report, context);
    return report;
}

} // namespace drive
