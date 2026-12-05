// SPDX-License-Identifier: GPL-3.0-or-later
// Settings that survive restarts, and a plain-text activity log.
#pragma once
#include <cstddef>

namespace drive {
struct Settings {
    bool verify = false;
    unsigned reserve_index = 0;
    unsigned sort_mode = 0;
    bool grid = true;
    bool ftp = false;
    bool web = false;
    bool logging = true;
};
// Reads key=value lines; unknown keys and bad values keep their defaults.
Settings load_settings(const char *path) noexcept;
bool save_settings(const char *path, const Settings &settings) noexcept;

// UTC calendar fields for a Unix time, without the C library (the console runtime has no gmtime_r).
struct UtcTime { int year, month, day, hour, minute, second; };
UtcTime utc_time(long long seconds) noexcept;

// Appends a timestamped line to the log file and trims it once it passes ~256 KB.
void log_open(const char *path) noexcept;
void log_line(const char *format, ...) noexcept __attribute__((format(printf, 1, 2)));
}
