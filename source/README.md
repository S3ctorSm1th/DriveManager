# DriveManager PS5

DriveManager is an offline storage browser and file-copy utility under development for the original PlayStation 5 Disc Edition. Version 0.1.0 includes C++20 source, a cross-compiled PS5 development title, and a separate interactive desktop preview.

**This build has not run on PS5 hardware.** The included PS5 title folder passed host-side container checks. Compatibility with the requested PS5 firmware 12.70 and Relapse environment, including the 8 TB NTFS drive, remains unverified. The project has no package installer, DRM handling, jailbreak code, or raw USB write path.

## Open the desktop preview

Open `DriveManager-Preview.html` in a desktop Chromium-based browser. On a managed browser that blocks local-file URLs, serve the project locally with `python3 -m http.server 3000` and open the HTML from that server. The bundled preview uses local assets and requires no internet access. The initial library, drive capacities, and accelerated transfer sequence are sample data. **Settings → Open local folder** reads real file names, sizes, supported sidecar metadata and PNG artwork from a folder you choose.

Use a browser-supported controller or arrow keys. Enter confirms, Escape goes back, Page Up and Page Down switch views, and Space selects an eligible game in the sample library. Standard gamepad navigation also supports D-pad, left stick, Cross, Circle, Square, and L1/R1. See [design and input](docs/DESIGN_SYSTEM.md).

## Build and test

Windows developers can build the PS5 target inside WSL2. Run the build from a Linux filesystem path inside WSL. The native build downloads and checksum-verifies the pinned public SDK and build dependencies on the first run.

```sh
./scripts/build-native.sh
./scripts/test-host.sh
SANITIZE=1 ./scripts/test-host.sh
python3 scripts/build-preview.py DriveManager-Preview.html
scripts/render-host.sh <script> <output-dir>   # renders the real native UI on Linux
```

The native interface was rebuilt after 0.1.0; see the [native captures](docs/screenshots/native/) and the [changelog](CHANGELOG.md). The desktop preview still shows the original layout.

See [build and installation](docs/BUILD_AND_INSTALL.md) for prerequisites, the output layout and how to verify the development artifact. See [test results](docs/TEST_RESULTS.md) for what actually ran.

## Project directory

| Path | Contents |
| --- | --- |
| `native/src/` | VideoOut renderer, controller adapter, storage and copy library, metadata, artwork, and application views |
| `native/tooling/`, `native/tools/` | Pinned-origin native app build and container validation |
| `preview/` | Offline desktop review interface and local sample assets |
| `scripts/`, `tests/` | Build entry points and host and browser tests |
| `docs/` | Firmware evidence, design, screenshots, limitations, and licenses |
| `artifacts/` | Development title and standalone desktop preview in the release archive |

[Feature checklist](docs/FEATURES.md) · [Firmware compatibility](docs/FIRMWARE_COMPATIBILITY.md) · [Known issues](docs/KNOWN_ISSUES.md) · [Third-party notices](docs/THIRD_PARTY_LICENSES.md) · [Technical review](CLAUDE_REVIEW.md) · [Changelog](CHANGELOG.md)
