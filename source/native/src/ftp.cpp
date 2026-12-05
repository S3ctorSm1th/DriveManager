// SPDX-License-Identifier: GPL-3.0-or-later
#include "ftp.hpp"
#include "fileio.hpp"
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace drive {
namespace {
constexpr unsigned max_clients = 4;
constexpr std::size_t path_max = 1024;
constexpr std::size_t buffer_size = 65536;

int listener = -1;
unsigned listen_port = 0;
char served_root[512];
std::atomic<unsigned> clients{0};
std::atomic<bool> stopping{false};

struct Session {
    int control = -1;
    int passive = -1;
    char cwd[path_max] = "/";
    char rename_from[path_max] = "";
    std::uint64_t restart = 0;
    in_addr local{};
};

bool send_all(int socket, const char *data, std::size_t size) noexcept {
    while (size) {
        const auto n = send(socket, data, size, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

void reply(Session &s, const char *format, ...) noexcept __attribute__((format(printf, 2, 3)));
void reply(Session &s, const char *format, ...) noexcept {
    char line[1200];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof(line) - 2, format, args);
    va_end(args);
    if (n < 0) return;
    if (n > int(sizeof(line)) - 3) n = sizeof(line) - 3;
    line[n++] = '\r';
    line[n++] = '\n';
    send_all(s.control, line, static_cast<std::size_t>(n));
}

// Resolves an FTP path against the working directory into a clean absolute FTP path.
// "..", "." and repeated slashes are folded, and nothing can climb above "/".
bool resolve(const Session &s, const char *arg, char (&out)[path_max]) noexcept {
    char joined[path_max * 2];
    if (!arg || !*arg) arg = ".";
    if (arg[0] == '/') snprintf(joined, sizeof(joined), "%s", arg);
    else snprintf(joined, sizeof(joined), "%s/%s", s.cwd, arg);
    std::size_t length = 0;
    out[0] = 0;
    char *save = nullptr;
    for (char *part = strtok_r(joined, "/", &save); part; part = strtok_r(nullptr, "/", &save)) {
        if (!strcmp(part, ".")) continue;
        if (!strcmp(part, "..")) {
            while (length && out[length - 1] != '/') --length;
            if (length) --length;
            out[length] = 0;
            continue;
        }
        const auto n = strlen(part);
        if (length + n + 2 >= path_max) return false;
        out[length++] = '/';
        memcpy(out + length, part, n);
        length += n;
        out[length] = 0;
    }
    if (!length) { out[0] = '/'; out[1] = 0; }
    return true;
}

bool real_path(const char *ftp_path, char (&out)[path_max]) noexcept {
    const int n = snprintf(out, sizeof(out), "%s%s", served_root, ftp_path);
    return n > 0 && n < int(sizeof(out));
}

bool target(Session &s, const char *arg, char (&real)[path_max], char (*virt)[path_max] = nullptr) noexcept {
    char resolved[path_max];
    if (!resolve(s, arg, resolved) || !real_path(resolved, real)) {
        reply(s, "553 Path too long");
        return false;
    }
    if (virt) memcpy(*virt, resolved, path_max);
    return true;
}

void close_passive(Session &s) noexcept {
    if (s.passive >= 0) close(s.passive);
    s.passive = -1;
}

int accept_data(Session &s) noexcept {
    if (s.passive < 0) { reply(s, "425 Use PASV first"); return -1; }
    timeval timeout{15, 0};
    setsockopt(s.passive, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    int fd;
    do fd = accept(s.passive, nullptr, nullptr); while (fd < 0 && errno == EINTR);
    close_passive(s);
    if (fd < 0) { reply(s, "425 No data connection"); return -1; }
    timeval io{30, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &io, sizeof(io));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &io, sizeof(io));
    return fd;
}

void list_line(char *line, std::size_t size, const char *name, const struct stat &st) noexcept {
    char mode[11] = "----------";
    if (S_ISDIR(st.st_mode)) mode[0] = 'd';
    else if (S_ISLNK(st.st_mode)) mode[0] = 'l';
    const char flags[] = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i)
        if (st.st_mode & (0400 >> i)) mode[i + 1] = flags[i];
    char when[16] = "Jan  1  1970";
    const time_t t = st.st_mtim.tv_sec;
    struct tm parts{};
    if (gmtime_r(&t, &parts)) {
        static const char *months[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
        snprintf(when, sizeof(when), "%s %2d %5d", months[parts.tm_mon % 12], parts.tm_mday, parts.tm_year + 1900);
    }
    snprintf(line, size, "%s 1 ps5 ps5 %13llu %s %s\r\n", mode,
             static_cast<unsigned long long>(st.st_size), when, name);
}

void do_list(Session &s, const char *arg, bool names_only) noexcept {
    // Clients often send flags such as "-la"; they are ignored.
    while (arg && *arg == '-') {
        while (*arg && *arg != ' ') ++arg;
        while (*arg == ' ') ++arg;
    }
    char real[path_max];
    if (!target(s, arg, real)) return;
    struct stat st{};
    if (path_stat(real, st)) { reply(s, "550 %s", strerror(errno ? errno : ENOENT)); return; }
    DirReader dir;
    if (S_ISDIR(st.st_mode) && !dir.open(real)) { reply(s, "550 %s", strerror(errno ? errno : EACCES)); return; }
    const int data = accept_data(s);
    if (data < 0) return;
    reply(s, "150 Listing");
    char line[path_max + 128];
    bool ok = true;
    if (!S_ISDIR(st.st_mode)) {
        const char *base = strrchr(real, '/');
        base = base ? base + 1 : real;
        if (names_only) snprintf(line, sizeof(line), "%s\r\n", base);
        else list_line(line, sizeof(line), base, st);
        ok = send_all(data, line, strlen(line));
    } else {
        while (const char *name = dir.next()) {
            if (names_only) snprintf(line, sizeof(line), "%s\r\n", name);
            else {
                char child[path_max];
                struct stat cs{};
                if (snprintf(child, sizeof(child), "%s/%s", real, name) >= int(sizeof(child)) ||
                    path_stat(child, cs)) continue;
                list_line(line, sizeof(line), name, cs);
            }
            if (!(ok = send_all(data, line, strlen(line)))) break;
        }
    }
    close(data);
    reply(s, ok ? "226 Done" : "426 Transfer aborted");
}

void do_retr(Session &s, const char *arg) noexcept {
    char real[path_max];
    if (!target(s, arg, real)) return;
    Reader file;
    struct stat st{};
    if (!file.open(real) || !file.stat(st) || !S_ISREG(st.st_mode)) {
        reply(s, "550 %s", strerror(errno ? errno : ENOENT));
        return;
    }
    std::uint64_t offset = s.restart;
    s.restart = 0;
    const auto size = static_cast<std::uint64_t>(st.st_size);
    if (offset > size) { reply(s, "554 Bad restart point"); return; }
    const int data = accept_data(s);
    if (data < 0) return;
    reply(s, "150 Sending %llu bytes", static_cast<unsigned long long>(size - offset));
    char *buffer = static_cast<char *>(malloc(buffer_size));
    bool ok = buffer != nullptr;
    while (ok && offset < size) {
        const auto want = size - offset < buffer_size ? std::size_t(size - offset) : buffer_size;
        const long got = file.read_at(buffer, want, offset);
        if (got <= 0 || !send_all(data, buffer, static_cast<std::size_t>(got))) { ok = false; break; }
        offset += static_cast<std::uint64_t>(got);
    }
    free(buffer);
    close(data);
    reply(s, ok ? "226 Done" : "426 Transfer aborted");
}

void do_stor(Session &s, const char *arg, bool append) noexcept {
    char real[path_max];
    if (!target(s, arg, real)) return;
    if (ntfs_path(real)) { reply(s, "550 This drive is read-only"); return; }
    int flags = O_WRONLY | O_CREAT | O_CLOEXEC;
    std::uint64_t offset = s.restart;
    s.restart = 0;
    if (append) flags |= O_APPEND;
    else if (!offset) flags |= O_TRUNC;
    const int fd = open(real, flags, 0666);
    if (fd < 0) { reply(s, "550 %s", strerror(errno)); return; }
    if (offset && lseek(fd, static_cast<off_t>(offset), SEEK_SET) < 0) {
        close(fd);
        reply(s, "554 Bad restart point");
        return;
    }
    const int data = accept_data(s);
    if (data < 0) { close(fd); return; }
    reply(s, "150 Ready");
    char *buffer = static_cast<char *>(malloc(buffer_size));
    bool ok = buffer != nullptr;
    while (ok) {
        const auto n = recv(data, buffer, buffer_size, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        for (ssize_t done = 0; done < n;) {
            const auto w = write(fd, buffer + done, static_cast<std::size_t>(n - done));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) { ok = false; break; }
            done += w;
        }
        if (!ok) break;
    }
    free(buffer);
    close(data);
    if (close(fd)) ok = false;
    reply(s, ok ? "226 Saved" : "451 Could not save the whole file");
}

void do_pasv(Session &s) noexcept {
    close_passive(s);
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { reply(s, "425 %s", strerror(errno)); return; }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
#ifdef __FreeBSD__
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_addr = s.local;
    socklen_t length = sizeof(addr);
    if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) || listen(fd, 1) ||
        getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &length)) {
        reply(s, "425 %s", strerror(errno));
        close(fd);
        return;
    }
    s.passive = fd;
    const auto ip = ntohl(s.local.s_addr);
    const auto port = ntohs(addr.sin_port);
    reply(s, "227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)", ip >> 24, (ip >> 16) & 255,
          (ip >> 8) & 255, ip & 255, port >> 8, port & 255);
}

int remove_tree(const char *path, int depth) noexcept {
    struct stat st{};
    if (lstat(path, &st)) return errno;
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

void handle(Session &s, char *line) noexcept {
    char *arg = line;
    while (*arg && *arg != ' ') ++arg;
    if (*arg) *arg++ = 0;
    for (char *p = line; *p; ++p) if (*p >= 'a' && *p <= 'z') *p = char(*p - 32);
    const char *cmd = line;
    char real[path_max], virt[path_max];
    struct stat st{};
    if (!strcmp(cmd, "USER")) reply(s, "331 Any password works");
    else if (!strcmp(cmd, "PASS")) reply(s, "230 Logged in");
    else if (!strcmp(cmd, "SYST")) reply(s, "215 UNIX Type: L8");
    else if (!strcmp(cmd, "FEAT")) reply(s, "211-Features\r\n PASV\r\n SIZE\r\n REST STREAM\r\n UTF8\r\n211 End");
    else if (!strcmp(cmd, "OPTS")) reply(s, "200 OK");
    else if (!strcmp(cmd, "NOOP")) reply(s, "200 OK");
    else if (!strcmp(cmd, "TYPE")) reply(s, "200 Binary is always used");
    else if (!strcmp(cmd, "MODE") || !strcmp(cmd, "STRU")) reply(s, "200 OK");
    else if (!strcmp(cmd, "PWD") || !strcmp(cmd, "XPWD")) reply(s, "257 \"%s\"", s.cwd);
    else if (!strcmp(cmd, "CWD") || !strcmp(cmd, "XCWD") || !strcmp(cmd, "CDUP")) {
        if (!target(s, cmd[0] == 'C' && cmd[1] == 'D' ? ".." : arg, real, &virt)) return;
        if (path_stat(real, st) || !S_ISDIR(st.st_mode)) reply(s, "550 Not a folder");
        else { memcpy(s.cwd, virt, path_max); reply(s, "250 OK"); }
    } else if (!strcmp(cmd, "PASV")) do_pasv(s);
    else if (!strcmp(cmd, "EPSV")) reply(s, "500 Use PASV");
    else if (!strcmp(cmd, "PORT") || !strcmp(cmd, "EPRT")) reply(s, "500 Use passive mode");
    else if (!strcmp(cmd, "LIST")) do_list(s, arg, false);
    else if (!strcmp(cmd, "NLST")) do_list(s, arg, true);
    else if (!strcmp(cmd, "RETR")) do_retr(s, arg);
    else if (!strcmp(cmd, "STOR")) do_stor(s, arg, false);
    else if (!strcmp(cmd, "APPE")) do_stor(s, arg, true);
    else if (!strcmp(cmd, "REST")) {
        char *end = nullptr;
        const auto value = strtoull(arg, &end, 10);
        if (!*arg || (end && *end)) reply(s, "501 Bad number");
        else { s.restart = value; reply(s, "350 Restarting at %llu", value); }
    } else if (!strcmp(cmd, "SIZE")) {
        if (!target(s, arg, real)) return;
        if (path_stat(real, st) || !S_ISREG(st.st_mode)) reply(s, "550 Not a file");
        else reply(s, "213 %llu", static_cast<unsigned long long>(st.st_size));
    } else if (!strcmp(cmd, "MDTM")) {
        if (!target(s, arg, real)) return;
        struct tm parts{};
        if (path_stat(real, st)) reply(s, "550 Not found");
        else {
            const time_t when = st.st_mtim.tv_sec;
            gmtime_r(&when, &parts);
            reply(s, "213 %04d%02d%02d%02d%02d%02d", parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday,
                  parts.tm_hour, parts.tm_min, parts.tm_sec);
        }
    } else if (!strcmp(cmd, "MKD") || !strcmp(cmd, "XMKD")) {
        if (!target(s, arg, real, &virt)) return;
        if (ntfs_path(real)) reply(s, "550 This drive is read-only");
        else if (mkdir(real, 0777)) reply(s, "550 %s", strerror(errno));
        else reply(s, "257 \"%s\" created", virt);
    } else if (!strcmp(cmd, "RMD") || !strcmp(cmd, "XRMD") || !strcmp(cmd, "DELE")) {
        if (!target(s, arg, real, &virt)) return;
        if (!strcmp(virt, "/")) { reply(s, "550 Not allowed"); return; }
        if (ntfs_path(real)) { reply(s, "550 This drive is read-only"); return; }
        const int error = cmd[0] == 'D' ? (unlink(real) ? errno : 0) : remove_tree(real, 0);
        if (error) reply(s, "550 %s", strerror(error));
        else reply(s, "250 Deleted");
    } else if (!strcmp(cmd, "RNFR")) {
        if (!target(s, arg, real)) return;
        if (path_stat(real, st)) reply(s, "550 Not found");
        else { memcpy(s.rename_from, real, path_max); reply(s, "350 Send RNTO"); }
    } else if (!strcmp(cmd, "RNTO")) {
        if (!s.rename_from[0]) { reply(s, "503 Send RNFR first"); return; }
        if (!target(s, arg, real)) return;
        if (ntfs_path(real) || ntfs_path(s.rename_from)) reply(s, "550 This drive is read-only");
        else if (rename(s.rename_from, real)) reply(s, "550 %s", strerror(errno));
        else reply(s, "250 Renamed");
        s.rename_from[0] = 0;
    } else if (!strcmp(cmd, "QUIT")) reply(s, "221 Bye");
    else reply(s, "502 Not supported");
}

void *serve(void *raw) {
    Session s{};
    s.control = static_cast<int>(reinterpret_cast<std::intptr_t>(raw));
    sockaddr_in local{};
    socklen_t length = sizeof(local);
    getsockname(s.control, reinterpret_cast<sockaddr *>(&local), &length);
    s.local = local.sin_addr;
    timeval timeout{300, 0};
    setsockopt(s.control, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    reply(s, "220 DriveManager FTP ready");
    char buffer[2048];
    std::size_t used = 0;
    bool quit = false;
    while (!quit && !stopping) {
        const auto n = recv(s.control, buffer + used, sizeof(buffer) - used - 1, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += static_cast<std::size_t>(n);
        buffer[used] = 0;
        char *start = buffer;
        while (char *end = strstr(start, "\r\n") ? strstr(start, "\r\n") : strchr(start, '\n')) {
            *end = 0;
            if (end > start && end[-1] == '\r') end[-1] = 0;
            char *next = end + 1;
            if (*next == '\n') ++next;
            quit = !strncasecmp(start, "QUIT", 4);
            if (*start) handle(s, start);
            start = next;
            if (quit) break;
        }
        used = strlen(start);
        memmove(buffer, start, used + 1);
        if (used >= sizeof(buffer) - 1) { reply(s, "500 Line too long"); used = 0; }
    }
    close_passive(s);
    close(s.control);
    --clients;
    return nullptr;
}

void *accept_loop(void *) {
    while (!stopping) {
        int fd = accept(listener, nullptr, nullptr);
        if (fd < 0) {
            if (errno == EINTR) continue;
            if (stopping) break;
            usleep(100000);
            continue;
        }
        if (clients >= max_clients) {
            send_all(fd, "421 Too many connections\r\n", 26);
            close(fd);
            continue;
        }
        ++clients;
        pthread_t thread;
        if (pthread_create(&thread, nullptr, serve, reinterpret_cast<void *>(static_cast<std::intptr_t>(fd)))) {
            --clients;
            close(fd);
            continue;
        }
        pthread_detach(thread);
    }
    return nullptr;
}
} // namespace

int ftp_start(unsigned port, const char *root) noexcept {
    if (listener >= 0) return 0;
    if (!port || port > 65535) return EINVAL;
    snprintf(served_root, sizeof(served_root), "%s", root ? root : "");
    const auto n = strlen(served_root);
    if (n && served_root[n - 1] == '/') served_root[n - 1] = 0;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return errno;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
#ifdef __FreeBSD__
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) || listen(fd, 8)) {
        const int error = errno;
        close(fd);
        return error;
    }
    stopping = false;
    listener = fd;
    listen_port = port;
    pthread_t thread;
    if (const int error = pthread_create(&thread, nullptr, accept_loop, nullptr)) {
        close(fd);
        listener = -1;
        return error;
    }
    pthread_detach(thread);
    return 0;
}

void ftp_stop() noexcept {
    if (listener < 0) return;
    stopping = true;
    shutdown(listener, SHUT_RDWR);
    close(listener);
    listener = -1;
}

bool ftp_running() noexcept { return listener >= 0; }
unsigned ftp_port() noexcept { return listen_port; }
unsigned ftp_clients() noexcept { return clients; }

bool local_address(char *out, std::size_t size) noexcept {
    // Connecting a UDP socket sends nothing; it only asks the kernel which address it would use.
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
#ifdef __FreeBSD__
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_port = htons(53);
    inet_pton(AF_INET, "192.168.1.1", &addr.sin_addr);
    socklen_t length = sizeof(addr);
    bool ok = !connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) &&
              !getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &length) &&
              addr.sin_addr.s_addr != htonl(INADDR_ANY);
    close(fd);
    if (ok) ok = inet_ntop(AF_INET, &addr.sin_addr, out, static_cast<socklen_t>(size)) != nullptr;
    return ok;
}

} // namespace drive
