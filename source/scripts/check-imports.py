#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fails when eboot.elf imports a libc symbol that the bundled libc.prx does not export.

The console resolves the app's libc imports against sce_module/libc.prx, whose exports are
listed in native/tooling/native/runtime/api-surface.txt. A missing one stops the app from
starting, and the build does not catch it, so this check runs after every native build.

usage: check-imports.py <eboot.elf> <api-surface.txt>
"""
import base64, hashlib, subprocess, sys

KEY = bytes.fromhex("518D64A635DED8C1E6B039B1C3E55230")
# Libraries an app may not load, or that this build does not ship a replacement for. The
# validated native example needs neither libkernel_sys nor the system installer; DriveManager
# looks those functions up at run time (src/syslib.cpp) so a refusal cannot stop it starting.
FORBIDDEN_LIBRARIES = {"libScePosixForWebKit.prx", "libkernel_sys.prx", "libSceAppInstUtil.prx"}


def nid(name):
    value = int.from_bytes(hashlib.sha1(name.encode() + KEY).digest()[:8], "little")
    return base64.b64encode(value.to_bytes(8, "big")).decode()[:11].replace("/", "-")


def main():
    elf, surface_path = sys.argv[1], sys.argv[2]
    surface = {line.split("|")[0] for line in open(surface_path) if "|" in line and not line.startswith("#")}
    symbols = subprocess.run(["llvm-readelf", "--dyn-syms", elf], capture_output=True, text=True, check=True).stdout
    imports = []
    for line in symbols.splitlines():
        parts = line.split()
        if len(parts) >= 8 and parts[6] == "UND" and "#" in parts[7]:
            name, _, suffix = parts[7].partition("#")
            imports.append((name, suffix))
    # Every libc import shares memcpy's library suffix.
    libc = {suffix for name, suffix in imports if name == nid("memcpy")}
    if len(libc) != 1:
        sys.exit("check-imports: could not find the libc import library")
    missing = sorted(name for name, suffix in imports if suffix in libc and name not in surface)
    needed = subprocess.run(["llvm-readelf", "-d", elf], capture_output=True, text=True, check=True).stdout
    forbidden = sorted(lib for lib in FORBIDDEN_LIBRARIES if f"[{lib}]" in needed)
    for name in missing:
        print(f"check-imports: libc import {name} is not exported by libc.prx", file=sys.stderr)
    for lib in forbidden:
        print(f"check-imports: eboot needs {lib}", file=sys.stderr)
    if missing or forbidden:
        sys.exit(1)
    print(f"check-imports: {sum(1 for _, s in imports if s in libc)} libc imports, all exported by libc.prx")


main()
