#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"
build=$(mktemp -d)
trap 'rm -rf -- "$build"' EXIT
san=()
if [[ ${SANITIZE:-0} == 1 ]]; then
  san=(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
fi
"${CC:-cc}" -std=c11 -O2 "${san[@]}" -c native/src/cJSON.c -o "$build/cJSON.o"
"${CXX:-c++}" -std=c++20 -O2 -Wall -Wextra -Wpedantic -Wno-unused-function -Werror \
  "${san[@]}" -I native/src tests/storage_test.cpp native/src/storage.cpp \
  native/src/artwork.cpp "$build/cJSON.o" -o "$build/storage-test"
"$build/storage-test" native/assets/fallback.png
