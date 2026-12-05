// SPDX-License-Identifier: GPL-3.0-or-later
// Host tests for the payload manager and the FTP server.
#include "ftp.hpp"
#include "payloads.hpp"
#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <pthread.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace drive;

static void write_file(const std::string &path, const std::string &data) {
    FILE *f = fopen(path.c_str(), "wb");
    assert(f);
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}

struct Sink { int fd; std::string got; };
static void *sink_thread(void *raw) {
    auto *sink = static_cast<Sink *>(raw);
    int client = accept(sink->fd, nullptr, nullptr);
    char buffer[4096];
    for (ssize_t n; (n = recv(client, buffer, sizeof(buffer), 0)) > 0;) sink->got.append(buffer, size_t(n));
    close(client);
    return nullptr;
}

int main(int argc, char **argv) {
    const char *python_test = argc > 1 ? argv[1] : nullptr;
    char base[] = "/tmp/dm-net-XXXXXX";
    assert(mkdtemp(base));
    const std::string root = base;

    // Repo list.
    assert(valid_repo("ps5-payload-dev/elfldr"));
    assert(!valid_repo("elfldr") && !valid_repo("a/b/c") && !valid_repo("a/..") && !valid_repo("bad name/x"));
    const std::string repos = root + "/repos.txt";
    assert(add_user_repo(repos.c_str(), "https://github.com/someone/cool-payload/releases") == 0);
    assert(add_user_repo(repos.c_str(), "someone/cool-payload") == EEXIST);
    assert(add_user_repo(repos.c_str(), "github.com/other/thing.git") == 0);
    assert(add_user_repo(repos.c_str(), "ps5-payload-dev/ftpsrv") == EEXIST); // Already built in.
    assert(add_user_repo(repos.c_str(), "not a repo") == EINVAL);
    char list[64][repo_size];
    assert(load_user_repos(repos.c_str(), list, 64) == 2);
    assert(!strcmp(list[0], "someone/cool-payload") && !strcmp(list[1], "other/thing"));
    assert(remove_user_repo(repos.c_str(), "someone/cool-payload") == 0);
    assert(load_user_repos(repos.c_str(), list, 64) == 1);
    assert(remove_user_repo(repos.c_str(), "nobody/here") == ENOENT);
    for (unsigned i = 0; i < catalog_count; ++i) assert(valid_repo(catalog[i].repo));

    // Finding payloads and matching them to the catalogue.
    mkdir((root + "/usb").c_str(), 0755);
    mkdir((root + "/usb/payloads").c_str(), 0755);
    write_file(root + "/usb/payloads/ftpsrv-v0.22.elf", std::string(1000, 'f'));
    write_file(root + "/usb/payloads/kstuff-ng.elf", "k");
    write_file(root + "/usb/payloads/readme.txt", "no");
    write_file(root + "/usb/etaHEN-2.5B.bin", "e");
    const std::string usb = root + "/usb";
    const char *roots[] = {usb.c_str()};
    LocalPayload found[16];
    const unsigned count = find_payloads(roots, 1, found, 16);
    assert(count == 3);
    assert(!strcmp(found[0].name, "etaHEN-2.5B.bin") && !strcmp(found[1].name, "ftpsrv-v0.22.elf"));
    assert(found[1].size == 1000);
    assert(!strcmp(catalog[catalog_match("ftpsrv-v0.22.elf")].name, "ftpsrv"));
    assert(!strcmp(catalog[catalog_match("kstuff-ng.elf")].name, "kstuff-ng"));
    assert(!strcmp(catalog[catalog_match("etaHEN-2.5B.bin")].name, "etaHEN"));
    assert(catalog_match("random.elf") == -1);

    // Sending to a loader.
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    assert(!bind(fd, (sockaddr *)&addr, sizeof(addr)) && !listen(fd, 1) && !getsockname(fd, (sockaddr *)&addr, &len));
    Sink sink{fd, {}};
    pthread_t thread;
    pthread_create(&thread, nullptr, sink_thread, &sink);
    assert(send_payload(found[1].path, ntohs(addr.sin_port)) == 0);
    pthread_join(thread, nullptr);
    assert(sink.got == std::string(1000, 'f'));
    close(fd);
    assert(send_payload(found[1].path, ntohs(addr.sin_port)) == ECONNREFUSED);
    assert(send_payload((root + "/missing.elf").c_str(), 9021) != 0);
    for (const char *bad : {"1.2.3", "256.0.0.1", "1.2.3.4.5", "a.b.c.d", "1..2.3", "1.2.3.4 ", "1234.1.1.1"})
        assert(send_payload(found[1].path, 9021, bad) == EINVAL);

    // FTP server, driven by Python's ftplib.
    if (python_test) {
        mkdir((root + "/ftp").c_str(), 0755);
        write_file(root + "/ftp/hello.txt", "hello from the console\n");
        unsigned port = 0;
        for (unsigned p = 21210; p < 21260 && !port; ++p) if (ftp_start(p, (root + "/ftp").c_str()) == 0) port = p;
        assert(port && ftp_running() && ftp_port() == port);
        char command[600];
        snprintf(command, sizeof(command), "python3 -I '%s' %u '%s/ftp'", python_test, port, root.c_str());
        const int status = system(command);
        assert(status == 0);
        ftp_stop();
        assert(!ftp_running());
    }
    char ip[64];
    if (local_address(ip, sizeof(ip))) printf("local address: %s\n", ip);
    snprintf(base, sizeof(base), "%s", root.c_str());
    std::string cleanup = "rm -rf '" + root + "'";
    if (system(cleanup.c_str())) return 1;
    puts("network tests passed");
    return 0;
}
