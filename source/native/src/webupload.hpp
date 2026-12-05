// SPDX-License-Identifier: GPL-3.0-or-later
// A small web page for sending payloads and packages from a phone or PC browser.
// Open http://<console address>:<port>/ on the same network. No login.
#pragma once

namespace drive {
// Uploads go to payload_folder or package_folder, which are created if missing.
// Returns 0 or an errno value. Calling it again while running changes nothing.
int web_start(unsigned port, const char *payload_folder, const char *package_folder) noexcept;
void web_stop() noexcept;
bool web_running() noexcept;
unsigned web_port() noexcept;
// Number of files received since the server started. The UI uses it to refresh lists.
unsigned web_received() noexcept;
}
