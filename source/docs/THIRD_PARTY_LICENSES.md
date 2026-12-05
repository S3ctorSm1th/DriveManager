# Third-party licenses and asset sources

| Component | Release use and license |
| --- | --- |
| NTFS-3G | DriveManager links libntfs-3g using the upstream revision pinned by PS5 Web File Manager v1.15. GPL-2.0-or-later, used under GPL-3.0-or-later. [Source](https://github.com/tuxera/ntfs-3g) |
| PS5 Web File Manager v1.15 | The native read-only device adapter is adapted from owendswang's NTFS adapter. The installer uses the upstream AppInstUtil ABI. GPL-3.0-or-later. [Tagged source](https://github.com/owendswang/ps5-web-file-manager/tree/v1.15) |
| PS5 Native App Boilerplate | Adapted renderer and native build tools at commit `470695e0c557f99ff2df0e36e4df713c5e636526`, Copyright © 2026 BlackBearReloaded. GPL-3.0-or-later. Upstream notice included at `native/UPSTREAM_NOTICE.md`. Upstream sample artwork and audio are absent. [Source](https://github.com/drakmor/ps5-native-app-boilerplate/tree/470695e0c557f99ff2df0e36e4df713c5e636526) |
| Public PS5 Payload SDK v0.42 | Host build download pinned by digest. It provides target headers, link stubs and tooling. SDK repository GPL-3.0 with per-component licenses. LLVM libc++ headers are Apache-2.0 WITH LLVM-exception. The SDK archive and Sony SDK binaries are absent. [SDK release](https://github.com/ps5-payload-dev/sdk/releases/tag/v0.42) |
| zlib 1.3.2 | Host build-tool dependency fetched from verified sources, zlib license. [zlib notice](https://zlib.net/zlib_license.html) |
| cJSON 1.7.19 | Native sidecar parsing. MIT, copyright Dave Gamble and contributors. [Local license](cJSON-LICENSE.txt) · [Source tag](https://github.com/DaveGamble/cJSON/tree/v1.7.19) |
| stb_image 2.30 | Native bounded PNG decoder. MIT license option, copyright Sean Barrett. Full license at the end of `native/src/stb_image.h`. [Source](https://github.com/nothings/stb/blob/f0569113c93ad095470c54bf34a17b36646bbbb5/stb_image.h) |
| Barlow and IBM Plex Mono | Local fonts in the desktop preview, SIL Open Font License 1.1. [Barlow terms](Barlow-OFL.txt) · [Plex terms](IBM-Plex-Mono-OFL.txt) |
| Sample artwork | Generated for this project with OpenAI image generation. Aster Veil, Ochre Signal and North Arc are fictional preview samples. The native fallback contains a downscaled Aster Veil scene. The DriveManager icon was drawn for this project. These assets contain no shipped commercial game art. |

The project license is GPL-3.0-or-later for project-owned source. The console, PlayStation and DualSense names identify the target platform.
