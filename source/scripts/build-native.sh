#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
export PS5_CLANG=${PS5_CLANG:-$(command -v clang-18 || command -v clang)}
export CXX=${CXX:-$(command -v clang++-18 || command -v clang++)}
cd "$root/native"
bash tools/build.sh Folder
