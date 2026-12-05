# DriveManager PS5: "Can't start the game or app" investigation handoff

This document summarises an investigation into why the DriveManager homebrew app installs but will not start on a jailbroken PS5 on firmware 12.70. It is meant to let another assistant or developer continue without repeating work.

## Current status

- **Symptom:** the app appears on the home screen (ShadowMountPlus registers it), but launching it shows "Can't start the game or app".
- **Latest error code:** `CE-107750-0`. It was reported after the `.ffpfsc` image (0.2.3) was placed in `homebrew/` on an exFAT USB drive.
- **No version has ever started on the console.** That includes the original 0.1.1 by the project author and every rebuild (0.2.0 to 0.2.3).
- **Pending, not yet tried by the user:** copy the 0.2.3 folder to `/data/homebrew/PPSA98848/` over FTP and set every file to permission 777. This is the step most likely to fix the error (see "Leading hypothesis").

## Environment

- **Console:** PS5, firmware 12.70, jailbroken. The chain is exploit → elfldr (port 9021) → kstuff-lite → ShadowMountPlus.
  - The exact kstuff-lite and ShadowMountPlus versions are not yet known: ask the user.
  - It is not yet known whether any other ShadowMountPlus homebrew launches on this console: ask the user.
- **Repository:** https://github.com/S3ctorSm1th/DriveManager. Work is on branch `claude/eager-noether-s40z25`, draft PR https://github.com/S3ctorSm1th/DriveManager/pull/1. Source is under `source/`.
- **Build:**
  - `source/scripts/build-ntfs-release.sh` runs the host tests, the native build and the import check.
  - It uses the ps5-payload-dev SDK v0.42 with clang-18, plus the custom FSELF and runtime tooling from the upstream boilerplate.
  - Output goes to `source/artifacts/ntfs-build/PPSA98848/`.
- **Upstream base:** drakmor/ps5-native-app-boilerplate (commit `470695e`, GPL-3.0). Its author reports the boilerplate's Hello World launching on 12.70 through ShadowMountPlus, deployed to `/data/homebrew/<TITLE_ID>/` by FTP. Upstream releases publish only `.ffpfsc` images.
- **App type:** native PS5 home-screen app.
  - The eboot is an FSELF of ELF type 0xFE10 with a bundled clean-room `sce_module/libc.prx`.
  - It draws with VideoOut (1920×1080 CPU framebuffer) and reads the controller with ScePad.

## Timeline of attempts

| Version | What changed | Delivery tried | Result |
|---|---|---|---|
| 0.1.1 (original author) | none | pkg | installs, won't start |
| 0.2.0 | new features | fpkg via MkPFS.CSharp 2.5.0; folder zip for ShadowMountPlus | installs, won't start |
| 0.2.1 | supplied libc functions missing from the bundled `libc.prx` | folder via ShadowMountPlus (USB) | "Can't start the game or app" |
| 0.2.2 | removed the `libSceAppInstUtil` and `libkernel_sys` start-up dependencies; `param.json` version fields set to 0 | folder via ShadowMountPlus (USB) | "Can't start the game or app" |
| 0.2.3 | new title ID `PPSA98848`; `eboot.bin` marked executable; `.ffpfsc` image | `.ffpfsc` in USB `homebrew/` | **CE-107750-0** |

### 1. Missing libc exports (fixed in 0.2.1)

- The bundled `libc.prx` exports a fixed list of symbols: `source/native/tooling/native/runtime/api-surface.txt`, 2,566 NIDs.
- The original 0.1.1 eboot imported 7 libc symbols that list does not contain: `readdir`, `fdopendir`, `closedir`, `random`, `srandom`, `__stdoutp` and `__stderrp`. The 0.2.0 rebuild added more.
- Both versions ship a byte-identical `libc.prx` (SHA-256 `e6ff45d1…`).
- **Fix:**
  - The missing functions are implemented in `source/native/src/ps5_runtime.c` (getdents-based `opendir`/`readdir`, `strcasestr`, xorshift `random`, stub stream pointers).
  - `app-symbols.map` keeps them local, because the converter refuses app exports.
  - `gmtime_r`, `inet_pton` and `inet_ntop` were replaced in the C++ code.
