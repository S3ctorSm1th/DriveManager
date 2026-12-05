// SPDX-License-Identifier: GPL-3.0-or-later
// Host tests for settings, the log, file actions, the drive analyzer and package metadata.
#include "analyzer.hpp"
#include "fileops.hpp"
#include "package_info.hpp"
#include "prefs.hpp"

#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace drive;

namespace {
struct Fixture {
    char name[64] = "/tmp/dm-features-XXXXXX";
    Fixture() { assert(mkdtemp(name)); }
    ~Fixture() { fs::remove_all(name); }
    std::string at(const std::string &relative) const { return std::string(name) + "/" + relative; }
};

void write(const std::string &path, std::size_t size, char fill = 'x') {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << std::string(size, fill);
}

void put_be32(std::vector<unsigned char> &d, std::size_t at, std::uint32_t v) {
    d[at] = v >> 24; d[at + 1] = v >> 16; d[at + 2] = v >> 8; d[at + 3] = v;
}

// Builds a minimal content header with named entries at `base`.
void content(std::vector<unsigned char> &d, std::size_t base,
             const std::vector<std::pair<std::uint32_t, std::pair<std::string, std::string>>> &items) {
    const std::size_t table = 0x100, names_at = 0x1000;
    std::string names(1, '\0');
    std::vector<std::uint32_t> name_offsets;
    for (auto &item : items) { name_offsets.push_back(names.size()); names += item.second.first + '\0'; }
    std::size_t data = 0x2000;
    if (d.size() < base + data) d.resize(base + data);
    memcpy(&d[base], "\x7f" "CNT", 4);
    put_be32(d, base + 0x10, items.size() + 1);
    put_be32(d, base + 0x18, table);
    // Name table entry.
    put_be32(d, base + table, 0x200);
    put_be32(d, base + table + 0x10, names_at);
    put_be32(d, base + table + 0x14, names.size());
    memcpy(&d[base + names_at], names.data(), names.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto at = base + table + (i + 1) * 0x20;
        const auto &body = items[i].second.second;
        if (d.size() < base + data + body.size()) d.resize(base + data + body.size() + 0x100);
        put_be32(d, at, items[i].first);
        put_be32(d, at + 4, name_offsets[i]);
        put_be32(d, at + 0x10, data);
        put_be32(d, at + 0x14, body.size());
        memcpy(&d[base + data], body.data(), body.size());
        data += (body.size() + 0xf) & ~std::size_t(0xf);
    }
    if (d.size() < 0x2000) d.resize(0x2000);
}

void save(const std::string &path, const std::vector<unsigned char> &d) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(d.data()), d.size());
}

std::string sfo() {
    // Two UTF-8 entries: TITLE and TITLE_ID, plus integer SYSTEM_VER.
    std::string keys = std::string("TITLE\0TITLE_ID\0SYSTEM_VER\0", 26);
    std::string values = std::string("Old Game\0\0\0\0", 12) + std::string("CUSA00001\0\0\0", 12) + std::string("\0\0\x50\x07", 4);
    std::string out(0x14 + 3 * 16, '\0');
    auto le = [&](std::size_t at, std::uint32_t v) { for (int i = 0; i < 4; ++i) out[at + i] = char(v >> (8 * i)); };
    out.replace(0, 4, std::string("\0PSF", 4));
    le(8, out.size()); le(12, out.size() + keys.size()); le(16, 3);
    auto index = [&](int i, int key, int fmt, int len, int off) {
        const std::size_t at = 0x14 + i * 16;
        out[at] = char(key); out[at + 2] = char(fmt & 0xff); out[at + 3] = char(fmt >> 8);
        le(at + 4, len); le(at + 8, len); le(at + 12, off);
    };
    index(0, 0, 0x0204, 9, 0);
    index(1, 6, 0x0204, 10, 12);
    index(2, 15, 0x0404, 4, 24);
    return out + keys + values;
}
} // namespace

static void check_utc() {
    for (long long t : {0LL, 951782400LL, 1709164800LL, 1764930000LL, 4102444799LL, -86400LL}) {
        const time_t value = static_cast<time_t>(t);
        struct tm expected{};
        gmtime_r(&value, &expected);
        const auto got = drive::utc_time(t);
        assert(got.year == expected.tm_year + 1900 && got.month == expected.tm_mon + 1 && got.day == expected.tm_mday);
        assert(got.hour == expected.tm_hour && got.minute == expected.tm_min && got.second == expected.tm_sec);
    }
    std::puts("PASS UTC calendar conversion");
}

