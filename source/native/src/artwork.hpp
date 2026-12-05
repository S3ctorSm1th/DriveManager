// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace drive {
struct Image {
    std::uint32_t *pixels;
    int width;
    int height;
};
Image load_png(const char *path) noexcept;
Image load_png_memory(const unsigned char *data, std::size_t size) noexcept;
void release(Image &image) noexcept;
}
