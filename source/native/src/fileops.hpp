// SPDX-License-Identifier: GPL-3.0-or-later
// Rename, delete and new-folder actions for writable, system-mounted volumes.
#pragma once
namespace drive {
// Each returns 0 or an errno value. The NTFS reader is read-only and returns EROFS.
int rename_entry(const char *folder, const char *from, const char *to) noexcept;
int remove_entry(const char *folder, const char *name) noexcept; // Folders are removed with their contents.
int make_folder(const char *folder, const char *name) noexcept;
}
