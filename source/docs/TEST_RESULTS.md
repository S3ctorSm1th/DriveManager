# Test results

Run November 28, 2026 on Debian 13 x86-64. Host storage used GNU C/C++ 14.2. Native cross-compilation used Clang/LLD 19.1.7, the pinned PS5 Payload SDK v0.42 and the source-rebuilt companion runtime. Desktop tests used Chromium 156 and Python Playwright.

| Check | Observed result |
| --- | --- |
| Portable storage/artwork suite | 27 checks passed including the optional 5 GiB stream. |
| Sanitized host suite | 25 checks passed with AddressSanitizer and UndefinedBehaviorSanitizer enabled. |
| PS5 cross-compile and link | Passed. ELF64 x86-64, FreeBSD OS ABI, PS5 OS-specific type `0xFE10`. |
| FSELF and companion runtime inspection | Both passed the upstream structural integrity inspection. Independent runtime rebuilds matched the pinned SHA-256. |
| Standalone offline preview | Six browser scenarios passed. No uncaught JavaScript errors or outbound requests. |
| Preview views | Dashboard, focus navigation, sample batch queue and cancel, library search and view switching, local metadata and PNG, history, analytics and viewport overflow checks passed. |
| Screenshots | Four observed desktop captures at 1440×900, stored under `docs/screenshots/`. |
| PS5 12.70 / Relapse runtime, DualSense, physical USB, Windows/WSL | Pending hardware or environment access. |

The regular host suite verifies a nonzero 12 MiB file byte for byte. The large variant creates a 5 GiB sparse source and streams a full 5 GiB destination through the same copy and progress code. It checks 64-bit byte totals and reads all destination bytes for comparison. Synthetic host fixtures cover traversal, symlinks, malformed data, oversized listings, cancel cleanup and concurrent creation of the final destination name. The host measurements come from a Linux filesystem.

The managed browser blocks direct file URL navigation. The test executed the bundled HTML in an offline context and a separate visible Chromium session loaded the bundle through loopback HTTP. Real console transfers and physical controllers require separate validation.

## Native interface rebuild

Run November 28, 2026 in a Linux workspace with Clang 18 and GCC 13. No console was available.

| Check | Observed result |
| --- | --- |
| Portable storage/artwork suite | 30 checks passed, including 5 new copy-check cases (match, changed byte, size mismatch, cancel, missing copy). 32 with the 5 GiB stream. |
| Sanitized host suite | 30 checks passed with AddressSanitizer and UndefinedBehaviorSanitizer. |
| Host render of the real native UI | `scripts/render-host.sh` compiled `main.cpp` and the renderer unchanged except for fixture paths. It drove every tab, the copy dialog, search, settings, a real 1.5 GB copy with and without the copy check, and the free-space block. Three walkthroughs also ran under AddressSanitizer and UBSan without reports. |
| PS5 cross-compile and link | Passed with the pinned SDK. The new title imports the same runtime symbols as 0.1.0 minus `sincos`. The same 20 third-party warnings (stb_image, cJSON) appear in both builds. |
| FSELF and companion runtime inspection | Passed. Artifacts and `artifacts/SHA256SUMS` were regenerated. |
| PS5 hardware, DualSense, physical USB | Pending. |

## Reproduction

```sh
./scripts/test-host.sh
DRIVE_TEST_LARGE=1 ./scripts/test-host.sh
SANITIZE=1 ./scripts/test-host.sh
./scripts/build-native.sh
python3 scripts/build-preview.py DriveManager-Preview.html
python3 tests/preview_test.py DriveManager-Preview.html --screenshots docs/screenshots
scripts/render-host.sh tests/render-walkthrough.txt docs/screenshots/native
SANITIZE=1 scripts/render-host.sh tests/render-walkthrough.txt /tmp/native-frames
```

The optional large suite needs at least 5 GiB of available local temporary storage. The fixture is removed on successful exit. Exact tool output is included under `docs/test-logs/`.
