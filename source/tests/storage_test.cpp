// SPDX-License-Identifier: GPL-3.0-or-later
#include "artwork.hpp"
#include "storage.hpp"

#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace drive;

namespace {
struct Fixture {
    char name[64] = "/tmp/drivemanager-test-XXXXXX";
    Fixture() { assert(mkdtemp(name)); }
    ~Fixture() { fs::remove_all(name); }
};

struct Observation {
    std::uint64_t last = 0;
    std::uint64_t expected = 0;
    unsigned events = 0;
    bool cancel = false;
    const char *add_destination = nullptr;
};

bool observe_report(const CopyReport &report, void *opaque) {
    auto &result = *static_cast<Observation *>(opaque);
    assert(report.processed >= result.last);
    assert(report.processed <= report.total);
    assert(report.total == result.expected);
    result.last = report.processed;
    ++result.events;
    if (result.add_destination && report.state == CopyState::syncing) {
        std::ofstream(result.add_destination) << "previous content";
        result.add_destination = nullptr;
    }
    return result.cancel && report.processed > 0;
}

std::string read_all(const fs::path &path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void check(bool condition, const char *name) {
    if (!condition) { std::cerr << "FAIL " << name << '\n'; std::abort(); }
    std::cout << "PASS " << name << '\n';
}
}

int main(int argc, char **argv) {
    assert(argc == 2);
    Fixture fixture;
    const fs::path root(fixture.name);
    const auto source = root / "source";
    const auto target = root / "target";
    const auto large_directory = root / "large-directory";
    const auto title = source / "Milky Way";
    fs::create_directories(title / "sce_sys");
    fs::create_directory(target);
    fs::create_directory(source / "Notes");
    std::ofstream(title / "sce_sys" / "param.json") <<
      R"({"titleId":"PPSA98848","contentVersion":"01.004.000","requiredSystemSoftwareVersion":"0x12070000","localizedParameters":{"defaultLanguage":"en-US","en-US":{"titleName":"Milky Way"}}})";

    const auto png = fs::path(argv[1]);
    fs::copy_file(png, title / "sce_sys" / "icon0.png");
    const auto small = source / "Authorized.PKG";
    constexpr std::size_t count = 12U * 1024U * 1024U;
    std::string payload(count, '\0');
    for (std::size_t i = 0; i < count; ++i) payload[i] = static_cast<char>(i % 251);
    std::ofstream(small, std::ios::binary).write(payload.data(), payload.size());
    const auto sparse = source / "Large.data";
    std::ofstream{ sparse };
    constexpr std::uint64_t large_size = 5ULL * 1024 * 1024 * 1024;
    fs::resize_file(sparse, large_size);
    fs::create_symlink(small, source / "symlink.pkg");
    fs::create_directory_symlink(title, source / "symlink-folder");
    fs::create_symlink(target, root / "fake-target");

    char child[path_size];
    check(child_path(source.c_str(), "Notes", child) && fs::path(child) == source / "Notes",
          "safe child path");
    check(!child_path(source.c_str(),"../target",child) &&
          !child_path(source.c_str(),"..",child) &&
          !child_path(source.c_str(),".",child) &&
          !child_path(source.c_str(),"",child), "path traversal rejected");

    auto *listing = new Listing;
    list(source.c_str(), Order::name, *listing);
    check(listing->error == 0 && listing->count == 4 &&
          listing->entries[0].kind == Kind::game_folder &&
          listing->entries[2].kind == Kind::pkg_candidate, "listing, folder metadata and extension classification");
    list(source.c_str(), Order::largest, *listing);
    check(listing->entries[0].bytes == large_size && listing->entries[1].bytes == count,
          "64-bit sizes and descending order");
    list((root / "missing").c_str(), Order::name, *listing);
    check(listing->error == ENOENT && listing->count == 0, "missing folder status");
    fs::create_directory(large_directory);
    for (unsigned i = 0; i < entry_limit + 2; ++i)
        std::ofstream(large_directory / ("file-" + std::to_string(i)));
    list(large_directory.c_str(), Order::name, *listing);
    check(listing->count == entry_limit && listing->limited && !listing->error,
          "directory limit surfaced");
    delete listing;
    Storage storage{};
    check(volume(source.c_str(),storage) && storage.capacity >= storage.available,
          "filesystem capacity and availability");

    Metadata details{};
    check(metadata(title.c_str(),details) && std::string(details.title) == "Milky Way" &&
          std::string(details.version) == "01.004.000" && std::string(details.title_id) == "PPSA98848",
          "valid localized metadata");
    check(artwork(title.c_str(),true,child) && fs::path(child).filename() == "icon0.png",
          "artwork fallback selection");
    Image image = load_png(child);
    check(image.pixels && image.width == 560 && image.height == 320, "bounded PNG decoder");
    release(image);
    check(!image.pixels && !load_png(small.c_str()).pixels, "image release and bad image");
    std::ofstream(title / "sce_sys" / "param.json", std::ios::trunc) << "{bad}";
    check(!metadata(title.c_str(),details), "malformed metadata rejected");
    std::ofstream(title / "sce_sys" / "param.json", std::ios::trunc) << std::string(140000,' ');
    check(!metadata(title.c_str(),details), "oversized metadata rejected");

    Observation obs{0,count};
    auto result = copy_file(small.c_str(), target.c_str(),"Copied.pkg", observe_report,&obs);
    check(result.state == CopyState::complete && result.error == 0 &&
          result.processed == count && obs.events > 2, "file copy and measured observer");
    check(read_all(target / "Copied.pkg") == payload && read_all(small) == payload,
          "full 12 MiB copy matches the original byte for byte");
    result = copy_file(small.c_str(),target.c_str(),"Copied.pkg");
    check(result.state == CopyState::failed && result.error == EEXIST &&
          read_all(target / "Copied.pkg") == payload, "duplicate destination preserved");
    result = copy_file((source / "symlink.pkg").c_str(),target.c_str(),"Link.pkg");
    check(result.state == CopyState::failed && !fs::exists(target / "Link.pkg"), "symlink source blocked");
    result = copy_file(small.c_str(),(root / "fake-target").c_str(),"Link.pkg");
    check(result.state == CopyState::failed && !fs::exists(target / "Link.pkg"), "symlink destination blocked");
    result = copy_file(small.c_str(),target.c_str(),"../escape.pkg");
    check(result.state == CopyState::failed && !fs::exists(root / "escape.pkg"), "destination traversal blocked");

    obs = {0,count,0,true};
    result = copy_file(small.c_str(),target.c_str(),"Cancel.pkg",observe_report,&obs);
    check(result.state == CopyState::canceled && result.processed > 0 &&
          !fs::exists(target / "Cancel.pkg"), "cancel removes unpublished partial output");
    const auto collision = target / "Raced.pkg";
    obs = {0,count,0,false,collision.c_str()};
    result = copy_file(small.c_str(),target.c_str(),"Raced.pkg",observe_report,&obs);
    check(result.state == CopyState::failed && result.error == EEXIST &&
          read_all(collision) == "previous content", "concurrent destination creation preserved");
    for (const auto &file : fs::directory_iterator(target))
        check(file.path().extension() != ".part", "temporary file removed");

    obs = {0,count};
    result = verify_copy(small.c_str(),(target / "Copied.pkg").c_str(),observe_report,&obs);
    check(result.state == CopyState::complete && result.error == 0 &&
          result.processed == count && obs.events > 2, "copy check confirms identical bytes");
    fs::copy_file(target / "Copied.pkg", target / "Altered.pkg");
    {
        std::fstream altered(target / "Altered.pkg", std::ios::in | std::ios::out | std::ios::binary);
        altered.seekp(static_cast<std::streamoff>(count - 3));
        altered.put('\x7f');
    }
    result = verify_copy(small.c_str(),(target / "Altered.pkg").c_str());
    check(result.state == CopyState::failed && result.error == EBADMSG &&
          fs::exists(target / "Altered.pkg"), "copy check reports a changed byte and keeps the file");
    fs::resize_file(target / "Altered.pkg", count - 1);
    result = verify_copy(small.c_str(),(target / "Altered.pkg").c_str());
    check(result.state == CopyState::failed && result.error == EBADMSG, "copy check reports a size mismatch");
    obs = {0,count,0,true};
    result = verify_copy(small.c_str(),(target / "Copied.pkg").c_str(),observe_report,&obs);
    check(result.state == CopyState::committed_warning && result.error == ECANCELED &&
          fs::exists(target / "Copied.pkg"), "canceled copy check keeps the saved copy");
    result = verify_copy(small.c_str(),(target / "absent").c_str());
    check(result.state == CopyState::failed && result.error == ENOENT, "copy check missing copy status");

    std::ofstream(source / "Zero.data");
    result = copy_file((source / "Zero.data").c_str(),target.c_str(),"Empty.data");
    check(result.state == CopyState::complete && fs::file_size(target / "Empty.data") == 0,
          "zero-length copy");
    result = copy_file((source / "absent").c_str(),target.c_str(),"Missing.data");
    check(result.state == CopyState::failed && result.error == ENOENT, "missing source status");

    if (std::getenv("DRIVE_TEST_LARGE")) {
        const auto large_copy = target / "Large.data";
        Observation large_obs{0,large_size};
        result = copy_file(sparse.c_str(),target.c_str(),"Large.data",observe_report,&large_obs);
        check(result.state == CopyState::complete && result.processed == large_size &&
              fs::file_size(large_copy) == large_size && large_obs.events > 2,
              "complete 5 GiB file copy with 64-bit progress and exact output size");
        std::ifstream input(large_copy,std::ios::binary);
        std::array<char,256*1024> block{};
        const std::array<char,256*1024> zero{};
        std::uint64_t verified = 0;
        while (input.read(block.data(),block.size())) {
            assert(block == zero);
            verified += block.size();
        }
        check(verified == large_size && input.eof() && !input.bad(),
              "all 5 GiB of destination content verified");
    }
}
