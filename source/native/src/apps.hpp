// SPDX-License-Identifier: GPL-3.0-or-later
// Installed apps and their save data. Paths are relative to a root so host tests can use a
// fixture; on the console the root is "".
#pragma once
#include <cstddef>
#include <cstdint>

namespace drive {
struct InstalledApp {
    char id[16];          // Title ID, for example PPSA01234 or CUSA01234.
    char title[128];
    char version[16];
    std::uint64_t bytes;  // Size of the installed app folder.
    bool ps4;
    bool has_save;        // Save data found for at least one user.
    bool has_backup;      // A backup exists in the backup folder.
};
// Lists /user/app/<ID> folders, with names from /user/appmeta/<ID>/param.json or param.sfo.
// Sorted by title. Returns how many were written.
unsigned list_apps(const char *root, InstalledApp *out, unsigned capacity) noexcept;

// Copies every user's save data for this title (savedata_prospero for PS5 titles, savedata
// for PS4 titles under /user/home/<user>) to <backup_root>/<ID>/<user>/. An older backup of
// the same title is replaced only after the new copy is complete. Returns 0 or an errno value;
// ENOENT when the title has no save data.
int backup_saves(const char *root, const char *id, const char *backup_root) noexcept;
// Copies <backup_root>/<ID>/<user>/ back into each user's save folder, overwriting files
// with the same names. Saves are tied to the console and account they were made on.
int restore_saves(const char *root, const char *id, const char *backup_root) noexcept;
bool has_backup(const char *id, const char *backup_root) noexcept;

// Recursive copy used by the save tools. Does not follow links. Returns 0 or an errno value.
int copy_tree(const char *from, const char *to, int depth = 0) noexcept;
}
