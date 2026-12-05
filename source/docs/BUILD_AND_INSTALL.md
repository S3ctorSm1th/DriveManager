# Build and installation

## Windows and WSL2

Run the scripts inside an Ubuntu or Debian WSL2 distribution. Use the distribution's package manager to install Git, make, Python 3, wget, curl, unzip, tar, coreutils, Clang and Clang++, LLVM tools, and lld. The base uses Clang 18. The release was built in Linux with Debian LLVM/Clang/lld 19.1.7 and GNU make. The compiler, archiver and linker must be discoverable in the WSL shell.

The pinned SDK's linker calls an LLVM config program to find `ld.lld`. Verify it resolves to the same available LLVM toolchain before building.

```sh
clang --version
ld.lld --version
llvm-config --bindir
./scripts/build-native.sh
```

If your distribution uses versioned names, put the corresponding LLVM bin directory on `PATH`, or set `PS5_CLANG` and `CXX` for the compiler executables. The linker still needs a discoverable LLVM config tool. The checksum-verified first build downloads PS5 Payload SDK v0.42 and zlib 1.3.2 into `native/.deps/`. Later builds reuse those caches. No Sony SDK credentials are required. Windows/WSL execution was not tested in this workspace.

## Build outputs

```text
native/dist/PPSA98847/
  eboot.bin
  sce_module/libc.prx
  sce_sys/icon0.png
  sce_sys/param.json
  assets/fallback.png
native/build/eboot.elf
```

The title identity `PPSA98847` is a development placeholder chosen for this build. Its availability on a console is unverified. The archive provides the development folder and ELF for inspection plus SHA-256 checksums. The loader-oriented plaintext FSELF container uses the community boilerplate format. Its validation is structural.

## Console installation status

A compatible, already configured homebrew title loader would need to import the **entire** `PPSA98847` folder as a development title. The artifact has not been imported or launched on a console. Follow the documentation of the loader you already use to determine whether it supports folder titles on your setup. The upstream readme describes the folder layout and the upstream test environment. The upstream result used ShadowMountPlus. Relapse by itself is not evidence that this application can be launched. [Upstream platform notes](https://github.com/drakmor/ps5-native-app-boilerplate/blob/470695e0c557f99ff2df0e36e4df713c5e636526/docs/PLATFORM_NOTES.md)

Loading the folder this way is the only route tested upstream (ShadowMountPlus on 6.02 and 12.70). An installable package can also be built; see below. Use the preview for UI review and the host tests for storage validation independently of console installation. The console test matrix is in [firmware compatibility](FIRMWARE_COMPATIBILITY.md).

## Desktop preview

The release archive contains a single offline HTML file. To reproduce it from source:

```sh
python3 scripts/build-preview.py DriveManager-Preview.html
```

The desktop review has zero runtime web dependencies. An HTTP server is optional for browsers that disallow file URLs. Browser tests use Python Playwright and Chromium and can be run against the single HTML artifact. A local fixture in the test script checks the folder import path.

## Installable package (untested route)

`scripts/build-pkg.sh` packs a built title folder into a PS5 debug package (`.pkg`) for the console's package installer. It needs [MkPFS.CSharp](https://github.com/danthespal/MkPFS.CSharp) 2.5.0 on `PATH` as `mkpfs`, or set `MKPFS` to its path.

```sh
./scripts/build-native.sh          # or build-ntfs-release.sh
./scripts/build-pkg.sh             # writes artifacts/DriveManager-PS5-<version>-PPSA98847.pkg
```

The script always packs the current `native/sce_sys/param.json`, so metadata fixes need no rebuild. It refuses a `contentVersion` starting with `00.` and zero `requiredSystemSoftwareVersion` or `sdkVersion` values. It also removes files the packer generates, so a folder extracted from an earlier package packs cleanly.

Installing the package needs a jailbroken console with fake-package support for its firmware. No package built this way has been installed or launched on hardware yet.

**Firmware 12.xx and 13.xx.** MkPFS.CSharp 2.5.0 documents that fake packages install on 11.61 and later but do not start with kstuff-lite; it gives 11.60 as the limit and expects it to rise with later kstuff releases. Some tools report fake packages starting on 13.60 with newer kstuff builds (kstuff-ng). On 12.70, if the installed app does not open, load the title folder through ShadowMountPlus instead: that route is the one tested upstream on 12.70.
