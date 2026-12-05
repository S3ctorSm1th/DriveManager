// SPDX-License-Identifier: GPL-3.0-or-later
// Host tests for the installed-app list, save backup and restore, and the upload page.
#include "apps.hpp"
#include "webupload.hpp"
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

using namespace drive;

static void write_file(const std::string &path, const std::string &data) {
    FILE *f = fopen(path.c_str(), "wb");
    assert(f);
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}
static std::string read_file(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return "<missing>";
    std::string out;
    char buffer[4096];
    for (size_t n; (n = fread(buffer, 1, sizeof(buffer), f)) > 0;) out.append(buffer, n);
    fclose(f);
    return out;
}
static void mkdirs(const std::string &path) {
    std::string partial;
    for (size_t i = 1; i <= path.size(); ++i)
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
}

int main(int argc, char **argv) {
    char base[] = "/tmp/dm-stage3-XXXXXX";
    assert(mkdtemp(base));
    const std::string root = base;

    // Two installed apps, one PS5 with param.json and one PS4 with param.sfo.
    mkdirs(root + "/user/app/PPSA01234");
    write_file(root + "/user/app/PPSA01234/eboot.bin", std::string(5000, 'x'));
    mkdirs(root + "/user/appmeta/PPSA01234");
    write_file(root + "/user/appmeta/PPSA01234/param.json",
               R"({"titleId":"PPSA01234","contentVersion":"01.002.000","localizedParameters":{"defaultLanguage":"en-US","en-US":{"titleName":"Zebra Quest"}}})");
    mkdirs(root + "/user/app/CUSA00001");
    write_file(root + "/user/app/CUSA00001/app.pkg", std::string(100, 'y'));
    mkdirs(root + "/user/app/not-an-app");
    // Save data for both users of the PS5 title.
    mkdirs(root + "/user/home/1000aaaa/savedata_prospero/PPSA01234/slot0");
    write_file(root + "/user/home/1000aaaa/savedata_prospero/PPSA01234/slot0/data.bin", "save one");
    mkdirs(root + "/user/home/2000bbbb/savedata_prospero/PPSA01234");
    write_file(root + "/user/home/2000bbbb/savedata_prospero/PPSA01234/sce_sys.bin", "save two");

    InstalledApp apps[8];
    const unsigned count = list_apps(root.c_str(), apps, 8);
    assert(count == 2);
    assert(!strcmp(apps[0].id, "CUSA00001") && !strcmp(apps[0].title, "CUSA00001") && apps[0].ps4 && !apps[0].has_save);
    assert(!strcmp(apps[1].title, "Zebra Quest") && !strcmp(apps[1].version, "01.002.000"));
    assert(apps[1].bytes == 5000 && apps[1].has_save && !apps[1].ps4);
    puts("PASS installed apps");

    const std::string backups = root + "/backups";
    assert(backup_saves(root.c_str(), "CUSA00001", backups.c_str()) == ENOENT);
    assert(backup_saves(root.c_str(), "../etc", backups.c_str()) == EINVAL);
    assert(!has_backup("PPSA01234", backups.c_str()));
    assert(backup_saves(root.c_str(), "PPSA01234", backups.c_str()) == 0);
    assert(has_backup("PPSA01234", backups.c_str()));
    assert(read_file(backups + "/PPSA01234/1000aaaa/savedata_prospero/slot0/data.bin") == "save one");
    assert(read_file(backups + "/PPSA01234/2000bbbb/savedata_prospero/sce_sys.bin") == "save two");
    // A second backup replaces the first.
    write_file(root + "/user/home/1000aaaa/savedata_prospero/PPSA01234/slot0/data.bin", "save one v2");
    assert(backup_saves(root.c_str(), "PPSA01234", backups.c_str()) == 0);
    assert(read_file(backups + "/PPSA01234/1000aaaa/savedata_prospero/slot0/data.bin") == "save one v2");
    // Restore after the save is damaged.
    write_file(root + "/user/home/1000aaaa/savedata_prospero/PPSA01234/slot0/data.bin", "broken");
    assert(restore_saves(root.c_str(), "PPSA01234", backups.c_str()) == 0);
    assert(read_file(root + "/user/home/1000aaaa/savedata_prospero/PPSA01234/slot0/data.bin") == "save one v2");
    assert(restore_saves(root.c_str(), "PPSA99999", backups.c_str()) == ENOENT);
    puts("PASS save backup and restore");

    if (argc > 1) {
        const std::string payloads = root + "/up/payloads", packages = root + "/up/packages";
        mkdirs(root + "/up");
        unsigned port = 0;
        for (unsigned p = 28090; p < 28140 && !port; ++p)
            if (web_start(p, payloads.c_str(), packages.c_str()) == 0) port = p;
        assert(port && web_running());
        char command[600];
        snprintf(command, sizeof(command), "python3 -I '%s' %u '%s/up'", argv[1], port, root.c_str());
        assert(system(command) == 0);
        assert(web_received() == 2);
        web_stop();
        assert(!web_running());
        puts("PASS upload page");
    }
    const std::string cleanup = "rm -rf '" + root + "'";
    return system(cleanup.c_str()) ? 1 : 0;
}
