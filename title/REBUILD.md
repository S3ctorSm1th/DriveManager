# Rebuilding the DriveManager package

`PPSA98847/` is the title folder extracted from `DriveManager-PS5-0.1.1-NTFS-PPSA98847.pkg`. Before the changes below, its `param.json` and icon were byte-for-byte identical to the copies inside that package.

## Changes from 0.1.1

Only the metadata changed. `eboot.bin`, `libc.prx` and every other file are untouched.

| File | Field | Before | After |
| --- | --- | --- | --- |
| `sce_sys/param.json` | `contentVersion` | `00.101.000` | `01.000.000` |
| `sce_sys/param.json` | `requiredSystemSoftwareVersion` | `0x0000000000000000` | `0x0100000000000000` (1.00, still allows every firmware including 12.70) |
| `sce_sys/param.json` | `sdkVersion` | `0x0000000000000000` | `0x0100000000000000` |
| `sce_sys/pfs-version.dat` | text | `00.101.000` | `01.000.000` |

## Pack it

From this `title` folder, with MkPFS.CSharp 2.5.0:

```bash
mkpfs pack fpkg PPSA98847 DriveManager-PS5-0.1.2-PPSA98847.pkg --verify
```

The verify step must report zero errors. `keystone`, `imagedigs.dat` and the `playgo-*` files were produced by the previous pack; if `--verify` complains about a digest mismatch, that is the reason.

## Open question

`eboot.bin` starts with the PS4 SELF magic `4F 15 3D 1D`, while `sce_module/libc.prx` starts with the PS5 SELF magic `54 14 F5 EE`. The ELF inside `eboot.bin` is a valid PS5-style executable (type `0xFE10`, with a process-param segment). It has not been confirmed whether every PS5 loader accepts a native title whose eboot carries the PS4 magic. If the rebuilt package installs but will not start, re-sign `eboot.bin` with a PS5 fake-signing tool first.
