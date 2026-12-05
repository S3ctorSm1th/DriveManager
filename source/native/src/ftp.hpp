// SPDX-License-Identifier: GPL-3.0-or-later
// A small FTP server (passive mode only) so a PC or phone can browse the console's drives,
// upload payloads and packages, and download files. No login: any user name and password.
#pragma once
#include <cstddef>

namespace drive {
// root is prefixed to every FTP path; "" serves the console's whole file system.
// Returns 0 or an errno value. Calling it again while running changes nothing.
int ftp_start(unsigned port, const char *root = "") noexcept;
void ftp_stop() noexcept;
bool ftp_running() noexcept;
unsigned ftp_port() noexcept;
unsigned ftp_clients() noexcept;
// The console's LAN address for showing "ftp://<address>:<port>", or false if none.
bool local_address(char *out, std::size_t size) noexcept;
}
