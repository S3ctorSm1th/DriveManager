````markdown
# DriveManager for PS5

DriveManager is a standalone, controller-driven file browser and package installer for homebrew-enabled PS5 consoles. Its native, read-only NTFS driver lets you browse a USB drive, select a `.pkg`, and stream it directly to the PS5 system installer. DriveManager handles browsing and streaming within its own interface, with no companion app required.

**Version 0.1.1** · **Title ID `PPSA98847`** · **Native PS5 debug package**

**Release status:** The native build, package integrity checks, and host tests passed. End-to-end installation from a physical NTFS drive is pending PS5 hardware testing.

## Install a package from NTFS

1. Install `DriveManager-PS5-0.1.1-NTFS-PPSA98847.pkg` using the package installer on a PS5 configured to accept native debug packages.
2. Connect an NTFS USB drive containing a homebrew `.pkg` and launch DriveManager.
3. Use **L1/R1** to switch to **Files**. Select **NTFS drives**, open the partition, and browse to the package.
4. Press **Cross** on the `.pkg` and confirm **Add to Queue**.
5. Switch to **Queue** and press **Cross** to start. Keep DriveManager open and the USB drive connected while the console reads the package.

**Sent to PS5 installer** means the system accepted the request. Check installation progress on the console. Once installation finishes, launch the installed title to verify the full workflow.

## Interface and controls

DriveManager has five main tabs and a **Settings** screen behind the gear icon. Use **L1/R1** to move between screens. Controller hints along the bottom show which actions are available for the current selection.

| Screen | Features |
| --- | --- |
| **Home** | Browse a row of titles against the selected game's artwork. Review recent copy activity and see how much destination space a file copy would leave. |
| **Library** | Switch between grid and list views, filter titles, and sort by name or size. The details panel shows artwork, title ID, version, and required firmware when the source provides them. |
| **Files** | Browse drives, partitions, and folders. Select a package on NTFS to queue an install, or select a file on a supported system-mounted volume to queue a copy to `/download0/DriveManager`. |
| **Queue** | Start jobs, reorder waiting items, and remove items before they run. Active copies show the source, destination, bytes transferred, speed, and estimated time remaining. Install jobs report submission or an installer error. |
| **Storage** | View capacity and free space where available. Inspect the largest titles and see how drive usage is divided among packages in the current folder, other files in that folder, and the rest of the drive. |
| **Settings** | Choose the default sort order and library view, enable byte-for-byte copy verification, or reserve free space for future use. Settings apply for the current session. |

## Copy and storage behavior

- **Check copies** reopens the original and destination files after a copy and compares them byte for byte.
- **Keep free space** supports Off, 10, 25, 50, or 100 GB. DriveManager blocks a copy that would take the destination below the selected reserve. The PS5 system installer manages space for package installations.
- **NTFS access is read-only.** The selected package stays on the USB drive while DriveManager streams it to the installer.
- **Folder totals cover one level.** Files inside subfolders are excluded from the current folder's package and file totals.
- **Artwork loads for the selected title.** Other tiles display initials. Loading new artwork can wait until an active copy finishes.

## Verification

| Check | Result for 0.1.1 |
| --- | --- |
| Native PS5 build | Passed compilation and linking. The build tools validated `eboot.bin` and `libc.prx`. |
| Debug package | Passed with zero verification errors, including comparison against the rebuilt title folder. |
| Host storage and copy tests | All 30 passed. |
| Host package streaming | Passed simulated installer submission, HTTP HEAD requests, byte ranges beyond 4 GiB, suffix ranges, invalid-range handling, and rejection of a changed source file. |
| PS5 hardware | Pending console launch, controller input, discovery of a physical NTFS drive, package installation, and launch of the installed title. |

**SHA-256** for `DriveManager-PS5-0.1.1-NTFS-PPSA98847.pkg`

```text
044a2592dfc56f0c6bb8efe480467addd30901ceb20a7aecc464b93b0ae484de
```

When reporting a hardware test, include the PS5 firmware, DriveManager version, drive and partition details, the last successful step, and any exact error code. Indicate whether the failure occurred while discovering the drive, browsing files, submitting the package, completing installation, or launching the installed title.

## Build from source

The source code is in [`source/`](source/). To make an installable package, see `source/docs/BUILD_AND_INSTALL.md` and `source/scripts/build-pkg.sh`.

From the DriveManager source root on Linux or Ubuntu under WSL2, run:

```bash
bash scripts/build-ntfs-release.sh
```

The script checks the toolchain, runs the host tests, and builds the native title. It writes the title folder, ELF, and build log under `artifacts/ntfs-build/`. The first build downloads dependencies. The build environment needs Clang, LLVM, LLD, GNU Make, Autotools, Git, patch, wget, unzip, and Python 3.

To create and verify the debug package with MkPFS.CSharp 2.5.0, run:

```bash
mkpfs pack fpkg artifacts/ntfs-build/PPSA98847 DriveManager-PS5-0.1.1-NTFS-PPSA98847.pkg --verify
```

## License and acknowledgments

DriveManager project code is licensed under **GPL-3.0-or-later**. Third-party components retain their respective licenses.

- The native title uses the [PS5 Native App Boilerplate](https://github.com/drakmor/ps5-native-app-boilerplate) and the [public PS5 Payload SDK](https://github.com/ps5-payload-dev/sdk).
- NTFS reading uses [NTFS-3G](https://github.com/tuxera/ntfs-3g). DriveManager's read-only device adapter is adapted from [PS5 Web File Manager v1.15](https://github.com/owendswang/ps5-web-file-manager/tree/v1.15), which also provided the reference for the PS5 installer interface.
- The release package was built and verified with [MkPFS.CSharp](https://github.com/danthespal/MkPFS.CSharp).
```
