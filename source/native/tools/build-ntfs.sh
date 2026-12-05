#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cache="$root/.deps/ntfs"
reference="$cache/reference"
source="$cache/source"
build="$cache/build"
mkdir -p "$cache" "$build"
if [[ ! -d "$reference/.git" ]]; then
    git clone --depth 1 --branch v1.15 --no-checkout https://github.com/owendswang/ps5-web-file-manager.git "$reference"
fi
git -C "$reference" checkout --detach v1.15
git -C "$reference" submodule update --init --depth 1 -- vendor/ntfs-3g
if [[ ! -f "$source/configure" ]]; then
    mkdir -p "$source"
    git -C "$reference/vendor/ntfs-3g" archive HEAD | tar -x -C "$source"
    (cd "$source" && patch -p1 < "$root/tools/ntfs-3g-library.patch" && autoreconf -fi)
fi
cd "$build"
sdk="$root/.deps/native/ps5-payload-sdk"
export PS5_PAYLOAD_SDK="$sdk"
runtime_patch="$root/tools/ntfs-ps5-runtime.patch"
if (cd "$source" && patch --dry-run --forward --batch -p1 < "$runtime_patch") >/dev/null 2>&1; then
    (cd "$source" && patch --forward --batch -p1 < "$runtime_patch")
elif ! (cd "$source" && patch --dry-run --reverse --force -p1 < "$runtime_patch") >/dev/null 2>&1; then
    echo "NTFS source does not match the expected PS5 runtime patch" >&2
    exit 1
fi
# The SDK stubs advertise host facilities that the native title cannot import.
# Select NTFS-3G's portable ffs implementation and its stderr log backend.
if [[ ! -f Makefile || ! -f .ps5-runtime-config-v1 ]]; then
    ac_cv_func_ffs=no ac_cv_header_syslog_h=no \
    CC="$sdk/bin/prospero-clang" AR=llvm-ar RANLIB=llvm-ranlib STRIP=llvm-strip \
    CFLAGS="-Os -ffunction-sections -fdata-sections" \
    "$source/configure" --host=x86_64-unknown-freebsd --disable-shared --enable-static \
        --disable-ntfs-3g --disable-ntfsprogs --disable-plugins --disable-crypto --disable-ldconfig
    touch .ps5-runtime-config-v1
fi
make -C libntfs-3g -j4