- **Guard:** `source/scripts/check-imports.py` fails the build on any libc import outside the list. It now reports 46 libc imports, all exported.
- **Result:** the app still did not start, so this was necessary but not sufficient, or not the cause.

### 2. Start-up library dependencies (fixed in 0.2.2)

- The upstream Hello World is linked only against libkernel, libSceSystemService and libSceVideoOut (plus libc). Its `libc.prx` itself imports only libkernel.
- DriveManager 0.1.1 to 0.2.1 were also linked against `libSceAppInstUtil.prx` (the system package installer) and `libkernel_sys.prx` (for `statfs`, `openat`, `fstatat`, `unlinkat` and `linkat`).
- **Fix:**
  - The installer calls and `statfs` are looked up at run time with `sceKernelLoadStartModule` and `sceKernelDlsym` (`source/native/src/syslib.cpp`).
  - The file code uses path-based libkernel calls instead.
  - `check-imports.py` now forbids both libraries as start-up dependencies.
- **Current start-up libraries:** libSceLibcInternal (served by the bundled `libc.prx`), libScePad, libSceSystemService, libSceUserService, libSceVideoOut and libkernel.
  - ScePad usage is documented in upstream's RECIPES.md.
  - libSceUserService is not used by upstream's Hello World and is not proven.
- **Also changed:** `param.json` `sdkVersion` and `requiredSystemSoftwareVersion` went from `0x0100000000000000` to `0x0000000000000000`, matching upstream.
- **Result:** still "Can't start the game or app" (no code captured at the time).

### 3. Title ID collision (changed in 0.2.3)

- The earlier `.pkg` installs registered `PPSA98847`. Upstream's troubleshooting guide asks for a title ID not registered by another app.
- The ID was changed to `PPSA98848` (`contentId` `UP9000-PPSA98848_00-DRIVEMANAGER0001`).

### 4. Execute permission (0.2.3, the leading hypothesis)

- Every folder zip before the fix stored `eboot.bin` as `rw-r--r--`.
- exFAT and FAT32 USB drives cannot store Unix permissions at all.
- The user then reported **CE-107750-0**. Other homebrew projects report this exact code for an `eboot.bin` without execute permission under kstuff and ShadowMountPlus. Their fix is to place the folder in `/data/homebrew/` and set the files to 0777 (or 0755):
  - https://github.com/BrinooTk/PS5X360/issues/5
  - https://github.com/MyLuxy/overdrive/issues/11 (the Overdrive maintainer now sets 0777 before ShadowMount picks the game up)
  - https://store.brewology.com/ps5/driftcheck/ (says to copy via FTP with mode 0777, or CE-107750-0 appears)
- **Changes in 0.2.3:**
  - The build now runs `chmod 755` on `eboot.bin` and `libc.prx`.
  - A `.ffpfsc` image was published (MkPFS.CSharp `pack folder --version PS5`, exFAT-wrapped).
- The CE-107750-0 came from that `.ffpfsc` on USB. The exFAT-wrapped image can't carry Unix permissions either, which may explain it.

## Leading hypothesis and next test

The app has probably never reached `main`. The console refuses to execute `eboot.bin` because the mounted copy has no execute permission. The next test:

1. Delete the DriveManager home-screen entry, and remove every DriveManager copy from USB `homebrew/` and `/data/homebrew/`.
2. Unzip `DriveManager-PS5-0.2.3-folder.zip` on a PC.
3. Upload `PPSA98848/` via FTP (port 2121) to `/data/homebrew/PPSA98848/`. It must end up as `/data/homebrew/PPSA98848/eboot.bin`.
4. In FileZilla, set permissions to 777 recursively on the folder.
5. Load kstuff-lite, then ShadowMountPlus, wait for the installed message, and launch.

If the error code changes, or the app starts and then crashes, the permission problem is solved and the remaining issue is in the app.

## Other open hypotheses, if 777 on `/data/homebrew` still gives CE-107750-0

