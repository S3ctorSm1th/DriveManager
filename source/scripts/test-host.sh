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
"${CXX:-c++}" -std=c++20 -O2 -Wall -Wextra -Wpedantic -Wno-unused-function -Werror \
  "${san[@]}" -I native/src tests/features_test.cpp native/src/prefs.cpp native/src/fileops.cpp \
  native/src/fileio.cpp native/src/analyzer.cpp native/src/package_info.cpp native/src/artwork.cpp \
  native/src/storage.cpp "$build/cJSON.o" -o "$build/features-test"
"$build/features-test"
"${CXX:-c++}" -std=c++20 -O2 -pthread -Wall -Wextra -Werror "${san[@]}" -DDM_PACKAGE_INSTALL=1 \
  -I native/src tests/install_stream_test.cpp native/src/fileio.cpp -o "$build/install-stream-test"
"$build/install-stream-test"
"${CXX:-c++}" -std=c++20 -O2 -pthread -Wall -Wextra -Wpedantic -Werror "${san[@]}" \
  -I native/src tests/network_test.cpp native/src/payloads.cpp native/src/ftp.cpp native/src/fileio.cpp native/src/prefs.cpp \
  -o "$build/network-test"
"$build/network-test" tests/ftp_test.py
"${CXX:-c++}" -std=c++20 -O2 -pthread -Wall -Wextra -Wpedantic -Wno-unused-function -Werror "${san[@]}" \
  -I native/src tests/stage3_test.cpp native/src/apps.cpp native/src/webupload.cpp native/src/package_info.cpp \
  native/src/artwork.cpp native/src/storage.cpp native/src/fileio.cpp "$build/cJSON.o" -o "$build/stage3-test"
"$build/stage3-test" tests/upload_test.py
