// SPDX-License-Identifier: GPL-3.0-or-later
#include "controller.hpp"

extern "C" {
int scePadInit();
int scePadOpen(int user, int type, int index, const void *options);
int scePadReadState(int handle, void *state);
int sceUserServiceInitialize(const void *options);
int sceUserServiceGetInitialUser(int *user);
}

namespace drive {
namespace {
// The public compatibility layout starts with button bits and left stick X/Y.
struct alignas(8) PadState {
    std::uint32_t buttons;
    std::uint8_t left_x;
    std::uint8_t left_y;
    std::uint8_t reserved[250];
};
int handle = -1;
bool initialized = false;
bool readable = false;
unsigned wait_frames = 0;
std::uint32_t previous = 0;
unsigned held = 0;
}

std::uint32_t poll_controller() noexcept {
    if (handle < 0) {
        if (wait_frames > 0) { --wait_frames; return 0; }
        wait_frames = 60;
        if (!initialized) {
            const int priority = 700;
            (void)sceUserServiceInitialize(&priority);
            (void)scePadInit();
            initialized = true;
        }
        int user = -1;
        if (sceUserServiceGetInitialUser(&user) >= 0)
            handle = scePadOpen(user, 0, 0, nullptr);
        if (handle < 0) return 0;
    }
    PadState state{};
    state.left_x = state.left_y = 128;
    readable = scePadReadState(handle, &state) >= 0;
    if (!readable) { previous = 0; held = 0; return 0; }
    std::uint32_t flags = state.buttons;
    if (state.left_y < 56) flags |= Button::up;
    if (state.left_y > 200) flags |= Button::down;
    if (state.left_x < 56) flags |= Button::left;
    if (state.left_x > 200) flags |= Button::right;
    std::uint32_t pressed = flags & ~previous;
    held = flags != previous || !flags ? 0 : (held + 1 > 30 ? 17 : held + 1);
    if (held >= 18 && held % 6 == 0)
        pressed |= flags & (Button::up | Button::down | Button::l2 | Button::r2);
    previous = flags;
    return pressed;
}

bool controller_ready() noexcept { return readable; }

} // namespace drive
