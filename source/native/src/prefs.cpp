// SPDX-License-Identifier: GPL-3.0-or-later
#include "prefs.hpp"
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

namespace drive {
namespace {
bool write_all(int fd, const char *data, std::size_t size) noexcept {
    while (size) {
        const auto n = write(fd, data, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

bool flag(const char *value, bool &out) noexcept {
    if (!strcmp(value, "1") || !strcmp(value, "on")) { out = true; return true; }
    if (!strcmp(value, "0") || !strcmp(value, "off")) { out = false; return true; }
    return false;
}

bool small(const char *value, unsigned limit, unsigned &out) noexcept {
    char *end = nullptr;
    const auto n = strtoul(value, &end, 10);
    if (!*value || *end || n >= limit) return false;
    out = static_cast<unsigned>(n);
    return true;
}

pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
char log_path[512];
constexpr off_t log_limit = 256 * 1024;
} // namespace

Settings load_settings(const char *path) noexcept {
    Settings settings{};
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return settings;
    char text[2048]{};
    std::size_t used = 0;
    for (;;) {
        const auto n = read(fd, text + used, sizeof(text) - 1 - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += static_cast<std::size_t>(n);
        if (used == sizeof(text) - 1) break;
    }
    close(fd);
    char *save = nullptr;
    for (char *line = strtok_r(text, "\r\n", &save); line; line = strtok_r(nullptr, "\r\n", &save)) {
        char *equals = strchr(line, '=');
        if (!equals) continue;
        *equals = '\0';
        const char *key = line, *value = equals + 1;
        if (!strcmp(key, "verify")) flag(value, settings.verify);
        else if (!strcmp(key, "reserve")) small(value, 5, settings.reserve_index);
        else if (!strcmp(key, "sort")) small(value, 2, settings.sort_mode);
        else if (!strcmp(key, "grid")) flag(value, settings.grid);
        else if (!strcmp(key, "ftp")) flag(value, settings.ftp);
        else if (!strcmp(key, "web")) flag(value, settings.web);
        else if (!strcmp(key, "logging")) flag(value, settings.logging);
    }
    return settings;
}

bool save_settings(const char *path, const Settings &s) noexcept {
    char text[256];
    const int length = snprintf(text, sizeof(text),
        "# DriveManager settings\nverify=%d\nreserve=%u\nsort=%u\ngrid=%d\nftp=%d\nweb=%d\nlogging=%d\n",
        s.verify, s.reserve_index, s.sort_mode, s.grid, s.ftp, s.web, s.logging);
    char temporary[600];
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    const int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    const bool ok = write_all(fd, text, static_cast<std::size_t>(length)) && fsync(fd) == 0;
    close(fd);
    if (!ok || rename(temporary, path) != 0) { unlink(temporary); return false; }
    return true;
}

void log_open(const char *path) noexcept {
    pthread_mutex_lock(&log_lock);
    snprintf(log_path, sizeof(log_path), "%s", path ? path : "");
    pthread_mutex_unlock(&log_lock);
}

void log_line(const char *format, ...) noexcept {
    char line[640];
    const auto stamp = time(nullptr);
    struct tm parts{};
    std::size_t used = 0;
    if (gmtime_r(&stamp, &parts))
        used = strftime(line, sizeof(line), "%Y-%m-%d %H:%M:%S UTC  ", &parts);
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(line + used, sizeof(line) - used - 1, format, args);
    va_end(args);
    if (n < 0) return;
    used += static_cast<std::size_t>(n) < sizeof(line) - used - 1 ? static_cast<std::size_t>(n) : sizeof(line) - used - 2;
    line[used++] = '\n';
    pthread_mutex_lock(&log_lock);
    if (log_path[0]) {
        struct stat info{};
        if (stat(log_path, &info) == 0 && info.st_size > log_limit) {
            char old[600];
            snprintf(old, sizeof(old), "%s.old", log_path);
            rename(log_path, old);
        }
        const int fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (fd >= 0) { write_all(fd, line, used); close(fd); }
    }
    pthread_mutex_unlock(&log_lock);
}

} // namespace drive
