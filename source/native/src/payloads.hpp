// SPDX-License-Identifier: GPL-3.0-or-later
// Payload manager: a built-in catalogue of payload projects, repos the user adds,
// payload files found on drives, and sending a payload to the console's ELF loader.
#pragma once
#include <cstddef>
#include <cstdint>

namespace drive {
struct CatalogEntry {
    const char *name;        // Shown in the list.
    const char *repo;        // GitHub owner/name. Releases are at github.com/<repo>/releases.
    const char *category;    // Loader, Homebrew enabler, Network, Tools, Catalogue.
    const char *description;
    const char *file;        // Usual release file name, used to match a downloaded copy. May be "".
};
extern const CatalogEntry catalog[];
extern const unsigned catalog_count;

constexpr unsigned repo_size = 96;
// True for "owner/name" with GitHub's allowed characters. A full github.com URL is accepted
// by add_user_repo and shortened to owner/name.
bool valid_repo(const char *repo) noexcept;
// One repo per line. Returns how many were read.
unsigned load_user_repos(const char *path, char (*repos)[repo_size], unsigned capacity) noexcept;
// Each returns 0 or an errno value. EEXIST when the repo is already listed.
int add_user_repo(const char *path, const char *repo) noexcept;
int remove_user_repo(const char *path, const char *repo) noexcept;

struct LocalPayload {
    char path[1024];
    char name[256];
    std::uint64_t size;
};
// True for names ending in .elf, .bin or .self (case does not matter).
bool payload_file(const char *name) noexcept;
// Looks in <root>/payloads and <root> itself for each root. Sorted by name, no duplicates.
unsigned find_payloads(const char *const *roots, unsigned root_count, LocalPayload *out,
                       unsigned capacity) noexcept;
// Index of the catalogue entry whose release file matches this name, or -1.
int catalog_match(const char *file_name) noexcept;

// Sends the file to a loader listening on host:port (127.0.0.1:9021 is elfldr).
// Returns 0 or an errno value. ECONNREFUSED means no loader is listening.
int send_payload(const char *path, unsigned port, const char *host = "127.0.0.1") noexcept;
}
