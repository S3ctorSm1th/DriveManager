// SPDX-License-Identifier: GPL-3.0-or-later
// Host render harness: runs the real native UI (main.cpp + demo_renderer.cpp) against
// stubbed PS5 video, kernel and controller imports, and writes frames as PPM files.
//
// Script lines: "<frames> <buttons> [capture-name]". Buttons are '-' or names joined
// by '+' (cross, circle, square, triangle, up, down, left, right, l1, r1, l2, r2,
// options). Buttons are pressed on the step's first frame; after <frames> vblanks
// the most recently presented frame is written to <out>/<capture-name>.ppm.
#include "controller.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
constexpr unsigned width = 1920, height = 1080;
constexpr std::size_t frame_bytes = 0x1000000;

struct Step { unsigned frames; std::uint32_t buttons; std::string capture; };
std::vector<Step> steps;
std::string out_dir;
std::size_t step_index = 0;
unsigned step_frame = 0;
bool pressed_this_step = false;
std::uint32_t pending_buttons = 0;
void *buffers[2]{};
int front = -1;
std::uint64_t last_argument = 0;

std::uint32_t parse_buttons(const std::string &text) {
    if (text == "-") return 0;
    static const struct { const char *name; std::uint32_t bit; } table[] = {
        {"cross", drive::cross}, {"circle", drive::circle}, {"square", drive::square},
        {"triangle", drive::triangle}, {"up", drive::up}, {"down", drive::down},
        {"left", drive::left}, {"right", drive::right}, {"l1", drive::l1}, {"r1", drive::r1},
        {"l2", drive::l2}, {"r2", drive::r2}, {"options", drive::options},
    };
    std::uint32_t bits = 0;
    std::stringstream stream(text);
    std::string part;
    while (std::getline(stream, part, '+')) {
        bool found = false;
        for (const auto &entry : table)
            if (part == entry.name) { bits |= entry.bit; found = true; }
        if (!found) { std::fprintf(stderr, "unknown button %s\n", part.c_str()); std::exit(2); }
    }
    return bits;
}

std::size_t tiled_offset(unsigned x, unsigned y) {
    const std::uint32_t offset = ((y << 4) & 0x70U) ^ ((y << 5) & 0xf00U) ^ ((y << 9) & 0x1000U) ^
                                 ((y << 8) & 0x4000U) ^ ((x << 2) & 0xcU) ^ ((x << 5) & 0x380U) ^
                                 ((x << 4) & 0x400U) ^ ((x << 6) & 0x800U) ^ ((x << 9) & 0xa000U);
    const std::uint32_t blocks_per_row = (width + 127U) >> 7;
    return (static_cast<std::size_t>((y >> 7) * blocks_per_row + (x >> 7)) << 16) + offset;
}

void capture(const std::string &name) {
    if (front < 0) { std::fprintf(stderr, "no frame presented before %s\n", name.c_str()); std::exit(1); }
    const auto *bytes = static_cast<const std::uint8_t *>(buffers[front]);
    std::vector<std::uint8_t> rgb(width * height * 3);
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            std::uint32_t value;
            std::memcpy(&value, bytes + tiled_offset(x, y), 4);
            auto *p = &rgb[(y * width + x) * 3];
            p[0] = value & 0xff; p[1] = (value >> 8) & 0xff; p[2] = (value >> 16) & 0xff;
        }
    const std::string path = out_dir + "/" + name + ".ppm";
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << width << ' ' << height << "\n255\n";
    file.write(reinterpret_cast<const char *>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    std::printf("captured %s\n", path.c_str());
}

void advance() {
    if (step_index >= steps.size()) { std::fflush(stdout); std::_Exit(0); }
    auto &step = steps[step_index];
    if (!pressed_this_step) { pending_buttons |= step.buttons; pressed_this_step = true; }
    if (++step_frame >= step.frames) {
        if (!step.capture.empty()) capture(step.capture);
        ++step_index;
        step_frame = 0;
        pressed_this_step = false;
    }
}
} // namespace

namespace drive {
std::uint32_t poll_controller() noexcept {
    const auto value = pending_buttons;
    pending_buttons = 0;
    return value;
}
bool controller_ready() noexcept { return true; }
} // namespace drive

// Package installs on the host only record that they were submitted.
int submit_package(const char *, const char *) { return 0; }
int uninstall_app(const char *) { return 0; }

extern "C" {
std::size_t sceKernelGetDirectMemorySize() { return 0x40000000; }
int sceKernelAllocateDirectMemory(std::int64_t, std::int64_t, std::size_t, std::size_t, int,
                                  std::int64_t *physical) { *physical = 0; return 0; }
int sceKernelMapDirectMemory(void **address, std::size_t length, int, int, std::int64_t,
                             std::size_t alignment) {
    *address = std::aligned_alloc(alignment, length);
    if (*address) std::memset(*address, 0, length);
    return *address ? 0 : -1;
}
int sceKernelSendNotificationRequest(std::uint32_t, void *request, std::size_t, int) {
    std::fprintf(stderr, "notification: %s\n", static_cast<const char *>(request) + 45);
    std::_Exit(3);
}
int sceKernelUsleep(std::uint32_t microseconds) { return usleep(microseconds); }
int sceSystemServiceHideSplashScreen() { return 0; }
int sceVideoOutOpen(std::int32_t, std::int32_t, std::int32_t, const void *) { return 1; }
int sceVideoOutSetFlipRate(std::int32_t, std::int32_t) { return 0; }
void sceVideoOutSetBufferAttribute2(void *, std::uint64_t, std::uint32_t, std::uint32_t,
                                    std::uint32_t, std::uint64_t, std::uint32_t, std::uint64_t) {}
struct HostVideoBuffer { void *data, *metadata, *reserved0, *reserved1; };
int sceVideoOutRegisterBuffers2(std::int32_t, std::int32_t, std::int32_t, HostVideoBuffer *list,
                                std::int32_t count, void *, std::int32_t, void *) {
    for (int i = 0; i < count && i < 2; ++i) buffers[i] = list[i].data;
    return 0;
}
int sceVideoOutSubmitFlip(std::int32_t, std::int32_t index, std::uint32_t, std::int64_t argument) {
    front = index;
    last_argument = static_cast<std::uint64_t>(argument);
    return 0;
}
int sceVideoOutWaitVblank(std::int32_t) {
    usleep(4000);
    advance();
    return 0;
}
int sceVideoOutGetFlipStatus(std::int32_t, void *status) {
    std::memset(status, 0, 120);
    std::memcpy(static_cast<std::uint8_t *>(status) + 24, &last_argument, 8);
    return 0;
}
bool ps5ObserveOwnedAllocation(const void *) noexcept { return true; }
}

int dm_app_main();

int main(int argc, char **argv) {
    if (argc != 3) { std::fprintf(stderr, "usage: render-host <script> <out-dir>\n"); return 2; }
    out_dir = argv[2];
    std::ifstream script(argv[1]);
    std::string line;
    while (std::getline(script, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::stringstream stream(line);
        Step step{};
        std::string buttons;
        stream >> step.frames >> buttons >> step.capture;
        step.buttons = parse_buttons(buttons);
        if (!step.frames) step.frames = 1;
        steps.push_back(step);
    }
    (void)frame_bytes;
    return dm_app_main();
}
