// SPDX-License-Identifier: GPL-3.0-or-later
#include "payloads.hpp"
#include "fileio.hpp"
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace drive {

// Projects people commonly load on a jailbroken PS5. The app does not download them: get
// the release from the GitHub page on a phone or PC, then put it in a payloads folder on a
// USB drive or upload it over FTP. Firmware support differs per project and per release,
// so the release notes decide what works on a given console.
// The `file` field is a lowercase name prefix used to recognise a downloaded copy.
const CatalogEntry catalog[] = {
    {"elfldr", "ps5-payload-dev/elfldr", "Loader",
     "ELF loader that listens on port 9021. Other payloads are sent to it.", "elfldr"},
    {"etaHEN", "EchoStretch/etaHEN", "Homebrew enabler",
     "All-in-one homebrew enabler with plugins, FTP and a toolbox menu.", "etahen"},
    {"kstuff-lite", "EchoStretch/kstuff-lite", "Homebrew enabler",
     "Kernel patches for fake signed apps and packages on older firmware.", "kstuff-lite"},
    {"kstuff-ng", "EchoStretch/kstuff-ng", "Homebrew enabler",
     "Newer kstuff line for fake packages on later firmware. Check its notes.", "kstuff-ng"},
    {"onionHEN", "aydencharles/onionHEN", "Homebrew enabler",
     "Homebrew enabler bundle. Check its release notes for firmware support.", "onionhen"},
    {"ps5-hen", "cragson/ps5-hen", "Homebrew enabler",
     "Homebrew enabler for firmware 1.00 to 4.51 based on a hypervisor exploit.", "ps5-hen"},
    {"Byepervisor", "PS5Dev/Byepervisor", "Homebrew enabler",
     "Hypervisor exploit for early firmware (1.xx and 2.xx).", "byepervisor"},
    {"ShadowMountPlus", "drakmor/ShadowMountPlus", "Games",
     "Mounts game folders and images so they show up and launch from Home.", "shadowmount"},
    {"ftpsrv", "ps5-payload-dev/ftpsrv", "Network",
     "FTP server on port 2121 for browsing and copying files from a PC.", "ftpsrv"},
    {"websrv", "ps5-payload-dev/websrv", "Network",
     "Web server and homebrew launcher on port 8080.", "websrv"},
    {"zftpd", "seregonwar/zftpd", "Network",
     "Fast FTP server payload.", "zftpd"},
    {"ps5-smbd", "Marice/ps5-smbd", "Network",
     "SMB file sharing, so the console shows up as a network drive on a PC.", "smbd"},
    {"ps5upload", "phantomptr/ps5upload", "Network",
     "Fast upload and package install from a PC app.", "ps5upload"},
    {"PS5 Upload Suite", "manos555555/PS5-Upload-Suite", "Network",
     "Upload server on port 9113 with a desktop client.", "ps5_upload"},
    {"shsrv", "ps5-payload-dev/shsrv", "Developer",
     "Telnet shell on port 2323.", "shsrv"},
    {"klogsrv", "ps5-payload-dev/klogsrv", "Developer",
     "Streams the kernel log on port 3232.", "klogsrv"},
    {"gdbsrv", "ps5-payload-dev/gdbsrv", "Developer",
     "GDB server for debugging payloads and apps.", "gdbsrv"},
    {"Payload SDK", "ps5-payload-dev/sdk", "Developer",
     "Toolchain for building your own payloads. Not a payload itself.", ""},
    {"Payload Manager", "itsPLK/ps5-payload-manager", "Tools",
     "Payload launcher with its own catalogue and autoload.", "pldmgr"},
    {"Payload Loader", "cy33hc/ps5-payload-loader", "Tools",
     "Homebrew app that lists and sends payloads.", "ps5-payload-loader"},
    {"Lua Loader", "vvsx87/ps5_lua_loader", "Tools",
     "Runs Lua scripts and loaders on supported games.", "lua"},
    {"PrefBar", "X1NONs/PrefBar", "Tools",
     "Quick settings bar payload.", "prefbar"},
    {"WelcomeHub Activator", "ghost1372/WelcomeHubActivator", "Tools",
     "Turns on the Welcome Hub home layout.", "welcomehub"},
    {"Payloads Mirror", "itsPLK/ps5-payloads-mirror", "Catalogue",
     "Mirror of many payload releases with one download page.", ""},
    {"Payloads Mirror X", "bsk193/ps5-payloads-mirror-x", "Catalogue",
     "Extended mirror with version history and firmware ranges.", ""},
    {"Payloads Atlas", "zazha093/ps5-payloads-atlas", "Catalogue",
     "Large payload index with descriptions.", ""},
};
const unsigned catalog_count = sizeof(catalog) / sizeof(*catalog);

namespace {
bool repo_char(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == '.';
}

// Accepts owner/name, github.com/owner/name and https://github.com/owner/name[/...].
bool normalize(const char *in, char (&out)[repo_size]) noexcept {
    while (*in == ' ') ++in;
    static const char *const prefixes[] = {"https://", "http://"};
    for (const char *prefix : prefixes)
        if (!strncasecmp(in, prefix, strlen(prefix))) in += strlen(prefix);
    if (!strncasecmp(in, "www.", 4)) in += 4;
    if (!strncasecmp(in, "github.com/", 11)) in += 11;
    unsigned n = 0, slashes = 0;
    for (; *in && *in != ' '; ++in) {
        if (*in == '/') {
            if (++slashes == 2) break; // Drop /releases and the like.
        }
        if (n + 1 >= repo_size) return false;
        out[n++] = *in;
    }
    out[n] = 0;
    if (n > 4 && !strcmp(out + n - 4, ".git")) out[n - 4] = 0;
    return valid_repo(out);
}

bool read_text(const char *path, char *buffer, std::size_t size) noexcept {
    buffer[0] = 0;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT;
    std::size_t used = 0;
    for (;;) {
        const auto n = read(fd, buffer + used, size - used - 1);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += static_cast<std::size_t>(n);
        if (used + 1 >= size) break;
    }
    buffer[used] = 0;
    close(fd);
    return true;
}

int write_lines(const char *path, char (*repos)[repo_size], unsigned count) noexcept {
    char temp[1100];
    if (snprintf(temp, sizeof(temp), "%s.new", path) >= static_cast<int>(sizeof(temp))) return ENAMETOOLONG;
    const int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return errno;
    bool ok = true;
    for (unsigned i = 0; i < count && ok; ++i) {
        char line[repo_size + 1];
        const int n = snprintf(line, sizeof(line), "%s\n", repos[i]);
        ok = write(fd, line, static_cast<std::size_t>(n)) == n;
    }
    int error = ok ? 0 : (errno ? errno : EIO);
    if (fsync(fd) && !error) error = errno;
    close(fd);
    if (!error && rename(temp, path)) error = errno;
    if (error) unlink(temp);
    return error;
}

bool ends_with(const char *name, const char *suffix) noexcept {
    const auto n = strlen(name), s = strlen(suffix);
    return n > s && !strcasecmp(name + n - s, suffix);
}

void lower(const char *in, char *out, std::size_t size) noexcept {
    std::size_t i = 0;
    for (; in[i] && i + 1 < size; ++i) out[i] = (in[i] >= 'A' && in[i] <= 'Z') ? char(in[i] + 32) : in[i];
    out[i] = 0;
}

void scan_folder(const char *folder, LocalPayload *out, unsigned capacity, unsigned &count) noexcept {
    DirReader dir;
    if (!dir.open(folder)) return;
    while (const char *name = dir.next()) {
        if (count >= capacity) break;
        if (name[0] == '.' || !payload_file(name)) continue;
        LocalPayload item{};
        if (snprintf(item.path, sizeof(item.path), "%s/%s", folder, name) >= int(sizeof(item.path))) continue;
        struct stat st{};
        if (path_stat(item.path, st) || !S_ISREG(st.st_mode) || st.st_size <= 0) continue;
        bool duplicate = false;
        for (unsigned i = 0; i < count && !duplicate; ++i) duplicate = !strcmp(out[i].path, item.path);
        if (duplicate) continue;
        snprintf(item.name, sizeof(item.name), "%s", name);
        item.size = static_cast<std::uint64_t>(st.st_size);
        out[count++] = item;
    }
}
} // namespace

bool valid_repo(const char *repo) noexcept {
    if (!repo) return false;
    const char *slash = strchr(repo, '/');
    if (!slash || slash == repo || !slash[1] || strchr(slash + 1, '/')) return false;
    if (strlen(repo) >= repo_size) return false;
    for (const char *p = repo; *p; ++p)
        if (*p != '/' && !repo_char(*p)) return false;
    return strcmp(slash + 1, ".") && strcmp(slash + 1, "..");
}

unsigned load_user_repos(const char *path, char (*repos)[repo_size], unsigned capacity) noexcept {
    char text[8192];
    if (!read_text(path, text, sizeof(text))) return 0;
    unsigned count = 0;
    char *save = nullptr;
    for (char *line = strtok_r(text, "\r\n", &save); line && count < capacity;
         line = strtok_r(nullptr, "\r\n", &save)) {
        if (line[0] == '#') continue;
        char repo[repo_size];
        if (!normalize(line, repo)) continue;
        bool seen = false;
        for (unsigned i = 0; i < count && !seen; ++i) seen = !strcasecmp(repos[i], repo);
        if (!seen) memcpy(repos[count++], repo, repo_size);
    }
    return count;
}

int add_user_repo(const char *path, const char *input) noexcept {
    char repo[repo_size];
    if (!input || !normalize(input, repo)) return EINVAL;
    static char repos[64][repo_size];
    const unsigned count = load_user_repos(path, repos, 64);
    for (unsigned i = 0; i < count; ++i)
        if (!strcasecmp(repos[i], repo)) return EEXIST;
    for (unsigned i = 0; i < catalog_count; ++i)
        if (!strcasecmp(catalog[i].repo, repo)) return EEXIST;
    if (count >= 64) return ENOSPC;
    memcpy(repos[count], repo, repo_size);
    return write_lines(path, repos, count + 1);
}

int remove_user_repo(const char *path, const char *repo) noexcept {
    static char repos[64][repo_size];
    unsigned count = load_user_repos(path, repos, 64), kept = 0;
    bool found = false;
    for (unsigned i = 0; i < count; ++i) {
        if (!strcasecmp(repos[i], repo)) { found = true; continue; }
        if (kept != i) memcpy(repos[kept], repos[i], repo_size);
        ++kept;
    }
    return found ? write_lines(path, repos, kept) : ENOENT;
}

bool payload_file(const char *name) noexcept {
    return name && (ends_with(name, ".elf") || ends_with(name, ".bin") || ends_with(name, ".self"));
}

unsigned find_payloads(const char *const *roots, unsigned root_count, LocalPayload *out,
                       unsigned capacity) noexcept {
    unsigned count = 0;
    for (unsigned i = 0; i < root_count; ++i) {
        char folder[1024];
        if (snprintf(folder, sizeof(folder), "%s/payloads", roots[i]) < int(sizeof(folder)))
            scan_folder(folder, out, capacity, count);
        scan_folder(roots[i], out, capacity, count);
    }
    // Insertion sort keeps this free of library sort helpers on the console runtime.
    for (unsigned i = 1; i < count; ++i)
        for (unsigned j = i; j > 0 && strcasecmp(out[j - 1].name, out[j].name) > 0; --j) {
            static LocalPayload swap;
            swap = out[j]; out[j] = out[j - 1]; out[j - 1] = swap;
        }
    return count;
}

int catalog_match(const char *file_name) noexcept {
    char name[256];
    lower(file_name, name, sizeof(name));
    int best = -1;
    std::size_t best_length = 0;
    for (unsigned i = 0; i < catalog_count; ++i) {
        const auto n = strlen(catalog[i].file);
        if (n && n > best_length && !strncmp(name, catalog[i].file, n)) { best = int(i); best_length = n; }
    }
    return best;
}

namespace {
// Dotted IPv4 address to network order, without inet_pton (not in the console runtime).
bool parse_ipv4(const char *text, std::uint32_t &out) noexcept {
    std::uint32_t value = 0;
    for (int part = 0; part < 4; ++part) {
        if (*text < '0' || *text > '9') return false;
        unsigned octet = 0;
        for (int digits = 0; *text >= '0' && *text <= '9'; ++digits, ++text) {
            if (digits == 3) return false;
            octet = octet * 10 + unsigned(*text - '0');
        }
        if (octet > 255) return false;
        value = value << 8 | octet;
        if (part < 3 && *text++ != '.') return false;
    }
    if (*text) return false;
    out = htonl(value);
    return true;
}
} // namespace

int send_payload(const char *path, unsigned port, const char *host) noexcept {
    if (!port || port > 65535) return EINVAL;
    Reader file;
    if (!file.open(path)) return errno ? errno : ENOENT;
    struct stat st{};
    if (!file.stat(st) || !S_ISREG(st.st_mode)) return EINVAL;
    if (st.st_size <= 0 || st.st_size > 64 * 1024 * 1024) return EFBIG;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
#ifdef __FreeBSD__
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    std::uint32_t address = 0;
    if (!parse_ipv4(host, address)) return EINVAL;
    addr.sin_addr.s_addr = address;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return errno;
    timeval timeout{10, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr))) {
        const int error = errno;
        close(fd);
        return error;
    }
    static char buffer[65536];
    std::uint64_t offset = 0, size = static_cast<std::uint64_t>(st.st_size);
    int error = 0;
    while (offset < size && !error) {
        const auto want = size - offset < sizeof(buffer) ? std::size_t(size - offset) : sizeof(buffer);
        const long got = file.read_at(buffer, want, offset);
        if (got <= 0) { error = got < 0 && errno ? errno : EIO; break; }
        for (long sent = 0; sent < got && !error;) {
            const auto n = send(fd, buffer + sent, static_cast<std::size_t>(got - sent), MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) error = errno ? errno : EPIPE;
            else sent += n;
        }
        offset += static_cast<std::uint64_t>(got);
    }
    shutdown(fd, SHUT_WR);
    close(fd);
    return error;
}

} // namespace drive
