// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace drive {
enum Button : std::uint32_t {
    options = 0x8, up = 0x10, right = 0x20, down = 0x40, left = 0x80,
    l2 = 0x100, r2 = 0x200, l1 = 0x400, r1 = 0x800,
    triangle = 0x1000, circle = 0x2000, cross = 0x4000, square = 0x8000,
};
std::uint32_t poll_controller() noexcept;
bool controller_ready() noexcept;
}
