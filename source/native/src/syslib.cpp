// SPDX-License-Identifier: GPL-3.0-or-later
#include "syslib.hpp"

#include <cstddef>

#ifdef __PROSPERO__
extern "C" int sceKernelLoadStartModule(const char *path, std::size_t argc, const void *argv,
                                        unsigned flags, void *option, int *result);
extern "C" int sceKernelDlsym(int handle, const char *name, void **address);
#endif

namespace drive {
void *system_symbol(const char *module, const char *name) noexcept {
#ifdef __PROSPERO__
    // Returns the existing handle when the library is already loaded.
    const int handle = sceKernelLoadStartModule(module, 0, nullptr, 0, nullptr, nullptr);
    if (handle < 0) return nullptr;
    void *address = nullptr;
    return sceKernelDlsym(handle, name, &address) == 0 ? address : nullptr;
#else
    (void)module;
    (void)name;
    return nullptr;
#endif
}
} // namespace drive
