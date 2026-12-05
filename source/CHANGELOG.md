# Changelog

## 0.2.3 · new title ID

- **Title ID is now `PPSA98848`** (was `PPSA98847`). Earlier `.pkg` builds registered `PPSA98847` on consoles as an installed app; a loader that finds that ID already registered may launch or keep the old, non-starting copy. The upstream example's troubleshooting guide asks for a title ID not registered by another application. Remove any old `PPSA98847` copy and its home-screen entry.
- **New download: `.ffpfsc` image.** The upstream example publishes only this format. It is an exFAT image (packed with MkPFS) with `eboot.bin` and `sce_sys/param.json` at its root, so it does not depend on how a USB drive stores file permissions.
- **`eboot.bin` is now executable** in the build output and the folder zip. Earlier folder zips stored it as `rw-r--r--`; a loader that honours file permissions cannot run it.

## 0.2.2 · fewer start-up requirements

- **The app no longer needs two system libraries to start.** 0.1.1 to 0.2.1 linked `libSceAppInstUtil` (the system package installer) and `libkernel_sys` directly, so both had to load before the app could run. The native example this app is built on is reported to start on 12.70 without either. Refusing either one gives "Can't start the game or app".
  - The installer is now looked up when an install or uninstall starts (`native/src/syslib.cpp`). If the console refuses it, that action fails with an error and the rest of the app still works.
  - Folder listing, copy and delete now use plain path calls from `libkernel` instead of `openat`/`fstatat`/`unlinkat`/`linkat`. Drive sizes come from `statfs`, which is looked up at run time; without it, drives show no size.
  - `scripts/check-imports.py` now also fails the build if `libkernel_sys` or `libSceAppInstUtil` become start-up requirements again.
- `param.json`: `sdkVersion` and `requiredSystemSoftwareVersion` are 0, as in the validated example. Version 01.002.002.

## 0.2.1 · missing C library functions

- **Start-up fix, part 1.** The app called C library functions that the bundled `sce_module/libc.prx` does not provide: `opendir`/`readdir`/`closedir`, `strcasestr`, `random`/`srandom`, `gmtime_r`, `inet_pton`/`inet_ntop` and the `stdout`/`stderr` streams. The console refuses to start a title with an import it cannot resolve. These are now built into `eboot.bin` (`native/src/ps5_runtime.c`) or replaced.
- **Build check.** `scripts/check-imports.py` runs after every native build and fails it if `eboot.bin` imports a libc function the bundled runtime does not export, so this cannot slip back in.
- Version 01.002.001.

## 0.2.0 · features, part 3

- **Apps tab.** Lists installed PS5 and PS4 apps from `/user/app` with name, title ID, version and installed size.
- **Save backup and restore.** Cross copies a title's save folders for every user to `DriveManager/saves` on the first USB drive (or `/download0/DriveManager/saves`). Square restores the latest backup after a confirmation. Backups are plain copies: they restore on the same console and account.
- **Uninstall.** Triangle removes an app through the system installer after a confirmation. Save data is kept.
- **Phone upload page.** Settings → Phone upload page serves a page on port 8090. Payloads sent from a phone or PC browser appear on the Payloads tab at once; packages land in `/download0/DriveManager/packages`, ready to install from Files.

## 0.2.0 · features, part 2

- **Payloads tab.** A catalogue of 26 well-known PS5 payload projects (loaders, homebrew enablers, network servers, developer tools and payload mirrors), each with its GitHub releases page, a short description and whether a copy is already on one of your drives.
- **Send payloads.** Payload files (`.elf`, `.bin`, `.self`) in a `payloads` folder or at the top of any USB drive, or in `/download0/DriveManager/payloads`, are listed as Ready. Cross sends one to the loader; Square switches between port 9021 (elfldr), 9027 (etaHEN) and 9020.
- **Add your own repos.** Triangle on Payloads adds a GitHub `owner/name` (a full github.com link also works). They are kept in `/download0/DriveManager/repos.txt`; Cross removes one.
- **FTP server.** Settings → FTP server starts a server on port 2121 and shows its `ftp://` address. It supports listing, download with resume, upload, rename, delete and new folders, and stays read-only on NTFS drives.
- The app cannot download from GitHub by itself yet: that needs HTTPS, which this build does not include. Get payloads on a phone or PC, then copy them over by USB or FTP.

## 0.2.0 · features, part 1

- **Install from any drive.** `.pkg` files on exFAT and FAT32 USB drives install through the same loopback stream as NTFS drives. The install dialog can copy the package instead (Square).
- **Package details before installing.** Home, Library and Files read the package's own `param.json` (PS5) or `param.sfo` (PS4): title, title ID, version, required firmware, content ID and icon.
- **Batch install.** Files → Triangle → "Install all N packages here" queues every package in the folder.
- **File actions.** Files → Triangle: rename, delete (with confirmation) and new folder on writable drives. NTFS and the app's own files stay read-only.
- **Disk space analyzer.** Storage shows a usage ring for every drive. Cross analyzes the selected drive: a ring chart by type (games, packages, video, images, audio, archives, other, system), a block map of the biggest folders and the ten largest files. Circle stops a scan; the app stays usable meanwhile.
- **Settings are kept** in `/download0/DriveManager/settings.txt`.
- **Activity log** in `/download0/DriveManager/log.txt` (installs, copies, file actions, scans). It can be turned off in Settings.

## 0.1.2 · package build

- Added `scripts/build-pkg.sh`, which packs the built title folder into an installable `.pkg` with MkPFS.CSharp and checks the package metadata first.
- `param.json`: `contentVersion` is now `01.000.000`, and `requiredSystemSoftwareVersion` and `sdkVersion` are `0x0100000000000000` instead of zero.
- The on-screen build label reads 0.1.2.

## Unreleased · native interface rebuild

- Rebuilt the native PS5 interface around the approved console layout: L1/R1 tabs for Home, Library, Files, Queue and Storage, plus Settings behind the gear.
- Home shows the selected title's artwork full screen with a fade, its metadata, a "fits on console storage" check, a space-after-copy bar, a title row and recent copies. Recent copies replace the old Install History page.
- Queue shows the source-to-console route, measured speed, ETA and elapsed time, the copy list, and console space after the rest of the queue. Storage splits each drive's used space into packages and other files in the scanned folder plus the rest of the drive, and lists the biggest packages.
- Added working settings: check copies after finishing (byte-for-byte re-read, new `verify_copy`), keep free space (Off/10/25/50/100 GB, blocks queueing and starting copies), sort order and library view. Settings last for the session.
- Fixed the bitmap font so lowercase letters and common punctuation draw (they previously drew as dots) and missing glyphs draw as a box.
- Fixed artwork drawing into the tiled framebuffer, which scrambled every cover and background.
- Home moves to the first detected USB drive at startup instead of the app's own package folder.
- Added `scripts/render-host.sh`, which runs the real native UI on Linux against fixture drives and saves frames, and native captures under `docs/screenshots/native/`.

## 0.1.0 · November 28, 2026

- Cross-compiled the first PS5 development title using the pinned public SDK and inspected the resulting application and runtime containers.
- Added controller-driven storage views, game and file browsing, local sidecar metadata and PNG artwork, and a file-copy queue with measured throughput and session history.
- Added the standalone desktop preview with seven sections, sample storage and transfer scenarios, and permission-scoped local folder review.
- Added reproducible host and browser tests, UI captures, and a firmware evidence report.
