#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out="$root/artifacts/ntfs-build"
mkdir -p "$out"
exec > >(tee "$out/build.log") 2>&1
for tool in clang clang++ llvm-config llvm-ar llvm-ranlib ld.lld make git autoreconf libtoolize patch wget unzip python3; do
    command -v "$tool" >/dev/null || { echo "Missing required program: $tool"; exit 1; }
done
# Build on the Linux filesystem so configure, permissions and symlinks work.
if [[ $# == 1 ]]; then
    work=$(realpath "$1")
    [[ -d "$work/native/.deps" && -O "$work" && "$work" == /tmp/tmp.* ]] || {
        echo "Expected the existing DriveManager build directory under /tmp"; exit 1;
    }
else
    work=$(mktemp -d)
fi
cp -R "$root/native" "$root/scripts" "$root/tests" "$work/"
cd "$work"
export PATH="$(llvm-config --bindir):$PATH"
export PS5_CLANG=$(command -v clang)
export CXX=$(command -v clang++)
"$CXX" -std=c++20 -O2 -pthread -DDM_PACKAGE_INSTALL=1 -I native/src tests/install_stream_test.cpp native/src/fileio.cpp -o install-stream-test
./install-stream-test
bash scripts/test-host.sh
bash scripts/build-native.sh
python3 scripts/check-imports.py native/build/eboot.elf native/tooling/native/runtime/api-surface.txt
cp -R native/dist/PPSA98848 "$out/"
# Loaders run eboot.bin as a program: keep it (and the runtime module) executable.
chmod 755 "$out/PPSA98848/eboot.bin" "$out/PPSA98848/sce_module/libc.prx"
cp native/build/eboot.elf "$out/"
echo "Native title ready in $out/PPSA98848"
