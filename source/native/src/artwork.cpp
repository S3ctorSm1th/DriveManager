// SPDX-License-Identifier: GPL-3.0-or-later
#include "artwork.hpp"
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__PROSPERO__) || defined(__PS5__)
#define STBI_ASSERT(expression) ((void)0)
#endif
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS 4096
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

namespace drive {

Image load_png(const char *path) noexcept {
    constexpr int max_bytes = 20 * 1024 * 1024;
    const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return {};
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
        info.st_size > max_bytes) {
        close(fd);
        return {};
    }
    const auto length = static_cast<int>(info.st_size);
    auto *data = static_cast<unsigned char *>(malloc(length));
    if (!data) { close(fd); return {}; }
    int used = 0;
    while (used < length) {
        const auto count = read(fd, data + used, length - used);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        used += static_cast<int>(count);
    }
    close(fd);
    int width = 0, height = 0, channels = 0;
    unsigned char *pixels = nullptr;
    if (used == length && stbi_info_from_memory(data, length, &width, &height, &channels) &&
        width * height <= 4096 * 2304)
        pixels = stbi_load_from_memory(data, length, &width, &height, &channels, 4);
    free(data);
    return {reinterpret_cast<std::uint32_t *>(pixels), width, height};
}

Image load_png_memory(const unsigned char *data, std::size_t size) noexcept {
    int width = 0, height = 0, channels = 0;
    if (!data || !size || size > 20 * 1024 * 1024) return {};
    const auto length = static_cast<int>(size);
    if (!stbi_info_from_memory(data, length, &width, &height, &channels) || width * height > 4096 * 2304)
        return {};
    auto *pixels = stbi_load_from_memory(data, length, &width, &height, &channels, 4);
    return {reinterpret_cast<std::uint32_t *>(pixels), width, height};
}

void release(Image &image) noexcept {
    stbi_image_free(image.pixels);
    image = {};
}

} // namespace drive
