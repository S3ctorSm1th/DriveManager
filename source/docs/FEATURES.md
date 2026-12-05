# Feature checklist

**Native built** means included in the compiled PS5 development title. Linux tests cover the storage library independently. Every PS5 runtime feature still needs hardware validation.

| Capability | Native built | Desktop preview and evidence |
| --- | --- | --- |
| Controller-first sections | Seven L1/R1 tabs plus Settings | Native screens rendered on the host with scripted controller input. Desktop preview keeps its seven sections. Physical controller pending. |
| Mounted storage detection and actual capacity | Path probes and 64-bit `statfs` | Sample drives clearly labeled. Browser local paths expose files and byte counts. |
| FAT32, exFAT, NTFS, 8 TB, GPT, MBR | OS-mounted paths only | Research documented. Specific disk formats and partition access pending on console. |
| Multi-drive browsing | Exposed USB mount paths, application resources and private data | Fixture folder navigation tested. |
| Directory search, sort and large entries | Prefix-independent substring search, name/size sort, bounded directory listing | Search, sort, navigation, 64-bit sizes and bounded listing verified across the host and preview suites. |
| File copy | App-private destination, real bytes, no overwrite, cancellation, session queue | Linux copy tests. The desktop sequence is a sample visualization. |
| Rename, delete, new folder | Files → Triangle on writable drives | Host tests cover rename, recursive delete without following links, and new folder. Drive eject unavailable. |
| Disk space analyzer | Storage: per-drive usage rings, type breakdown ring, biggest-folder map, largest files | Host tests cover totals, categories, ranking and cancel. |
| Package details | Title, ID, version, firmware, content ID and icon read from PS5 and PS4 packages | Host tests with synthetic PS5 and PS4 packages; checked against the real 0.1.1 package. |
| Persistent settings and log | `settings.txt` and `log.txt` in `/download0/DriveManager` | Host tests cover save, load, bad values and log append. |
| Folder game metadata | `param.json` with localized title, title ID, content version and required firmware field | Valid and malformed metadata tested. No SFO or proprietary embedded data parser. |
| PKG install | Streams .pkg files from NTFS, exFAT and FAT32 drives to the system installer; batch install per folder | Loopback stream tested on the host. Installation on hardware pending. |
| Local cover art and backgrounds | PNG with bounded decode, current selection cached in memory | Local PNG loading, offline artwork and fallback. PS5 DDS/embedded extraction pending. |
| Grid and list Game Library | Yes | Both views tested in Chromium. |
| Multi-selection | Individual native files can be queued | Sample batch selection and queueing tested. Native batch selection pending. |
| Real copy telemetry | Bytes, percentage, current and average speed, ETA estimate, elapsed, copy-check progress | Measurements from the C++ copy routine. Desktop sample timelines are simulated and labeled. |
| Queue | Start, cancel at chunk boundaries, move waiting items up, remove waiting items, per-job progress and aggregate remaining | Sample start, cancellation and record generation tested. |
| Installation and installation history | File copies only. Finished, canceled and failed copies show on Home and in Queue. No installation API. | No install controls or results are synthesized. |
| Storage analytics | Mounted capacity/free, used space split into packages and other files in the scanned folder plus the rest of the drive, biggest packages | Sample comparisons and local largest files. Recursive per-category totals and persistent throughput analytics pending. |
| Settings | Copy check, keep free space, sort order, library view (session only) | Copy check covered by host tests. |
| Safe external drive handling | Read-only storage browser. No formatting, erasure, external writes or raw USB actions. | Local import is read-only. |
| 1080p/4K | 1080p target compiled. Native 4K pending. | Browser layout checked at 390×844, 1920×1080 and 3840×2160. |
| Payload manager | Payloads tab: 26 built-in projects, repos you add (`repos.txt`), payload files found on USB drives and in `/download0/DriveManager/payloads`, sent to a loader on port 9021, 9027 or 9020 | Host tests cover repo parsing, finding payloads, catalogue matching and sending to a fake loader. Downloads from GitHub need HTTPS, which this build does not have. |
| FTP server | Port 2121, passive mode, any login, read-only on NTFS; toggle in Settings | Host test with Python's ftplib: list, download, resume, upload, rename, delete, folders, path escapes. |
| Installed apps | Apps tab: name, ID, version, size; uninstall through the system installer | Host test with a fixture `/user/app` and `/user/appmeta`. Uninstall untested on hardware. |
| Save backup and restore | Copies `savedata_prospero` and `savedata` folders per user; latest backup per title | Host tests cover backup, replacing a backup, restore and missing saves. Untested on hardware. |
| Phone upload page | Port 8090, payloads and packages, file name checks | Host test uploads, lists and rejects unsafe names. |
| Network use | Loopback only for installs and payloads. FTP listens on the local network only when turned on. | Embedded browser resources and zero network requests in tests. |
| Native development artifact | Built and inspected | Native ELF and development title folder included. |
| Installable PKG | `scripts/build-pkg.sh` packs the title with MkPFS.CSharp | Untested on hardware. The folder route through ShadowMountPlus is the tested one. |