int main() {
    check_utc();
    Fixture fx;

    // Settings round-trip, defaults for missing and malformed values.
    Settings settings{};
    settings.verify = true; settings.reserve_index = 3; settings.sort_mode = 1; settings.grid = false; settings.ftp = true; settings.web = true;
    assert(save_settings(fx.at("settings.txt").c_str(), settings));
    auto loaded = load_settings(fx.at("settings.txt").c_str());
    assert(loaded.verify && loaded.reserve_index == 3 && loaded.sort_mode == 1 && !loaded.grid && loaded.ftp && loaded.web && loaded.logging);
    std::ofstream(fx.at("bad.txt")) << "reserve=9\nsort=x\nverify=maybe\nnoise\n";
    loaded = load_settings(fx.at("bad.txt").c_str());
    assert(loaded.reserve_index == 0 && loaded.sort_mode == 0 && !loaded.verify);
    assert(load_settings(fx.at("missing.txt").c_str()).grid);
    puts("PASS settings save, load and defaults");

    // Log lines are appended with a timestamp.
    log_open(fx.at("log.txt").c_str());
    log_line("first %d", 1);
    log_line("second");
    std::ifstream log(fx.at("log.txt"));
    std::string a, b;
    std::getline(log, a); std::getline(log, b);
    assert(a.ends_with("first 1") && b.ends_with("second") && a.find("UTC") != std::string::npos);
    log_open(nullptr);
    puts("PASS log append");

    // File actions.
    write(fx.at("drive/a.txt"), 10);
    assert(make_folder(fx.at("drive").c_str(), "New") == 0);
    assert(make_folder(fx.at("drive").c_str(), "New") == EEXIST);
    assert(rename_entry(fx.at("drive").c_str(), "a.txt", "b.txt") == 0 && fs::exists(fx.at("drive/b.txt")));
    write(fx.at("drive/c.txt"), 1);
    assert(rename_entry(fx.at("drive").c_str(), "b.txt", "c.txt") == EEXIST);
    assert(rename_entry(fx.at("drive").c_str(), "b.txt", "../x") == EINVAL);
    write(fx.at("drive/New/deep/er/file.bin"), 5);
    fs::create_symlink(fx.at("drive/c.txt"), fx.at("drive/New/link"));
    assert(remove_entry(fx.at("drive").c_str(), "New") == 0 && !fs::exists(fx.at("drive/New")));
    assert(fs::exists(fx.at("drive/c.txt"))); // The link target survives.
    assert(remove_entry(fx.at("drive").c_str(), "..") == EINVAL);
    puts("PASS rename, delete and new folder");

    // Analyzer totals, categories, top folders and largest files.
    write(fx.at("scan/Games/PPSA00001/sce_sys/param.json"), 100);
    write(fx.at("scan/Games/PPSA00001/eboot.bin"), 5000);
    write(fx.at("scan/Movies/film.mkv"), 3000);
    write(fx.at("scan/Movies/clip.MP4"), 1000);
    write(fx.at("scan/big.pkg"), 7000);
    write(fx.at("scan/pics/a.png"), 200);
    write(fx.at("scan/notes.txt"), 50);
    Analysis analysis;
    analyze(fx.at("scan").c_str(), analysis);
    assert(analysis.done && !analysis.error && analysis.files == 7 && analysis.total == 16350);
    assert(analysis.by_category[cat_games] == 5100 && analysis.by_category[cat_packages] == 7000);
    assert(analysis.by_category[cat_video] == 4000 && analysis.by_category[cat_images] == 200 && analysis.by_category[cat_other] == 50);
    assert(analysis.top_count == 5 && !strcmp(analysis.top[0].name, "big.pkg") && !strcmp(analysis.top[1].name, "Games"));
    assert(analysis.top[1].bytes == 5100 && analysis.top[1].folder && analysis.top[1].files == 2);
    assert(analysis.largest_count == 7 && !strcmp(analysis.largest[0].name, "big.pkg"));
    assert(!strcmp(analysis.largest[1].name, "Games/PPSA00001/eboot.bin"));
    struct Stop { static bool now(const Analysis &, void *) { return true; } };
    for (int i = 0; i < 600; ++i) write(fx.at("many/f" + std::to_string(i)), 1);
    analyze(fx.at("many").c_str(), analysis, Stop::now, nullptr);
    assert(analysis.canceled && !analysis.done);
    analyze(fx.at("nowhere").c_str(), analysis);
    assert(analysis.error && analysis.done);
    puts("PASS analyzer totals, categories, ranking and cancel");

    // Package metadata: PS5 (FIH with param.json) and PS4 (CNT with param.sfo).
    std::vector<unsigned char> ps5(0x10000);
    memcpy(ps5.data(), "\x7f" "FIH", 4);
    const std::size_t base = 0x8000;
    for (int i = 0; i < 8; ++i) ps5[0x58 + i] = static_cast<unsigned char>(base >> (8 * i));
    content(ps5, base, {{0x2000, {"param.json", R"({"titleId":"PPSA12345","contentId":"UP0000-PPSA12345_00-TESTTESTTESTTEST","contentVersion":"01.002.000","requiredSystemSoftwareVersion":"0x0700000000000000","localizedParameters":{"defaultLanguage":"en-US","en-US":{"titleName":"Test Game"}}})"}}});
    save(fx.at("game.pkg"), ps5);
    PackageMeta meta{};
    assert(read_package(fx.at("game.pkg").c_str(), meta));
    assert(!strcmp(meta.platform, "PS5") && !strcmp(meta.title, "Test Game") && !strcmp(meta.title_id, "PPSA12345"));
    assert(!strcmp(meta.version, "01.002.000") && !strcmp(meta.required, "0x0700000000000000"));
    std::vector<unsigned char> ps4;
    content(ps4, 0, {{0x1000, {"param.sfo", sfo()}}});
    save(fx.at("old.pkg"), ps4);
    assert(read_package(fx.at("old.pkg").c_str(), meta));
    assert(!strcmp(meta.platform, "PS4") && !strcmp(meta.title, "Old Game") && !strcmp(meta.title_id, "CUSA00001"));
    assert(!strcmp(meta.required, "0x0750000000000000"));
    write(fx.at("fake.pkg"), 0x3000);
    assert(!read_package(fx.at("fake.pkg").c_str(), meta));
    ps5[0x58] = 0xff; // Bad offset falls back to the 64 KiB scan and then fails cleanly.
    save(fx.at("broken.pkg"), ps5);
    assert(!read_package(fx.at("broken.pkg").c_str(), meta));
    puts("PASS package metadata for PS5 and PS4 packages");
}
