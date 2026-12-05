# DriveManager PS5 technical review

## Design and current state

The project delivers a native PS5 development artifact and an independently executable desktop preview. The native build uses a pinned community VideoOut renderer and app toolchain. The preview explores the higher-fidelity direction using original fictional artwork, local fonts and browser controls. Both use the same route vocabulary, color system and explicit distinction between copying files and installing titles.

## Architecture

- `native/src/main.cpp` owns controller-driven application state and the seven views. A pthread worker handles filesystem and image work. A mutex gates publication of snapshots, job changes and selected artwork. The VideoOut loop polls controller input and redraws dirty frames using two hardware buffers.
- `controller.cpp` adapts public SDK ScePad and user service imports. Public compatibility headers informed the button bits and state prefix. Its exact native runtime ABI still needs a console.
- `storage.cpp` owns path checks, directory listing, filesystem statistics, bounded metadata parsing and data movement. Only regular sources are copyable. A private, exclusive partial file is written, synced and linked into the final name atomically. The final link cannot overwrite an existing name. The parent directory is synced. Operation stages emit real observed byte counts.
- `artwork.cpp` bounds compressed file size and dimensions before the vendored PNG decode. It holds one decoded selection plus a fallback. `cJSON.c` parses bounded sidecars. App data and network access are independent.
- `preview/app.js` manages sample data and browser-granted local folder inspection. The sample transfer view visualizes a clearly labeled accelerated timeline. Browser settings never write to files or call installation APIs.
- `scripts/build-native.sh` drives the pinned community toolchain. `scripts/build-preview.py` embeds local CSS, JavaScript, fonts and artwork in one offline HTML file. Tests exercise the portable storage/artwork boundary and the actual preview document.

## Priorities for the next iteration

1. Test the shipped folder on a physical original Disc Edition console at firmware 12.70, with the exact supported loader and its version recorded. Inspect the VideoOut flip status, pad structure, user service, clean-room runtime symbols, filesystem API bindings, sandbox mounts and quota before declaring compatibility.
2. Use spare FAT32/exFAT media to establish mount names and permissions. Measure actual behavior on an empty or backed-up test NTFS disk before connecting the target 8 TB drive. Any future read-only driver needs a verified block source, geometry and partition handling. Keep format and erase operations outside the app.
3. Move mount probes, decode, and copy to independent bounded tasks once device behavior is known. Add cancellation to enumeration and explicit media identity tracking. Test reattachment, late cancellation and power-loss recovery on hardware. Keep the current no-overwrite finalization contract.
4. Add persistent, versioned copy records in private application storage. A review and recovery flow can expose stale partial files and let the user decide how to handle them. Consider a digest verification mode for valuable copies and destination quota checks.
5. Port television typography and artwork layout from the preview incrementally. Prioritize multilingual text, restored controller focus, decoupled rendering and decoding, DDS assets where verified, and actual frame-time measurement at 1080p before targeting 4K.
6. Investigate a documented, authorized package API only after base filesystem and UI validation. Preserve separate package-validation, copy, install, and completed-install states with truthful progress. Do not infer package eligibility or successful installation from a filename, header, or transfer result.