1. **Console setup.** Test upstream's own Hello World release from https://github.com/drakmor/ps5-native-app-boilerplate/releases.
   - If Hello World also fails, the problem is the kstuff-lite or ShadowMountPlus version.
   - Get the exact versions from the user. The handoff guide the user supplied says kstuff-lite 1.05+ is needed, ShadowMountPlus needs 1.07+, and the 1.11 betas caused panics.
2. **libSceUserService / libScePad start-up linkage.**
   - Hello World does not link these. They are used for the controller (`sceUserServiceInitialize`, `sceUserServiceGetInitialUser`, `scePadInit`, `scePadOpen`, `scePadReadState`).
   - Could be lazy-loaded the same way as `syslib.cpp`.
3. **Image format.** Upstream also supports `.ffpkg` (UFS2, built with UFS2Tool), which can store Unix permissions. It was not built here because UFS2Tool is not available.
4. **Early exit or crash after start.**
   - Upstream warns never to return from `main` or call `exit`.
   - Check `source/native/src/main.cpp` for any early-return path, for example when VideoOut fails to open.
   - That would show a different error after launch.
5. **Large BSS / memory.** The eboot's RW segment has a memory size of about 1.4 MB (`0x1652e5`). That is likely fine but was not compared with upstream.

## Things verified on the build host

- The host tests pass, including with sanitizers (`SANITIZE=1 bash scripts/test-host.sh`).
- `check-imports.py` passes: 46 libc imports, all exported, and no forbidden start-up libraries.
- The FSELF and `libc.prx` build steps and constants (`module_sdk=0x02000009`, `companion_sdk=0x08050001`, `fself_magic=0x1D3D154F`) are identical to upstream.
- The tooling files are byte-identical to upstream except `app-symbols.map`, which adds local symbols.
- The MkPFS fpkg and `.ffpfsc` packs report 0 errors. The `.ffpfsc` was unpacked and every file matched the build.
- **Not verified:** anything on real hardware. Building upstream's Hello World here was blocked by the sandbox, so there is no side-by-side binary comparison.

## Downloads (0.2.3, commit `1eee391`)

- Folder zip, with `eboot.bin` at 755 inside the zip: https://github.com/S3ctorSm1th/DriveManager/raw/1eee3910dad8bd929b1f6865d81021c0339e5865/downloads/DriveManager-PS5-0.2.3-folder.zip
- `.ffpfsc` image: https://github.com/S3ctorSm1th/DriveManager/raw/1eee3910dad8bd929b1f6865d81021c0339e5865/downloads/DriveManager-PS5-0.2.3-PPSA98848.ffpfsc
- fpkg: https://github.com/S3ctorSm1th/DriveManager/raw/1eee3910dad8bd929b1f6865d81021c0339e5865/downloads/DriveManager-PS5-01.002.003-PPSA98848.pkg (fake pkgs install on 12.xx but are not expected to start)

## Key files

- `source/native/src/ps5_runtime.c`: the libc functions the bundled runtime lacks.
- `source/native/src/syslib.cpp`: run-time lookup of optional system functions.
- `source/native/src/package_install.cpp`: installer calls, now lazy.
- `source/native/src/storage.cpp`, `source/native/src/fileops.cpp`: path-based file code and the lazy `statfs`.
- `source/native/tooling/native/app-symbols.map`: keeps the supplied functions local.
- `source/scripts/check-imports.py`: the libc-export and forbidden-library check.
- `source/scripts/build-ntfs-release.sh`: the full build, including the chmod step.
- `source/native/sce_sys/param.json`: title metadata (`PPSA98848`, 01.002.003).
- `source/CHANGELOG.md`: per-version notes for 0.2.1 to 0.2.3.

## Questions still to ask the user

1. Did the FTP + 777 install into `/data/homebrew/PPSA98848/` work? If not, what is the new error code?
2. Which kstuff-lite and ShadowMountPlus versions, and which HEN, if any?
3. Does any other ShadowMountPlus homebrew launch on this console?
4. Does upstream's Hello World `.ffpfsc` launch?
