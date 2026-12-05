// SPDX-License-Identifier: GPL-3.0-or-later
#include "webupload.hpp"
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

int listener = -1;
unsigned listen_port = 0;
char folders[2][512];  // 0 payloads, 1 packages.
std::atomic<unsigned> clients{0}, received{0};
std::atomic<bool> stopping{false};

const char page[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>DriveManager upload</title>
<style>
body{margin:0;font:16px/1.5 system-ui,sans-serif;background:#080e19;color:#f0f5ff}
main{max-width:640px;margin:0 auto;padding:24px}
h1{font-size:28px;margin:0 0 4px}p{color:#a3b2cb;margin:0 0 20px}
section{background:#101b2b;border:2px solid #26354c;border-radius:18px;padding:20px;margin:0 0 18px}
h2{font-size:20px;margin:0 0 6px}
label{display:block;margin:12px 0;padding:18px;border:2px dashed #4287ff;border-radius:14px;text-align:center;cursor:pointer;color:#9fcbff}
input{display:none}
.bar{height:10px;background:#1a2638;border-radius:5px;overflow:hidden;margin:8px 0}
.bar div{height:100%;width:0;background:#73ddbd}
ul{list-style:none;padding:0;margin:8px 0 0}li{display:flex;justify-content:space-between;padding:4px 0;border-top:1px solid #26354c;color:#c9d4e6}
.status{min-height:24px;color:#c9d4e6}
</style></head><body><main>
<h1>DriveManager</h1>
<p>Send files to your PS5. Keep DriveManager open until the upload finishes.</p>
<section><h2>Payloads</h2><p>.elf, .bin and .self files. They show up on the Payloads tab, ready to send.</p>
<label>Choose payload files<input type="file" multiple data-kind="payloads"></label>
<div class="bar"><div id="bar-payloads"></div></div><div class="status" id="status-payloads"></div><ul id="list-payloads"></ul></section>
<section><h2>Packages</h2><p>.pkg files. Find them in Files on Console storage, under download0/DriveManager/packages, and install from there.</p>
<label>Choose packages<input type="file" multiple data-kind="packages"></label>
<div class="bar"><div id="bar-packages"></div></div><div class="status" id="status-packages"></div><ul id="list-packages"></ul></section>
</main><script>
function size(n){const u=["B","KB","MB","GB"];let i=0;while(n>=1000&&i<3){n/=1000;i++}return n.toFixed(i?1:0)+" "+u[i]}
async function refresh(){try{const r=await fetch("/list");const d=await r.json();
for(const k of ["payloads","packages"]){const ul=document.getElementById("list-"+k);ul.innerHTML="";
for(const f of d[k]){const li=document.createElement("li");const a=document.createElement("span");a.textContent=f.name;
const b=document.createElement("span");b.textContent=size(f.size);li.append(a,b);ul.append(li)}}}catch(e){}}
function send(kind,file){return new Promise((ok,bad)=>{const x=new XMLHttpRequest();
x.open("PUT","/upload/"+kind+"/"+encodeURIComponent(file.name));
x.upload.onprogress=e=>{document.getElementById("bar-"+kind).style.width=(e.loaded/e.total*100)+"%"};
x.onload=()=>x.status==201?ok():bad(x.responseText||x.status);x.onerror=()=>bad("connection lost");x.send(file)})}
for(const input of document.querySelectorAll("input")){input.onchange=async()=>{const kind=input.dataset.kind;
const status=document.getElementById("status-"+kind);for(const f of input.files){status.textContent="Sending "+f.name+"...";
try{await send(kind,f);status.textContent="Sent "+f.name}catch(e){status.textContent="Could not send "+f.name+": "+e;break}}
input.value="";refresh()}}
refresh();
</script></body></html>
)HTML";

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

void respond(int client, const char *status, const char *type, const char *body, std::size_t length) noexcept {
    char header[320];
    const int n = snprintf(header, sizeof(header),
                           "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                           "Connection: close\r\n\r\n", status, type, length);
    if (send_all(client, header, std::size_t(n))) send_all(client, body, length);
}

void respond_text(int client, const char *status, const char *text) noexcept {
    respond(client, status, "text/plain; charset=utf-8", text, strlen(text));
}

int hex(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Percent-decodes a file name and rejects anything that is not a plain name.
bool file_name(const char *in, char *out, std::size_t size) noexcept {
    std::size_t n = 0;
    for (; *in; ++in) {
        char c = *in;
        if (c == '%') {
            const int a = hex(in[1]), b = a < 0 ? -1 : hex(in[2]);
            if (b < 0) return false;
            c = char(a * 16 + b);
            in += 2;
        }
        if (n + 1 >= size) return false;
        if (static_cast<unsigned char>(c) < 0x20 || c == '/' || c == '\\' || c == 0x7f) return false;
        out[n++] = c;
    }
    out[n] = 0;
    return n && out[0] != '.' && n < 200;
}

void append_json_name(char *out, std::size_t size, std::size_t &used, const char *name) noexcept {
    for (const char *p = name; *p && used + 8 < size; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c == '"' || c == '\\') { out[used++] = '\\'; out[used++] = char(c); }
        else if (c < 0x20) used += std::size_t(snprintf(out + used, size - used, "\\u%04x", c));
        else out[used++] = char(c);
    }
}

void do_list(int client) noexcept {
    static const char *const names[] = {"payloads", "packages"};
    const std::size_t size = 65536;
    char *json = static_cast<char *>(malloc(size));
    if (!json) { respond_text(client, "500 Internal Server Error", "out of memory"); return; }
    std::size_t used = 0;
    json[used++] = '{';
    for (int k = 0; k < 2; ++k) {
        used += std::size_t(snprintf(json + used, size - used, "%s\"%s\":[", k ? "," : "", names[k]));
        bool first = true;
        if (DIR *dir = opendir(folders[k])) {
            while (dirent *entry = readdir(dir)) {
                if (entry->d_name[0] == '.' || used + 600 > size) continue;
                char path[path_max];
                struct stat st{};
                if (snprintf(path, sizeof(path), "%s/%s", folders[k], entry->d_name) >= int(sizeof(path)) ||
                    stat(path, &st) || !S_ISREG(st.st_mode)) continue;
                used += std::size_t(snprintf(json + used, size - used, "%s{\"name\":\"", first ? "" : ","));
                append_json_name(json, size, used, entry->d_name);
                used += std::size_t(snprintf(json + used, size - used, "\",\"size\":%llu}",
                                             static_cast<unsigned long long>(st.st_size)));
                first = false;
            }
            closedir(dir);
        }
        json[used++] = ']';
    }
    json[used++] = '}';
    respond(client, "200 OK", "application/json", json, used);
    free(json);
}

void do_upload(int client, const char *target, const char *header, const char *body, std::size_t body_used) noexcept {
    int kind = -1;
    if (!strncmp(target, "/upload/payloads/", 17)) { kind = 0; target += 17; }
    else if (!strncmp(target, "/upload/packages/", 17)) { kind = 1; target += 17; }
    char name[256];
    if (kind < 0 || !file_name(target, name, sizeof(name))) {
        respond_text(client, "400 Bad Request", "Bad file name");
        return;
    }
    const char *length_header = strcasestr(header, "\r\nContent-Length:");
    if (!length_header) { respond_text(client, "411 Length Required", "Content-Length is required"); return; }
    char *end = nullptr;
    const unsigned long long length = strtoull(length_header + 17, &end, 10);
    if (end == length_header + 17) { respond_text(client, "400 Bad Request", "Bad Content-Length"); return; }
    if (mkdir(folders[kind], 0777) && errno != EEXIST) { respond_text(client, "500 Internal Server Error", strerror(errno)); return; }
    char final_path[path_max], part[path_max];
    if (snprintf(final_path, sizeof(final_path), "%s/%s", folders[kind], name) >= int(sizeof(final_path)) ||
        snprintf(part, sizeof(part), "%s/.%s.part", folders[kind], name) >= int(sizeof(part))) {
        respond_text(client, "400 Bad Request", "Name too long");
        return;
    }
    const int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (fd < 0) { respond_text(client, "500 Internal Server Error", strerror(errno)); return; }
    unsigned long long done = 0;
    bool ok = true;
    auto put = [&](const char *data, std::size_t n) {
        while (n && ok) {
            const auto w = write(fd, data, n);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) { ok = false; break; }
            data += w;
            n -= std::size_t(w);
            done += std::uint64_t(w);
        }
    };
    if (body_used > length) body_used = std::size_t(length);
    put(body, body_used);
    char *buffer = static_cast<char *>(malloc(65536));
    if (!buffer) ok = false;
    while (ok && done < length) {
        const auto want = length - done < 65536 ? std::size_t(length - done) : std::size_t(65536);
        const auto n = recv(client, buffer, want, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = false; break; }
        put(buffer, std::size_t(n));
    }
    free(buffer);
    if (close(fd)) ok = false;
    if (!ok || done != length || rename(part, final_path)) {
        unlink(part);
        respond_text(client, "500 Internal Server Error", "The upload did not finish. Check free space and try again.");
        return;
    }
    ++received;
    respond_text(client, "201 Created", "Saved");
}

void *serve(void *raw) {
    const int client = static_cast<int>(reinterpret_cast<std::intptr_t>(raw));
    timeval timeout{30, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    char header[8193];
    std::size_t used = 0;
    char *end = nullptr;
    while (!end) {
        const auto n = recv(client, header + used, sizeof(header) - 1 - used, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += std::size_t(n);
        header[used] = 0;
        end = strstr(header, "\r\n\r\n");
        if (!end && used == sizeof(header) - 1) break;
    }
    if (end) {
        *end = 0;
        const char *body = end + 4;
        const std::size_t body_used = used - std::size_t(body - header);
        char method[8], target[700];
        if (sscanf(header, "%7s %699s", method, target) != 2) respond_text(client, "400 Bad Request", "Bad request");
        else if (!strcmp(method, "GET") && (!strcmp(target, "/") || !strcmp(target, "/index.html")))
            respond(client, "200 OK", "text/html; charset=utf-8", page, sizeof(page) - 1);
        else if (!strcmp(method, "GET") && !strcmp(target, "/list")) do_list(client);
        else if (!strcmp(method, "PUT")) {
            // Keep a copy of the header line block so Content-Length can be found after "\r\n".
            char headers[8200];
            snprintf(headers, sizeof(headers), "\r\n%s", strstr(header, "\r\n") ? strstr(header, "\r\n") + 2 : "");
            do_upload(client, target, headers, body, body_used);
        } else respond_text(client, "404 Not Found", "Not found");
    }
    close(client);
    --clients;
    return nullptr;
}

void *accept_loop(void *) {
    while (!stopping) {
        const int fd = accept(listener, nullptr, nullptr);
        if (fd < 0) {
            if (errno == EINTR) continue;
            if (stopping) break;
            usleep(100000);
            continue;
        }
        if (clients >= max_clients) {
            respond_text(fd, "503 Service Unavailable", "Busy. Try again in a moment.");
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

int web_start(unsigned port, const char *payload_folder, const char *package_folder) noexcept {
    if (listener >= 0) return 0;
    if (!port || port > 65535) return EINVAL;
    snprintf(folders[0], sizeof(folders[0]), "%s", payload_folder);
    snprintf(folders[1], sizeof(folders[1]), "%s", package_folder);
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
    received = 0;
    pthread_t thread;
    if (const int error = pthread_create(&thread, nullptr, accept_loop, nullptr)) {
        close(fd);
        listener = -1;
        return error;
    }
    pthread_detach(thread);
    return 0;
}

void web_stop() noexcept {
    if (listener < 0) return;
    stopping = true;
    shutdown(listener, SHUT_RDWR);
    close(listener);
    listener = -1;
}

bool web_running() noexcept { return listener >= 0; }
unsigned web_port() noexcept { return listen_port; }
unsigned web_received() noexcept { return received; }

} // namespace drive
