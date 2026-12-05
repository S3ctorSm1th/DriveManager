#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Packs a built DriveManager title folder into an installable PS5 debug package
# (.pkg) with MkPFS.CSharp, so it can go through the console's package installer
# instead of being loaded as a folder.
#
# Usage:
#   scripts/build-pkg.sh [title-folder] [output.pkg]
#
# title-folder defaults to native/dist/PPSA98847 (written by build-native.sh),
# then artifacts/ntfs-build/PPSA98847 (written by build-ntfs-release.sh).
# Set MKPFS to the MkPFS.CSharp command if it is not on PATH as "mkpfs",
# for example MKPFS=/mnt/c/Tools/MkPFS/mkpfs.exe under WSL.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
param="$root/native/sce_sys/param.json"

folder=${1:-}
if [[ -z $folder ]]; then
    for candidate in "$root/native/dist/PPSA98847" "$root/artifacts/ntfs-build/PPSA98847"; do
        [[ -f $candidate/eboot.bin ]] && { folder=$candidate; break; }
    done
fi
[[ -n $folder && -d $folder ]] || {
    echo "No built title folder found. Run scripts/build-native.sh first, or pass the folder." >&2
    exit 2
}

mkpfs=${MKPFS:-mkpfs}
command -v "$mkpfs" >/dev/null || {
    echo "MkPFS.CSharp was not found. Install it, or set MKPFS to its path." >&2
    exit 2
}

# Check the package metadata before packing. The installer reads these fields.
version=$(python3 - "$param" <<'PY'
import json, re, sys
p = json.load(open(sys.argv[1], encoding="utf-8"))
def need(ok, msg):
    if not ok:
        raise SystemExit("param.json: " + msg)
need(re.fullmatch(r"PPSA\d{5}", p.get("titleId", "")), "titleId must be PPSA plus five digits")
need(p["titleId"] in p.get("contentId", ""), "contentId must contain titleId")
need(re.fullmatch(r"\d{2}\.\d{3}\.\d{3}", p.get("contentVersion", "")), "contentVersion must be NN.NNN.NNN")
need(not p["contentVersion"].startswith("00."), "contentVersion must start at 01.000.000 or higher")
for key in ("requiredSystemSoftwareVersion", "sdkVersion"):
    need(re.fullmatch(r"0x[0-9A-Fa-f]{16}", p.get(key, "")), key + " must be 0x plus 16 hex digits")
    need(int(p[key], 16) != 0, key + " must not be zero")
print(p["contentVersion"])
PY
)
title_id=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["titleId"])' "$param")

for file in eboot.bin sce_module/libc.prx sce_sys/icon0.png; do
    [[ -f $folder/$file ]] || { echo "Title folder is missing $file" >&2; exit 2; }
done

# Stage a clean copy. Files the packer generates are removed, so a folder that was
# extracted from an earlier package packs the same way as a fresh build. The
# current source param.json is always used, so metadata fixes need no rebuild.
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
cp -a "$folder" "$stage/$title_id"
app="$stage/$title_id"
rm -f -- "$app/sce_sys/keystone" "$app/sce_sys/imagedigs.dat" "$app/sce_sys/pfs-version.dat" \
    "$app/sce_sys/playgo-chunk.dat" "$app/sce_sys/playgo-ficm.dat" \
    "$app/sce_sys/playgo-hash-table.dat" "$app/sce_sys/icon0.dds"
rm -rf -- "$app/sce_sys/about"
cp "$param" "$app/sce_sys/param.json"

out=${2:-$root/artifacts/DriveManager-PS5-$version-$title_id.pkg}
mkdir -p "$(dirname -- "$out")"
"$mkpfs" pack fpkg "$app" "$out" --verify
sha256sum "$out"
echo "Package ready: $out"
