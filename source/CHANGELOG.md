# Changelog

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
