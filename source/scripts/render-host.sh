#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Render the real native UI on the host against a fixture library and save PNG frames.
# usage: scripts/render-host.sh <script> <output-dir>
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
script=$(realpath "$1")
mkdir -p "$2"
out=$(realpath "$2")
build=$(mktemp -d)
trap 'rm -rf -- "$build"' EXIT
fixture="$build/fixture"

python3 -I - "$root" "$fixture" <<'PY'
import json, os, sys
from pathlib import Path
from PIL import Image
root, fixture = Path(sys.argv[1]), Path(sys.argv[2])
assets = root / "preview" / "assets"
(fixture / "app0" / "assets").mkdir(parents=True)
(fixture / "app0" / "assets" / "fallback.png").write_bytes((root / "native/assets/fallback.png").read_bytes())
(fixture / "download0").mkdir()
usb = fixture / "mnt" / "usb0"
def game(name, title_id, version, art=None):
    system = usb / name / "sce_sys"
    system.mkdir(parents=True)
    (system / "param.json").write_text(json.dumps({
        "titleId": title_id, "contentVersion": version, "requiredSystemSoftwareVersion": "0x0750000000000000",
        "localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": name}}}))
    if art:
        image = Image.open(assets / art).convert("RGB")
        image.save(system / "pic0.png")
        side = min(image.size)
        image.crop(((image.width - side) // 2, 0, (image.width + side) // 2, side)).resize((512, 512)).save(system / "icon0.png")
game("Aster Veil", "PPSA99101", "01.004.000", "aster.webp")
game("North Arc", "PPSA99103", "02.000.000", "north.webp")
game("Vesper Tide", "PPSA99104", "01.000.000")
def sparse(name, size):
    with open(usb / name, "wb") as handle:
        handle.truncate(size)
sparse("Ochre Signal.pkg", 22_400_000_000)
sparse("Harbor Lights.pkg", 1_500_000_000)
(usb / "Readme.txt").write_text("Fixture drive for host rendering.\n" * 120)
import os, shutil
if os.environ.get("SAMPLE_PKG"):
    shutil.copyfile(os.environ["SAMPLE_PKG"], usb / "DriveManager.pkg")
movies = usb / "Movies"
movies.mkdir()
for name, size in (("Trip.mkv", 4_200_000_000), ("Clip.mp4", 900_000_000)):
    with open(movies / name, "wb") as handle:
        handle.truncate(size)
(usb / "Screenshots").mkdir()
for i in range(6):
    (usb / "Screenshots" / f"shot{i}.png").write_bytes(b"x" * 300_000)
payloads = usb / "payloads"
payloads.mkdir()
for name, size in (("elfldr.elf", 120_000), ("ftpsrv-v0.22.elf", 210_000), ("kstuff-ng.elf", 96_000),
                   ("my-test-payload.elf", 40_000)):
    (payloads / name).write_bytes(b"\x7fELF" + b"\0" * (size - 4))
(fixture / "download0" / "DriveManager").mkdir(parents=True)
(fixture / "download0" / "DriveManager" / "repos.txt").write_text("someone/my-favourite-payload\n")
apps = [("PPSA01001", "Aster Veil", "01.004.000", 48_200_000_000, False, True),
        ("PPSA01002", "North Arc", "02.000.000", 31_500_000_000, False, True),
        ("PPSA01003", "Vesper Tide", "01.000.000", 9_800_000_000, False, False),
        ("CUSA00104", "Harbor Lights", "01.05", 14_100_000_000, True, True),
        ("PPSA98847", "DriveManager", "01.000.000", 2_400_000, False, False)]
for title_id, name, version, size, ps4, save in apps:
    folder = fixture / "user" / "app" / title_id
    folder.mkdir(parents=True)
    with open(folder / "app.pkg", "wb") as handle:
        handle.truncate(size)
    meta = fixture / "user" / "appmeta" / title_id
    meta.mkdir(parents=True)
    (meta / "param.json").write_text(json.dumps({"titleId": title_id, "contentVersion": version,
        "localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": name}}}))
    if save:
        kind = "savedata" if ps4 else "savedata_prospero"
        saves = fixture / "user" / "home" / "10000001" / kind / title_id
        saves.mkdir(parents=True)
        (saves / "sdimg_save0").write_bytes(b"s" * 4096)
PY

# SANITIZE=1 builds with AddressSanitizer and UBSan (uses the default c++ toolchain).
cxx=clang++ cc=clang san=()
if [[ ${SANITIZE:-0} == 1 ]]; then
  cxx=c++ cc=cc san=(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
fi
"$cxx" -std=c++20 -O2 -Wall -Wextra -Werror -Wno-unused-function "${san[@]}" -I "$root/native/src" \
  -DDM_VOLUME_ROOT="\"$fixture\"" -DDM_EXACT_USB_MOUNT=0 -DDM_PACKAGE_INSTALL=1 -Dmain=dm_app_main \
  -c "$root/native/src/main.cpp" -o "$build/main.o"
"$cc" -std=c11 -O2 "${san[@]}" -c "$root/native/src/cJSON.c" -o "$build/cJSON.o"
"$cxx" -std=c++20 -O2 -Wall -Wextra -Werror -Wno-unused-function "${san[@]}" -I "$root/native/src" \
  "$root/tests/render_host.cpp" "$root/native/src/demo_renderer.cpp" \
  "$root/native/src/storage.cpp" "$root/native/src/artwork.cpp" "$root/native/src/analyzer.cpp" \
  "$root/native/src/fileio.cpp" "$root/native/src/fileops.cpp" "$root/native/src/package_info.cpp" \
  "$root/native/src/prefs.cpp" "$root/native/src/payloads.cpp" "$root/native/src/ftp.cpp" \
  "$root/native/src/apps.cpp" "$root/native/src/webupload.cpp" \
  "$build/main.o" "$build/cJSON.o" -lpthread -o "$build/render-host"
(cd "$build" && ./render-host "$script" "$out")
python3 -I - "$out" <<'PY'
import sys
from pathlib import Path
from PIL import Image
for ppm in sorted(Path(sys.argv[1]).glob("*.ppm")):
    Image.open(ppm).save(ppm.with_suffix(".png"))
    ppm.unlink()
PY
