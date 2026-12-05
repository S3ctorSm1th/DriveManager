// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace drive {
// Looks up a function in a system library at run time and returns nullptr if the library or
// the function is not available. Libraries the app links against directly must load before
// the app starts, and a homebrew title may be refused one; looking it up here instead lets the
// app start and report the missing feature.
void *system_symbol(const char *module, const char *name) noexcept;
} // namespace drive
