// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace drive {
struct Image {
    std::uint32_t *pixels;
    int width;
    int height;
};
Image load_png(const char *path) noexcept;
void release(Image &image) noexcept;
}
