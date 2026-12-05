// SPDX-License-Identifier: GPL-3.0-or-later
#include "analyzer.hpp"
#include "apps.hpp"
#include "artwork.hpp"
#include "controller.hpp"
#include "demo_renderer.hpp"
#include "fileops.hpp"
#include "ftp.hpp"
#include "package_info.hpp"
#include "payloads.hpp"
#include "prefs.hpp"
#include "storage.hpp"
#include "webupload.hpp"
#ifdef DM_NATIVE_NTFS
#include "ntfs.h"
#endif
#ifdef DM_PACKAGE_INSTALL
int submit_package(const char *path,const char *title);
int uninstall_app(const char *title_id);
constexpr bool can_install = true;
#else
constexpr bool can_install = false;
#endif

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace drive;
using ps5::demo::Canvas;
using ps5::demo::Color;
using ps5::demo::Scrim;

extern "C" int sceKernelUsleep(std::uint32_t);

// Host render tests relocate the console paths under a fixture folder.
#ifndef DM_VOLUME_ROOT
#define DM_VOLUME_ROOT ""
#endif
#ifndef DM_EXACT_USB_MOUNT
#define DM_EXACT_USB_MOUNT 1
#endif
constexpr const char *destination = DM_VOLUME_ROOT "/download0/DriveManager";
constexpr const char *settings_file = DM_VOLUME_ROOT "/download0/DriveManager/settings.txt";
constexpr const char *log_file = DM_VOLUME_ROOT "/download0/DriveManager/log.txt";
constexpr const char *repos_file = DM_VOLUME_ROOT "/download0/DriveManager/repos.txt";
constexpr const char *payload_folder = DM_VOLUME_ROOT "/download0/DriveManager/payloads";
constexpr unsigned ftp_default_port = 2121;
constexpr unsigned web_default_port = 8090; // 8080 is left free for websrv.
constexpr const char *package_folder = DM_VOLUME_ROOT "/download0/DriveManager/packages";
// elfldr listens on 9021. etaHEN runs its own loader on 9027 and the exploit loader uses 9020.
constexpr unsigned loader_ports[] = {9021, 9027, 9020};
constexpr unsigned loader_port_count = sizeof(loader_ports) / sizeof(*loader_ports);
constexpr const char *volumes[] = {
    DM_VOLUME_ROOT "/app0", DM_VOLUME_ROOT "/download0", DM_VOLUME_ROOT "/mnt/usb0",
    DM_VOLUME_ROOT "/mnt/usb1", DM_VOLUME_ROOT "/mnt/usb2", DM_VOLUME_ROOT "/mnt/usb3",
    DM_VOLUME_ROOT "/mnt/usb4", DM_VOLUME_ROOT "/mnt/usb5", DM_VOLUME_ROOT "/mnt/usb6",
    DM_VOLUME_ROOT "/mnt/usb7",
#ifdef DM_NATIVE_NTFS
    "/mnt",
#endif
};
constexpr unsigned volume_count = sizeof(volumes) / sizeof(*volumes);
constexpr unsigned destination_volume = 1; // /download0 holds the copy destination.
constexpr const char *tab_names[] = {"Home", "Library", "Files", "Queue", "Storage", "Payloads", "Apps"};
constexpr unsigned tab_count = sizeof(tab_names) / sizeof(*tab_names);
constexpr unsigned page_count = tab_count + 1; // The tabs plus Settings.
constexpr unsigned queue_limit = 20;
constexpr unsigned rows = 11;               // File and list rows per screen.
constexpr unsigned columns = 4, cards = 8;  // Library grid.
constexpr std::uint64_t gigabyte = 1000ULL * 1000 * 1000;
constexpr unsigned reserve_options[] = {0, 10, 25, 50, 100};
constexpr unsigned reserve_count = sizeof(reserve_options) / sizeof(*reserve_options);
constexpr unsigned setting_count = 8;

enum Page { home, library, files, queue_page, storage_page, payloads_page, apps_page, settings };

struct Job {
    char path[path_size];
    char name[name_size];
    char from[32];
    CopyReport report;
    double started, last_time, current, average, peak;
    std::uint64_t last_bytes;
    double samples[64];
    unsigned samples_count;
    bool verify, verified, install;
};

enum class Op { none, rename, remove, make_folder };

struct Model {
    Storage disks[volume_count];
    bool accessible[volume_count];
    Listing listing;
    Metadata metadata;
    PackageMeta package;        // Filled when the selection is a .pkg.
    Analysis analysis;          // Latest drive analysis (live while scanning).
    unsigned analysis_volume;
    bool analysis_cancel;
    unsigned op_done;           // Revision of the last finished file action.
    int op_error;
    Image artwork;
    Job jobs[queue_limit];
    unsigned job_count;
    unsigned scan_revision, selection_revision;
    std::uint64_t reserve_bytes;
    bool verify;
    bool copying, running, cancel, changed;
};

struct Work {
    char scan_path[path_size];
    char title_path[path_size];
    Order order;
    unsigned scan_revision, selection_revision;
    Op op;
    char op_folder[path_size];
    char op_from[name_size], op_to[name_size];
    unsigned op_revision;
};

pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
Model model{};
Work work{};

unsigned page = home;
unsigned cursor = 0;
unsigned current_volume = 0;
unsigned sort_mode = 0;
unsigned visible[entry_limit]{}, visible_count = 0;
char folder[path_size] = DM_VOLUME_ROOT "/app0";
char message[112]{};
char pending_path[path_size]{}, pending_name[name_size]{};
std::uint64_t pending_bytes = 0;
bool pending_install = false;
bool confirm = false;
bool menu = false, delete_confirm = false;
unsigned menu_cursor = 0;
enum class Typing { none, rename, make_folder, repo } typing = Typing::none;
char typed[name_size]{};
unsigned type_cursor = 0;
constexpr char name_alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -_.()";
constexpr unsigned name_alphabet_size = sizeof(name_alphabet) - 1;
constexpr char repo_alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/-_.";
constexpr unsigned repo_alphabet_size = sizeof(repo_alphabet) - 1;
const char *typing_alphabet() noexcept { return typing == Typing::repo ? repo_alphabet : name_alphabet; }
unsigned typing_alphabet_size() noexcept { return typing == Typing::repo ? repo_alphabet_size : name_alphabet_size; }

// Payload manager state. Rows list payload files found on drives, then the built-in
// catalogue, then repos the user added.
enum class RowKind { local, catalog, user };
struct PayloadRow { RowKind kind; unsigned index; };
constexpr unsigned local_limit = 48, user_repo_limit = 64;
LocalPayload local_payloads[local_limit];
unsigned local_count = 0;
char user_repos[user_repo_limit][repo_size];
unsigned user_repo_count = 0;
PayloadRow payload_rows[local_limit + 64 + user_repo_limit];
unsigned payload_row_count = 0;
unsigned loader_port_index = 0;
bool delete_repo = false;
bool ftp_enabled = false;
int ftp_error = 0;
bool web_enabled = false;
unsigned web_seen = 0;

// Installed apps, filled by a background thread because sizing big games takes a while.
constexpr unsigned app_limit = 128;
InstalledApp installed[app_limit];
unsigned installed_count = 0;
bool apps_scanning = false, apps_loaded = false;
char backup_root[path_size]{};
enum class AppConfirm { none, restore, uninstall } app_confirm = AppConfirm::none;
char ftp_address[48]{};
bool logging = true;
bool analyzer_running = false;
bool worker_ready = false;
bool pad_was_ready = false;
bool search = false;
bool grid = true;
unsigned search_cursor = 0;
unsigned setting_cursor = 0;
unsigned reserve_index = 0;
char query[24]{};
constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
Image fallback{};

// ---------------------------------------------------------------- palette
constexpr auto color(unsigned r, unsigned g, unsigned b) {
    return static_cast<Color>(0xff000000U | (b << 16) | (g << 8) | r);
}
constexpr auto bg = color(8,14,25);
constexpr auto surface = color(16,27,43);
constexpr auto raised = color(23,37,58);
constexpr auto track = color(26,38,56);
constexpr auto line = color(38,53,76);
constexpr auto edge = color(52,70,95);
constexpr auto slate = color(91,107,134);
constexpr auto white = color(240,245,255);
constexpr auto soft = color(201,212,230);
constexpr auto muted = color(163,178,203);
constexpr auto blue = color(66,135,255);
constexpr auto badge_blue = color(37,99,235);
constexpr auto light = color(159,203,255);
constexpr auto green = color(115,221,189);
constexpr auto amber = color(255,184,77);
constexpr auto red = color(255,128,128);

// ---------------------------------------------------------------- text and shapes
unsigned text_width(std::size_t length, unsigned scale) noexcept {
    return length ? static_cast<unsigned>(length) * 6 * scale - scale : 0;
}

// Draws text, shortening it with ".." when it would run past max_width pixels.
unsigned text(Canvas &canvas, unsigned x, unsigned y, const char *value, unsigned scale,
              Color tint, unsigned max_width = 1920) noexcept {
    const auto length = strnlen(value, 200);
    const unsigned fits = (max_width + scale) / (6 * scale);
    if (length <= fits) {
        canvas.text(x, y, std::string_view{value, length}, scale, tint);
        return text_width(length, scale);
    }
    if (fits < 3) return 0;
    char shortened[208];
    snprintf(shortened, sizeof(shortened), "%.*s..", static_cast<int>(fits - 2), value);
    canvas.text(x, y, std::string_view{shortened, fits}, scale, tint);
    return text_width(fits, scale);
}

void text_right(Canvas &canvas, unsigned right, unsigned y, const char *value, unsigned scale,
                Color tint) noexcept {
    const auto width = text_width(strnlen(value, 200), scale);
    text(canvas, right > width ? right - width : 0, y, value, scale, tint);
}

void rounded(Canvas &canvas, unsigned x, unsigned y, unsigned w, unsigned h, unsigned r,
             Color fill) noexcept {
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    if (!r) { canvas.rectangle(x, y, w, h, fill); return; }
    canvas.rectangle(x + r, y, w - 2 * r, h, fill);
    canvas.rectangle(x, y + r, w, h - 2 * r, fill);
    canvas.circle(x + r, y + r, r, fill);
    canvas.circle(x + w - r - 1, y + r, r, fill);
    canvas.circle(x + r, y + h - r - 1, r, fill);
    canvas.circle(x + w - r - 1, y + h - r - 1, r, fill);
}

void panel(Canvas &canvas, unsigned x, unsigned y, unsigned w, unsigned h, unsigned r,
           Color border, Color fill, unsigned thickness = 2) noexcept {
    rounded(canvas, x, y, w, h, r, border);
    rounded(canvas, x + thickness, y + thickness, w - 2 * thickness, h - 2 * thickness,
            r > thickness ? r - thickness : 0, fill);
}

// White focus ring with a dark gap, drawn behind a focused element.
void focus_ring(Canvas &canvas, unsigned x, unsigned y, unsigned w, unsigned h, unsigned r) noexcept {
    rounded(canvas, x - 9, y - 9, w + 18, h + 18, r + 9, white);
    rounded(canvas, x - 5, y - 5, w + 10, h + 10, r + 5, bg);
}

void bar(Canvas &canvas, unsigned x, unsigned y, unsigned w, unsigned h, double ratio,
         Color fill = blue, Color empty = track) noexcept {
    if (ratio < 0) ratio = 0;
    if (ratio > 1) ratio = 1;
    rounded(canvas, x, y, w, h, h / 2, empty);
    const auto filled = static_cast<unsigned>(w * ratio);
    if (filled) rounded(canvas, x, y, filled < h ? h : filled, h, h / 2, fill);
}

void swatch(Canvas &canvas, unsigned x, unsigned y, Color tint, const char *name, Color label = soft) noexcept {
    rounded(canvas, x, y + 1, 16, 16, 4, tint);
    text(canvas, x + 26, y + 2, name, 2, label);
}

enum class Glyph { cross, circle, square, triangle };

void pad_glyph(Canvas &canvas, unsigned cx, unsigned cy, Glyph glyph, Color ink, Color base) noexcept {
    canvas.circle(cx, cy, 15, ink);
    canvas.circle(cx, cy, 13, base);
    switch (glyph) {
    case Glyph::cross:
        for (int t = -5; t <= 5; ++t) {
            canvas.rectangle(cx + t - 1, cy + t - 1, 3, 3, ink);
            canvas.rectangle(cx + t - 1, cy - t - 1, 3, 3, ink);
        }
        break;
    case Glyph::circle:
        canvas.circle(cx, cy, 7, ink);
        canvas.circle(cx, cy, 5, base);
        break;
    case Glyph::square:
        canvas.rectangle(cx - 6, cy - 6, 13, 13, ink);
        canvas.rectangle(cx - 4, cy - 4, 9, 9, base);
        break;
    case Glyph::triangle:
        canvas.triangle(cx, cy - 8, 9, 15, ink);
        canvas.triangle(cx, cy - 3, 4, 7, base);
        break;
    }
}

// Rounded outline badge with small text, used for L1, R1 and d-pad hints.
unsigned key_badge(Canvas &canvas, unsigned x, unsigned y, const char *name, Color base) noexcept {
    const unsigned w = text_width(strlen(name), 2) + 22;
    panel(canvas, x, y, w, 34, 8, edge, base);
    text(canvas, x + 11, y + 10, name, 2, muted);
    return w;
}

void gear(Canvas &canvas, unsigned cx, unsigned cy, Color ink, Color base) noexcept {
    canvas.rectangle(cx - 3, cy - 14, 7, 28, ink);
    canvas.rectangle(cx - 14, cy - 3, 28, 7, ink);
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2)
            canvas.circle(cx + sx * 8, cy + sy * 8, 3, ink);
    canvas.circle(cx, cy, 10, ink);
    canvas.circle(cx, cy, 4, base);
}

void folder_icon(Canvas &canvas, unsigned x, unsigned y, Color ink, Color base) noexcept {
    rounded(canvas, x, y + 2, 12, 6, 2, ink);
    rounded(canvas, x, y + 6, 28, 20, 3, ink);
    rounded(canvas, x + 2, y + 8, 24, 16, 2, base);
}

void package_icon(Canvas &canvas, unsigned x, unsigned y, Color ink, Color base) noexcept {
    rounded(canvas, x + 1, y + 1, 26, 26, 4, ink);
    rounded(canvas, x + 3, y + 3, 22, 22, 3, base);
    canvas.rectangle(x + 3, y + 11, 22, 2, ink);
    canvas.rectangle(x + 13, y + 3, 2, 22, ink);
}

void file_icon(Canvas &canvas, unsigned x, unsigned y, Color ink, Color base) noexcept {
    canvas.rectangle(x + 4, y, 20, 28, ink);
    canvas.rectangle(x + 6, y + 2, 16, 24, base);
    canvas.rectangle(x + 9, y + 12, 10, 2, ink);
    canvas.rectangle(x + 9, y + 18, 10, 2, ink);
}

void check_icon(Canvas &canvas, unsigned x, unsigned y, Color ink) noexcept {
    for (unsigned t = 0; t < 6; ++t) canvas.rectangle(x + t, y + 8 + t, 3, 3, ink);
    for (unsigned t = 0; t < 11; ++t) canvas.rectangle(x + 5 + t, y + 13 - t, 3, 3, ink);
}

void cross_icon(Canvas &canvas, unsigned x, unsigned y, Color ink) noexcept {
    for (unsigned t = 0; t < 13; ++t) {
        canvas.rectangle(x + t, y + t, 3, 3, ink);
        canvas.rectangle(x + 12 - t, y + t, 3, 3, ink);
    }
}

// ---------------------------------------------------------------- formatting
void bytes(std::uint64_t value, char *out, std::size_t size) noexcept {
    constexpr const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    auto number = static_cast<double>(value);
    unsigned i = 0;
    while (number >= 1000 && i < 4) { number /= 1000; ++i; }
    snprintf(out, size, i && number < 100 ? "%.1f %s" : "%.0f %s", number, units[i]);
}

void clock_text(double seconds, char *out, std::size_t size) noexcept {
    if (seconds < 0) seconds = 0;
    const auto total = static_cast<unsigned>(seconds);
    snprintf(out, size, "%u:%02u", total / 60, total % 60);
}

void remaining_text(double seconds, char *out, std::size_t size) noexcept {
    if (seconds < 60) snprintf(out, size, "under a minute left");
    else if (seconds < 3600) snprintf(out, size, "about %u min left", static_cast<unsigned>(seconds / 60 + .5));
    else snprintf(out, size, "about %.1f h left", seconds / 3600);
}

// requiredSystemSoftwareVersion is hex such as 0x0750000000000000; show it as 7.50.
void firmware_text(const char *raw, char *out, std::size_t size) noexcept {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    if (strncasecmp(raw, "0x", 2) != 0 || strlen(raw) < 6 || !digit(raw[2]) || !digit(raw[3]) ||
        !digit(raw[4]) || !digit(raw[5])) {
        snprintf(out, size, "%s", raw);
        return;
    }
    const unsigned major = static_cast<unsigned>((raw[2] - '0') * 10 + (raw[3] - '0'));
    snprintf(out, size, "%u.%c%c", major, raw[4], raw[5]);
}

void volume_name(unsigned index, char *out, std::size_t size) noexcept {
#ifdef DM_NATIVE_NTFS
    if (index == volume_count-1) { snprintf(out, size, "NTFS drives"); return; }
#endif
    if (index == 0) snprintf(out, size, "App package");
    else if (index == destination_volume) snprintf(out, size, "Console storage");
    else snprintf(out, size, "USB drive %u", index - 1);
}

// Path below the current volume root, for display.
const char *relative_folder() noexcept {
    const auto root = strlen(volumes[current_volume]);
    return folder[root] ? folder + root : "/";
}

void display_name(const Entry &entry, bool use_metadata, char *out, std::size_t size) noexcept {
    if (use_metadata && model.metadata.title[0]) { snprintf(out, size, "%s", model.metadata.title); return; }
    const auto length = strlen(entry.name);
    if (entry.kind == Kind::pkg_candidate && length > 4)
        snprintf(out, size, "%.*s", static_cast<int>(length - 4), entry.name);
    else snprintf(out, size, "%s", entry.name);
}

void initials(const char *name, char *out) noexcept {
    unsigned n = 0;
    bool start = true;
    for (const char *p = name; *p && n < 2; ++p) {
        const char c = *p;
        const bool word = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (word && start) out[n++] = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
        start = !word;
    }
    out[n] = '\0';
}

double now() noexcept {
    timespec spec{};
    if (clock_gettime(CLOCK_MONOTONIC, &spec) != 0) return 0;
    return static_cast<double>(spec.tv_sec) + static_cast<double>(spec.tv_nsec) / 1e9;
}

const char *state_name(const Job &job) noexcept {
    if (job.install) {
        if (job.report.state == CopyState::complete) return "Sent to PS5 installer";
        if (job.report.state == CopyState::copying) return "Submitting install";
        if (job.report.state == CopyState::waiting) return "Waiting to install";
    }
    switch (job.report.state) {
    case CopyState::waiting: return "Waiting";
    case CopyState::copying: return "Copying";
    case CopyState::syncing: return "Saving copy";
    case CopyState::verifying: return "Checking copy";
    case CopyState::complete: return job.verified ? "Copied and checked" : "Copied";
    case CopyState::committed_warning:
        return job.report.error == ECANCELED ? "Copied, check canceled" : "Copied with warning";
    case CopyState::canceled: return "Canceled";
    case CopyState::failed: return "Failed";
    }
    return "";
}

bool terminal(CopyState state) noexcept {
    return state == CopyState::complete || state == CopyState::committed_warning ||
           state == CopyState::canceled || state == CopyState::failed;
}

bool active_state(CopyState state) noexcept {
    return state == CopyState::copying || state == CopyState::syncing || state == CopyState::verifying;
}

const char *error_text(int error) noexcept {
    switch (error) {
    case EEXIST: return "A file with that name is already there";
    case ENOSPC: return "Not enough space";
    case EDQUOT: return "Would go below your free-space setting";
    case EBADMSG: return "Check failed: copy differs from source";
    case EACCES:
    case EPERM: return "Access denied";
    case ENOENT:
    case ENODEV: return "Source unavailable";
    case EIO: return "Read or write error";
    case EROFS: return "Drive is read-only";
    default: return "Copy failed";
    }
}

Color state_color(const Job &job) noexcept {
    switch (job.report.state) {
    case CopyState::complete: return green;
    case CopyState::committed_warning: return amber;
    case CopyState::failed: return red;
    case CopyState::canceled: return muted;
    default: return light;
    }
}

// ---------------------------------------------------------------- storage worker
bool observe(const CopyReport &report, void *context) {
    pthread_mutex_lock(&mutex);
    auto &job = *static_cast<Job *>(context);
    const auto time = now();
    if (report.processed < job.last_bytes) {
        // The copy check restarts its byte count; measure speed from the new phase.
        job.last_bytes = report.processed;
        job.started = job.last_time = time;
    }
    const auto window = time - job.last_time;
    if (window >= .2 || job.report.state != report.state || terminal(report.state)) {
        job.report = report;
        if (window > 0 && (report.processed > job.last_bytes || window >= .2)) {
            job.current = static_cast<double>(report.processed - job.last_bytes) / window;
            job.average = time > job.started ? report.processed / (time - job.started) : 0;
            if (job.current > job.peak) job.peak = job.current;
            if (job.samples_count == 64) {
                memmove(job.samples, job.samples + 1, sizeof(double) * 63);
                --job.samples_count;
            }
            job.samples[job.samples_count++] = job.current;
            job.last_bytes = report.processed;
            job.last_time = time;
        }
        model.changed = true;
    }
    const bool canceled = model.cancel;
    pthread_mutex_unlock(&mutex);
    return canceled;
}

void probe_disks() noexcept {
    Storage disk[volume_count]{};
    bool present[volume_count]{};
    for (unsigned i = 0; i < volume_count; ++i) {
#ifdef DM_NATIVE_NTFS
        if (i == volume_count-1) {
            present[i] = true;
            usbntfs_reap_idle();
            continue;
        }
#endif
        struct stat info{};
        present[i] = lstat(volumes[i], &info) == 0 && S_ISDIR(info.st_mode);
        if (present[i]) {
            // USB names can exist as ordinary directories even with no mounted device.
            const bool available = volume(volumes[i], disk[i], DM_EXACT_USB_MOUNT && i >= 2);
            if (i >= 2) present[i] = available;
        }
    }
    pthread_mutex_lock(&mutex);
    if (memcmp(model.disks, disk, sizeof(disk)) ||
        memcmp(model.accessible, present, sizeof(present))) {
        memcpy(model.disks, disk, sizeof(disk));
        memcpy(model.accessible, present, sizeof(present));
        model.changed = true;
    }
    pthread_mutex_unlock(&mutex);
}

void *worker(void *) {
    static Listing scratch;
    Image loaded_fallback = load_png(DM_VOLUME_ROOT "/app0/assets/fallback.png");
    pthread_mutex_lock(&mutex);
    fallback = loaded_fallback;
    model.changed = true;
    pthread_mutex_unlock(&mutex);
    unsigned scanned = 0, selected = 0;
    double next_probe = 0;
    for (;;) {
        Work request{};
        Job *job = nullptr;
        std::uint64_t reserve = 0;
        pthread_mutex_lock(&mutex);
        request = work;
        if (model.running) {
            for (unsigned i = 0; i < model.job_count; ++i) {
                if (model.jobs[i].report.state != CopyState::waiting) continue;
                job = &model.jobs[i];
                job->started = job->last_time = now();
                job->report.state = CopyState::copying;
                job->verify = model.verify;
                reserve = model.reserve_bytes;
                model.copying = model.changed = true;
                model.cancel = false;
                break;
            }
            if (!job) model.running = false;
        }
        pthread_mutex_unlock(&mutex);

        if (job) {
            CopyReport report{CopyState::failed,0,job->report.total,EIO};
            Storage space{};
#ifdef DM_PACKAGE_INSTALL
            if (job->install) {
                report.error = submit_package(job->path, job->name);
                if (!report.error) report.state = CopyState::complete;
            } else
#endif
            if (mkdir(destination, 0700) != 0 && errno != EEXIST) report.error = errno;
            else if (reserve && volume(destination, space) &&
                     space.available < job->report.total + reserve) report.error = EDQUOT;
            else report = copy_file(job->path, destination, job->name, observe, job);
            bool verified = false;
            if (!job->install && report.state == CopyState::complete && job->verify) {
                char saved[path_size];
                if (child_path(destination, job->name, saved)) {
                    report = verify_copy(job->path, saved, observe, job);
                    verified = report.state == CopyState::complete;
                }
            }
            if (job->install)
                log_line(report.state == CopyState::complete ? "Install sent: %s (%s)" : "Install failed: %s (%s) error 0x%08X",
                         job->name, job->path, static_cast<unsigned>(report.error));
            else if (report.state == CopyState::complete)
                log_line("Copied%s: %s, %llu bytes", verified ? " and checked" : "", job->path,
                         static_cast<unsigned long long>(report.total));
            else
                log_line("Copy %s: %s, error %d", report.state == CopyState::canceled ? "canceled" : "failed",
                         job->path, report.error);
            pthread_mutex_lock(&mutex);
            job->report = report;
            job->verified = verified;
            model.copying = false;
            model.changed = true;
            // An explicit cancel pauses the remaining queue for review.
            if (report.state == CopyState::canceled || model.cancel) model.running = false;
            pthread_mutex_unlock(&mutex);
            next_probe = 0;
        }
        if (now() >= next_probe) {
            const auto time = now();
            probe_disks();
            next_probe = time + 3;
        }
        if (scanned != request.scan_revision) {
            list(request.scan_path, request.order, scratch);
            pthread_mutex_lock(&mutex);
            if (work.scan_revision == request.scan_revision) {
                model.listing = scratch;
                model.scan_revision = request.scan_revision;
                model.changed = true;
            }
            pthread_mutex_unlock(&mutex);
            scanned = request.scan_revision;
        }
        if (request.op_revision != model.op_done && request.op != Op::none) {
            int error = EINVAL;
            if (request.op == Op::rename) error = rename_entry(request.op_folder, request.op_from, request.op_to);
            else if (request.op == Op::remove) error = remove_entry(request.op_folder, request.op_from);
            else if (request.op == Op::make_folder) error = make_folder(request.op_folder, request.op_from);
            log_line("%s %s/%s%s%s: %s", request.op == Op::rename ? "Rename" : request.op == Op::remove ? "Delete" : "New folder",
                     request.op_folder, request.op_from, request.op == Op::rename ? " -> " : "",
                     request.op == Op::rename ? request.op_to : "", error ? strerror(error) : "done");
            pthread_mutex_lock(&mutex);
            model.op_error = error;
            model.op_done = request.op_revision;
            model.changed = true;
            pthread_mutex_unlock(&mutex);
        }
        if (selected != request.selection_revision) {
            Metadata meta{};
            PackageMeta package{};
            Image image{};
            if (request.title_path[0]) {
                char path[path_size];
                const auto length = strlen(request.title_path);
                if (length > 4 && !strcasecmp(request.title_path + length - 4, ".pkg")) {
                    if (read_package(request.title_path, package, &image)) {
                        snprintf(meta.title, sizeof(meta.title), "%s", package.title);
                        snprintf(meta.title_id, sizeof(meta.title_id), "%s", package.title_id);
                        snprintf(meta.version, sizeof(meta.version), "%s", package.version);
                        snprintf(meta.required, sizeof(meta.required), "%s", package.required);
                    }
                } else {
                    metadata(request.title_path, meta);
                    if (artwork(request.title_path, true, path)) image = load_png(path);
                    if (!image.pixels && artwork(request.title_path, false, path)) image = load_png(path);
                }
            }
            pthread_mutex_lock(&mutex);
            if (work.selection_revision == request.selection_revision) {
                release(model.artwork);
                model.artwork = image;
                model.metadata = meta;
                model.package = package;
                model.selection_revision = request.selection_revision;
                model.changed = true;
            } else release(image);
            pthread_mutex_unlock(&mutex);
            selected = request.selection_revision;
        }
        if (!job) (void)sceKernelUsleep(50000);
    }
}

// ---------------------------------------------------------------- drive analyzer thread
char analyze_root[path_size];

bool analysis_progress(const Analysis &progress, void *) {
    pthread_mutex_lock(&mutex);
    model.analysis = progress;
    model.changed = true;
    const bool stop = model.analysis_cancel;
    pthread_mutex_unlock(&mutex);
    return stop;
}

void *analyzer(void *) {
    static Analysis result;
    log_line("Analyze started: %s", analyze_root);
    analyze(analyze_root, result, analysis_progress, nullptr);
    log_line("Analyze %s: %s, %llu files, %llu bytes", result.canceled ? "canceled" : "finished", analyze_root,
             static_cast<unsigned long long>(result.files), static_cast<unsigned long long>(result.total));
    pthread_mutex_lock(&mutex);
    model.analysis = result;
    analyzer_running = false;
    model.changed = true;
    pthread_mutex_unlock(&mutex);
    return nullptr;
}

// Called with the mutex held.
void start_analysis(const char *root, unsigned volume_index) noexcept {
    if (analyzer_running) return;
    snprintf(analyze_root, sizeof(analyze_root), "%s", root);
    model.analysis = {};
    snprintf(model.analysis.root, sizeof(model.analysis.root), "%s", root);
    model.analysis.running = true;
    model.analysis_volume = volume_index;
    model.analysis_cancel = false;
    pthread_t thread{};
    analyzer_running = pthread_create(&thread, nullptr, analyzer, nullptr) == 0;
    if (analyzer_running) pthread_detach(thread);
    else model.analysis.running = false;
}

// ---------------------------------------------------------------- state helpers
bool titles_only() noexcept { return page == home || page == library; }
bool lists_entries() noexcept { return page == home || page == library || page == files; }

void request_scan() noexcept {
    snprintf(work.scan_path, sizeof(work.scan_path), "%s", folder);
    work.order = sort_mode ? Order::largest : Order::name;
    ++work.scan_revision;
    cursor = visible_count = 0;
    confirm = search = false;
    query[0] = '\0';
    message[0] = '\0';
    work.title_path[0] = '\0';
    ++work.selection_revision;
}

bool matches(const char *name) noexcept {
    if (!query[0]) return true;
    const auto size = strlen(query);
    for (const char *p = name; *p; ++p)
        if (strncasecmp(p,query,size) == 0) return true;
    return false;
}

void rebuild_list() noexcept {
    visible_count = 0;
    if (model.scan_revision != work.scan_revision) return;
    for (unsigned i = 0; i < model.listing.count; ++i) {
        const auto &entry = model.listing.entries[i];
        if (titles_only() && entry.kind != Kind::game_folder && entry.kind != Kind::pkg_candidate)
            continue;
        if (matches(entry.name)) visible[visible_count++] = i;
    }
    if (cursor >= visible_count) cursor = visible_count ? visible_count - 1 : 0;
}

const Entry *selected_entry() noexcept {
    return visible_count && lists_entries() ? &model.listing.entries[visible[cursor]] : nullptr;
}

bool art_ready() noexcept {
    return model.selection_revision == work.selection_revision && model.artwork.pixels;
}

bool metadata_ready(const Entry &entry) noexcept {
    return (entry.kind == Kind::game_folder || entry.kind == Kind::pkg_candidate) &&
           model.selection_revision == work.selection_revision;
}

void select_art() noexcept {
    char path[path_size]{};
    if (const auto *entry = selected_entry())
        if ((entry->kind == Kind::game_folder || entry->kind == Kind::pkg_candidate) &&
            !child_path(folder, entry->name, path)) path[0] = '\0';
    if (strcmp(work.title_path, path) != 0) {
        snprintf(work.title_path, sizeof(work.title_path), "%s", path);
        ++work.selection_revision;
    }
}

void switch_volume(int direction) noexcept {
    for (unsigned step = 1; step <= volume_count; ++step) {
        const unsigned i = (current_volume + volume_count + direction * static_cast<int>(step)) % volume_count;
        if (model.accessible[i]) {
            current_volume = i;
            snprintf(folder, sizeof(folder), "%s", volumes[i]);
            request_scan();
            break;
        }
    }
}

void refresh_payloads() noexcept;
void start_apps_scan() noexcept;

void set_page(unsigned target) noexcept {
    // Home and Library show the same titles, so the selection carries between them.
    const bool keep = titles_only() && (target == home || target == library);
    page = target;
    if (!keep) cursor = 0;
    confirm = search = false;
    query[0] = '\0';
    message[0] = '\0';
    if (lists_entries()) {
        rebuild_list();
        select_art();
    }
    if (page == apps_page && !apps_loaded) start_apps_scan();
    if (page == payloads_page) {
        refresh_payloads();
        if (!local_address(ftp_address, sizeof(ftp_address))) ftp_address[0] = '\0';
    }
}

std::uint64_t destination_free() noexcept {
    return model.accessible[destination_volume] ? model.disks[destination_volume].available : 0;
}

bool fits(std::uint64_t size) noexcept {
    return model.accessible[destination_volume] && destination_free() >= size + model.reserve_bytes;
}

bool ntfs_selected() noexcept {
#ifdef DM_NATIVE_NTFS
    return current_volume == volume_count-1;
#else
    return false;
#endif
}

unsigned waiting_jobs() noexcept {
    unsigned count = 0;
    for (unsigned i = 0; i < model.job_count; ++i)
        if (!terminal(model.jobs[i].report.state)) ++count;
    return count;
}

bool writable_volume() noexcept {
    return current_volume != 0 && !ntfs_selected() && strcmp(folder, "/mnt") != 0;
}

unsigned folder_packages() noexcept {
    unsigned count = 0;
    if (model.scan_revision == work.scan_revision)
        for (unsigned i = 0; i < model.listing.count; ++i)
            if (model.listing.entries[i].kind == Kind::pkg_candidate) ++count;
    return count;
}

void save_preferences() noexcept {
    Settings settings{};
    settings.verify = model.verify;
    settings.reserve_index = reserve_index;
    settings.sort_mode = sort_mode;
    settings.grid = grid;
    settings.logging = logging;
    settings.ftp = ftp_enabled;
    settings.web = web_enabled;
    mkdir(destination, 0700);
    if (!save_settings(settings_file, settings)) snprintf(message, sizeof(message), "Settings could not be saved");
}

// ---------------------------------------------------------------- payloads and FTP
void refresh_payloads() noexcept {
    const char *roots[volume_count + 33];
    unsigned root_count = 0;
    roots[root_count++] = destination; // Also finds destination/payloads, the FTP upload spot.
    for (unsigned i = 2; i < volume_count; ++i)
        if (model.accessible[i] && strcmp(volumes[i], "/mnt")) roots[root_count++] = volumes[i];
#ifdef DM_NATIVE_NTFS
    static char ntfs_roots[32][48];
    const auto ntfs_count = usbntfs_roots(ntfs_roots, 32);
    for (std::size_t i = 0; i < ntfs_count; ++i) roots[root_count++] = ntfs_roots[i];
#endif
    local_count = find_payloads(roots, root_count, local_payloads, local_limit);
    user_repo_count = load_user_repos(repos_file, user_repos, user_repo_limit);
    payload_row_count = 0;
    for (unsigned i = 0; i < local_count; ++i) payload_rows[payload_row_count++] = {RowKind::local, i};
    for (unsigned i = 0; i < catalog_count; ++i) payload_rows[payload_row_count++] = {RowKind::catalog, i};
    for (unsigned i = 0; i < user_repo_count; ++i) payload_rows[payload_row_count++] = {RowKind::user, i};
    if (cursor >= payload_row_count) cursor = payload_row_count ? payload_row_count - 1 : 0;
}

// The downloaded copy of a catalogue entry, if one was found on a drive.
const LocalPayload *local_copy(unsigned catalog_index) noexcept {
    for (unsigned i = 0; i < local_count; ++i)
        if (catalog_match(local_payloads[i].name) == static_cast<int>(catalog_index)) return &local_payloads[i];
    return nullptr;
}

void send_selected(const LocalPayload &payload) noexcept {
    const unsigned port = loader_ports[loader_port_index];
    const int error = send_payload(payload.path, port);
    log_line("send payload %s to port %u: %s", payload.path, port, error ? error_text(error) : "sent");
    if (!error) snprintf(message, sizeof(message), "Sent %.48s to port %u", payload.name, port);
    else if (error == ECONNREFUSED)
        snprintf(message, sizeof(message), "Nothing is listening on port %u. Load a loader first, or Square for another port.", port);
    else snprintf(message, sizeof(message), "Could not send it: %s", error_text(error));
}

void payload_action() noexcept {
    if (cursor >= payload_row_count) return;
    const auto row = payload_rows[cursor];
    if (row.kind == RowKind::local) send_selected(local_payloads[row.index]);
    else if (row.kind == RowKind::catalog) {
        if (const auto *copy = local_copy(row.index)) send_selected(*copy);
        else snprintf(message, sizeof(message), "Not on your drives yet. Get it from github.com/%.44s",
                      catalog[row.index].repo);
    } else {
        delete_repo = delete_confirm = true;
    }
}

void add_typed_repo() noexcept {
    mkdir(destination, 0700);
    const int error = add_user_repo(repos_file, typed);
    if (error == EINVAL) snprintf(message, sizeof(message), "Type it as owner/name, for example ps5-payload-dev/elfldr");
    else if (error == EEXIST) snprintf(message, sizeof(message), "That repo is already in the list");
    else if (error) snprintf(message, sizeof(message), "Could not save the repo: %s", error_text(error));
    else {
        snprintf(message, sizeof(message), "Repo added");
        log_line("added repo %s", typed);
        refresh_payloads();
        cursor = payload_row_count ? payload_row_count - 1 : 0;
    }
}

void apply_ftp() noexcept {
    if (ftp_enabled) {
        ftp_error = ftp_start(ftp_default_port, DM_VOLUME_ROOT);
        if (ftp_error) ftp_enabled = false;
        log_line("ftp server %s", ftp_error ? error_text(ftp_error) : "started");
    } else if (ftp_running()) {
        ftp_stop();
        log_line("ftp server stopped");
    }
    if (!local_address(ftp_address, sizeof(ftp_address))) ftp_address[0] = '\0';
}

void apply_web() noexcept {
    if (web_enabled) {
        mkdir(destination, 0700);
        const int error = web_start(web_default_port, payload_folder, package_folder);
        if (error) {
            web_enabled = false;
            snprintf(message, sizeof(message), "Upload page could not start: %s", error_text(error));
        }
        log_line("upload page %s", error ? error_text(error) : "started");
    } else if (web_running()) {
        web_stop();
        log_line("upload page stopped");
    }
    if (!local_address(ftp_address, sizeof(ftp_address))) ftp_address[0] = '\0';
}

// ---------------------------------------------------------------- installed apps
// Save backups go to the first USB drive when one is connected, so they survive a console reset.
void pick_backup_root() noexcept {
    for (unsigned i = 2; i < volume_count; ++i)
        if (model.accessible[i] && strcmp(volumes[i], "/mnt")) {
            snprintf(backup_root, sizeof(backup_root), "%s/DriveManager/saves", volumes[i]);
            return;
        }
    snprintf(backup_root, sizeof(backup_root), "%s/saves", destination);
}

void *apps_thread(void *) {
    static InstalledApp found[app_limit];
    const unsigned count = list_apps(DM_VOLUME_ROOT, found, app_limit);
    pthread_mutex_lock(&mutex);
    for (unsigned i = 0; i < count; ++i) found[i].has_backup = has_backup(found[i].id, backup_root);
    memcpy(installed, found, count * sizeof(*found));
    installed_count = count;
    apps_scanning = false;
    apps_loaded = true;
    if (page == apps_page && cursor >= count) cursor = count ? count - 1 : 0;
    model.changed = true;
    pthread_mutex_unlock(&mutex);
    return nullptr;
}

void start_apps_scan() noexcept {
    if (apps_scanning) return;
    pick_backup_root();
    apps_scanning = true;
    pthread_t thread;
    if (pthread_create(&thread, nullptr, apps_thread, nullptr)) apps_scanning = false;
    else pthread_detach(thread);
}

void app_backup() noexcept {
    if (cursor >= installed_count) return;
    auto &app = installed[cursor];
    pick_backup_root();
    const int error = backup_saves(DM_VOLUME_ROOT, app.id, backup_root);
    log_line("back up saves %s to %s: %s", app.id, backup_root, error ? error_text(error) : "done");
    if (error == ENOENT) snprintf(message, sizeof(message), "No save data found for %.40s", app.title);
    else if (error) snprintf(message, sizeof(message), "Backup failed: %s", error_text(error));
    else {
        app.has_backup = true;
        snprintf(message, sizeof(message), "Saves backed up to %.70s", backup_root + strlen(DM_VOLUME_ROOT));
    }
}

void app_restore() noexcept {
    if (cursor >= installed_count) return;
    const auto &app = installed[cursor];
    const int error = restore_saves(DM_VOLUME_ROOT, app.id, backup_root);
    log_line("restore saves %s from %s: %s", app.id, backup_root, error ? error_text(error) : "done");
    if (error == ENOENT) snprintf(message, sizeof(message), "No backup for a user on this console");
    else if (error) snprintf(message, sizeof(message), "Restore failed: %s", error_text(error));
    else snprintf(message, sizeof(message), "Saves restored for %.60s", app.title);
}

void app_uninstall() noexcept {
    if (cursor >= installed_count) return;
#ifdef DM_PACKAGE_INSTALL
    const auto app = installed[cursor];
    const int error = uninstall_app(app.id);
    log_line("uninstall %s: %d", app.id, error);
    if (error) {
        snprintf(message, sizeof(message), "Could not uninstall it (code 0x%08X)", static_cast<unsigned>(error));
        return;
    }
    memmove(installed + cursor, installed + cursor + 1, (installed_count - cursor - 1) * sizeof(*installed));
    --installed_count;
    if (cursor >= installed_count && cursor) --cursor;
    snprintf(message, sizeof(message), "Uninstalled %.60s", app.title);
#else
    snprintf(message, sizeof(message), "Uninstall is not in this build");
#endif
}

bool enqueue(bool quiet = false) noexcept {
    const bool install = pending_install;
    for (unsigned i = 0; i < model.job_count; ++i) {
        const auto &job = model.jobs[i];
        if (job.install == install && (install ? strcmp(job.path, pending_path) : strcmp(job.name, pending_name)) == 0 && job.report.state != CopyState::failed &&
            job.report.state != CopyState::canceled) {
            if (!quiet) snprintf(message, sizeof(message), install ? "That package is already in the queue" :
                                                                     "A copy with that name is already in the queue");
            return false;
        }
    }
    if (model.job_count == queue_limit) {
        snprintf(message, sizeof(message), "Queue is full. Remove finished or waiting items to free slots.");
        return false;
    }
    if (!install && !fits(pending_bytes)) {
        if (!quiet) snprintf(message, sizeof(message), "Not added: not enough free space for this copy");
        return false;
    }
    auto &job = model.jobs[model.job_count++];
    job = {};
    job.install = install;
    snprintf(job.path, sizeof(job.path), "%s", pending_path);
    snprintf(job.name, sizeof(job.name), "%s", pending_name);
    volume_name(current_volume, job.from, sizeof(job.from));
    job.report.state = CopyState::waiting;
    job.report.total = pending_bytes;
    if (!quiet) snprintf(message, sizeof(message), "Added to the queue. Start it from Queue.");
    return true;
}

// Queues every .pkg in the current folder for installation.
void install_all() noexcept {
    unsigned added = 0, total = 0;
    for (unsigned i = 0; i < model.listing.count; ++i) {
        const auto &entry = model.listing.entries[i];
        if (entry.kind != Kind::pkg_candidate || !child_path(folder, entry.name, pending_path)) continue;
        ++total;
        snprintf(pending_name, sizeof(pending_name), "%s", entry.name);
        pending_bytes = entry.bytes;
        pending_install = true;
        if (enqueue(true)) ++added;
        else if (model.job_count == queue_limit) break;
    }
    snprintf(message, sizeof(message), added == total ? "Added %u packages. Start them from Queue." :
             "Added %u of %u packages (queue full or already queued)", added, total);
}

void move_cursor(unsigned count, int delta) noexcept {
    if (!count) { cursor = 0; return; }
    int index = static_cast<int>(cursor) + delta;
    if (index < 0) index = 0;
    if (static_cast<unsigned>(index) >= count) index = static_cast<int>(count - 1);
    cursor = static_cast<unsigned>(index);
}

// Cross on a list entry: folders open in Files, files ask to be copied.
void activate_entry() noexcept {
    if (!visible_count) return;
    const auto &entry = model.listing.entries[visible[cursor]];
    char child[path_size];
    if (entry.kind == Kind::folder || entry.kind == Kind::game_folder) {
        if (child_path(folder, entry.name, child)) {
            snprintf(folder, sizeof(folder), "%s", child);
            page = files;
            request_scan();
        }
    } else if (child_path(folder, entry.name, pending_path)) {
        snprintf(pending_name, sizeof(pending_name), "%s", entry.name);
        pending_bytes = entry.bytes;
        pending_install = can_install && entry.kind == Kind::pkg_candidate;
        confirm = true;
    }
}

// ---------------------------------------------------------------- Files actions menu
enum class Action { install, copy, install_all, rename, remove, make_folder };
struct MenuItem { Action action; char label[64]; };
MenuItem menu_items[6];
unsigned menu_count = 0;

void build_menu() noexcept {
    menu_count = 0;
    const auto *entry = selected_entry();
    const bool file = entry && (entry->kind == Kind::pkg_candidate || entry->kind == Kind::file);
    auto add = [](Action action, const char *label) {
        menu_items[menu_count].action = action;
        snprintf(menu_items[menu_count++].label, sizeof(MenuItem::label), "%s", label);
    };
    if (entry && entry->kind == Kind::pkg_candidate && can_install) add(Action::install, "Install this package");
    if (file && !ntfs_selected() && current_volume != destination_volume) add(Action::copy, "Copy to console storage");
    if (const unsigned packages = folder_packages(); packages > 1 && can_install) {
        char label[64];
        snprintf(label, sizeof(label), "Install all %u packages here", packages);
        add(Action::install_all, label);
    }
    if (entry && writable_volume()) { add(Action::rename, "Rename"); add(Action::remove, "Delete"); }
    if (writable_volume()) add(Action::make_folder, "New folder");
    menu_cursor = 0;
}

void request_op(Op op, const char *from, const char *to) noexcept {
    work.op = op;
    snprintf(work.op_folder, sizeof(work.op_folder), "%s", folder);
    snprintf(work.op_from, sizeof(work.op_from), "%s", from);
    snprintf(work.op_to, sizeof(work.op_to), "%s", to ? to : "");
    ++work.op_revision;
    snprintf(message, sizeof(message), "Working...");
}

void run_action(Action action) noexcept {
    const auto *entry = selected_entry();
    menu = false;
    switch (action) {
    case Action::install:
    case Action::copy:
        if (!entry || !child_path(folder, entry->name, pending_path)) return;
        snprintf(pending_name, sizeof(pending_name), "%s", entry->name);
        pending_bytes = entry->bytes;
        pending_install = action == Action::install;
        confirm = true;
        break;
    case Action::install_all: install_all(); break;
    case Action::rename:
        if (!entry) return;
        typing = Typing::rename;
        snprintf(typed, sizeof(typed), "%s", entry->name);
        break;
    case Action::remove: if (entry) delete_confirm = true; break;
    case Action::make_folder:
        typing = Typing::make_folder;
        snprintf(typed, sizeof(typed), "New folder");
        break;
    }
}

void change_setting(int direction) noexcept {
    switch (setting_cursor) {
    case 0: model.verify = !model.verify; break;
    case 1:
        reserve_index = (reserve_index + (direction < 0 ? reserve_count - 1 : 1)) % reserve_count;
        model.reserve_bytes = reserve_options[reserve_index] * gigabyte;
        break;
    case 2: sort_mode = 1 - sort_mode; request_scan(); break;
    case 3: grid = !grid; break;
    case 4:
        logging = !logging;
        log_open(logging ? log_file : nullptr);
        break;
    case 5:
        ftp_enabled = !ftp_enabled;
        apply_ftp();
        if (ftp_error) snprintf(message, sizeof(message), "FTP server could not start: %s", error_text(ftp_error));
        break;
    case 6:
        web_enabled = !web_enabled;
        apply_web();
        break;
    default: return;
    }
    save_preferences();
}

// Analyze the whole drive, or the current folder on the NTFS reader (its root lists partitions).
void analyze_selected() noexcept {
    if (analyzer_running) { snprintf(message, sizeof(message), "Already analyzing. Circle cancels it."); return; }
    if (!model.accessible[current_volume]) return;
    const char *root = ntfs_selected() ? folder : volumes[current_volume];
    if (!strcmp(root, "/mnt")) { snprintf(message, sizeof(message), "Open an NTFS partition in Files first"); return; }
    start_analysis(root, current_volume);
}

bool update() noexcept {
    const auto raw_buttons = poll_controller();
    static std::uint32_t queued_buttons = 0;
    queued_buttons |= raw_buttons;
    const bool pad_ready = controller_ready();
    if (pthread_mutex_trylock(&mutex) != 0) return false;
    const auto pressed = queued_buttons;
    queued_buttons = 0;
    // Files sent from the upload page appear on Payloads without pressing anything.
    const bool uploads = web_received() != web_seen;
    if (uploads) {
        web_seen = web_received();
        if (page == payloads_page) refresh_payloads();
    }
    const bool data_changed = model.changed || uploads;
    if (!data_changed && !pressed && pad_ready == pad_was_ready) {
        pthread_mutex_unlock(&mutex);
        return false;
    }
    const bool redraw = data_changed || pressed || pad_ready != pad_was_ready;
    model.changed = false;
    pad_was_ready = pad_ready;
    // Start on the first USB drive once one is detected, unless the user already moved.
    static bool picked_drive = false;
    if (!picked_drive && !pressed && current_volume == 0) {
        for (unsigned i = 2; i < volume_count && !picked_drive; ++i)
            if (model.accessible[i]) {
                current_volume=i;
                snprintf(folder,sizeof(folder),"%s",volumes[i]);
#ifdef DM_NATIVE_NTFS
                if (i == volume_count-1) page=files;
#endif
                request_scan();
                picked_drive = true;
            }
    }
    if (pressed) picked_drive = true;
    static unsigned seen_op = 0;
    if (model.op_done != seen_op && model.op_done == work.op_revision) {
        seen_op = model.op_done;
        const int error = model.op_error;
        request_scan();
        if (error) snprintf(message, sizeof(message), "Could not do that: %s", error_text(error));
        else snprintf(message, sizeof(message), "Done");
    }
    if (lists_entries()) rebuild_list();

    if (confirm) {
        if (pressed & circle) confirm = false;
        else if (pressed & cross) { confirm = false; enqueue(); }
        else if ((pressed & square) && pending_install && !ntfs_selected()) pending_install = false;
    } else if (delete_confirm) {
        if (pressed & circle) delete_confirm = delete_repo = false;
        else if (pressed & cross && delete_repo) {
            delete_confirm = delete_repo = false;
            if (cursor < payload_row_count && payload_rows[cursor].kind == RowKind::user) {
                const int error = remove_user_repo(repos_file, user_repos[payload_rows[cursor].index]);
                snprintf(message, sizeof(message), error ? "Could not remove it" : "Repo removed");
                refresh_payloads();
            }
        } else if (pressed & cross) {
            delete_confirm = false;
            if (const auto *entry = selected_entry()) request_op(Op::remove, entry->name, nullptr);
        }
    } else if (app_confirm != AppConfirm::none) {
        if (pressed & circle) app_confirm = AppConfirm::none;
        else if (pressed & cross) {
            if (app_confirm == AppConfirm::restore) app_restore();
            else app_uninstall();
            app_confirm = AppConfirm::none;
        }
    } else if (typing != Typing::none) {
        auto n = strlen(typed);
        if (pressed & circle) typing = Typing::none;
        const unsigned size = typing_alphabet_size();
        if (pressed & left) type_cursor = (type_cursor + size - 1) % size;
        if (pressed & right) type_cursor = (type_cursor + 1) % size;
        if (pressed & up) type_cursor = (type_cursor + size - 10) % size;
        if (pressed & down) type_cursor = (type_cursor + 10) % size;
        if ((pressed & square) && n > 0) typed[--n] = '\0';
        if ((pressed & cross) && n < sizeof(typed) - 1) { typed[n] = typing_alphabet()[type_cursor % size]; typed[n + 1] = '\0'; }
        if ((pressed & options) && n && typing != Typing::none) {
            const auto *entry = selected_entry();
            if (typing == Typing::rename && entry) request_op(Op::rename, entry->name, typed);
            else if (typing == Typing::make_folder) request_op(Op::make_folder, typed, nullptr);
            else if (typing == Typing::repo) add_typed_repo();
            typing = Typing::none;
        }
    } else if (menu) {
        if (pressed & circle) menu = false;
        if (pressed & (up | down)) {
            if (pressed & up) menu_cursor = menu_cursor ? menu_cursor - 1 : 0;
            else if (menu_cursor + 1 < menu_count) ++menu_cursor;
        }
        if ((pressed & cross) && menu_cursor < menu_count) run_action(menu_items[menu_cursor].action);
    } else if (search) {
        if (pressed & (circle | options)) search = false;
        if (pressed & left) search_cursor = (search_cursor + 35) % 36;
        if (pressed & right) search_cursor = (search_cursor + 1) % 36;
        auto n = strlen(query);
        if ((pressed & square) && n > 0) query[n - 1] = '\0';
        if ((pressed & cross) && n < sizeof(query) - 1) {
            query[n] = alphabet[search_cursor];
            query[n+1] = '\0';
        }
        rebuild_list();
        select_art();
    } else if (pressed & (l1 | r1)) {
        set_page((page + (pressed & l1 ? page_count - 1 : 1)) % page_count);
    } else if (page == home) {
        if (pressed & (left | right)) move_cursor(visible_count, pressed & left ? -1 : 1);
        if (pressed & (up | down)) switch_volume(pressed & up ? -1 : 1);
        if (pressed & triangle) set_page(library);
        else if (pressed & cross) activate_entry();
        if (lists_entries()) select_art();
    } else if (page == files || page == library) {
        const bool cards_on = page == library && grid;
        if (pressed & (left | right)) {
            if (cards_on) move_cursor(visible_count, pressed & left ? -1 : 1);
            else switch_volume(pressed & left ? -1 : 1);
        }
        if (pressed & (up | down | l2 | r2)) {
            const int jump = cards_on ? cards : rows;
            const int step = cards_on ? columns : 1;
            move_cursor(visible_count, pressed & l2 ? -jump : pressed & r2 ? jump :
                                       pressed & up ? -step : step);
        }
        if (page == library && (pressed & triangle)) { grid = !grid; save_preferences(); }
        if (page == files && (pressed & triangle)) {
            build_menu();
            if (menu_count) menu = true;
            else snprintf(message, sizeof(message), "No actions here. This drive is read-only.");
        }
        if (pressed & options) search = true;
        if (pressed & square) { sort_mode = 1 - sort_mode; request_scan(); save_preferences(); }
        if (pressed & circle && strcmp(folder, volumes[current_volume]) != 0) {
            char *last = strrchr(folder,'/');
            if (last && last != folder) { *last = '\0'; request_scan(); }
        }
        if (pressed & cross) activate_entry();
        select_art();
    } else if (page == queue_page) {
        if (pressed & (up | down)) move_cursor(model.job_count, pressed & up ? -1 : 1);
        if (pressed & cross && waiting_jobs()) {
            message[0] = '\0';
            model.running = true;
        }
        if ((pressed & circle) && model.copying) model.cancel = true;
        if (!model.copying && cursor < model.job_count &&
            model.jobs[cursor].report.state == CopyState::waiting) {
            if ((pressed & square) && cursor > 0 &&
                model.jobs[cursor - 1].report.state == CopyState::waiting) {
                const auto tmp = model.jobs[cursor - 1];
                model.jobs[cursor - 1] = model.jobs[cursor];
                model.jobs[cursor--] = tmp;
            }
            if (pressed & triangle) {
                memmove(model.jobs + cursor, model.jobs + cursor + 1,
                        (model.job_count - cursor - 1) * sizeof(Job));
                --model.job_count;
                move_cursor(model.job_count,0);
            }
        }
    } else if (page == storage_page) {
        if (pressed & (up | down)) switch_volume(pressed & up ? -1 : 1);
        if (pressed & cross) analyze_selected();
        if ((pressed & circle) && analyzer_running) model.analysis_cancel = true;
        if (pressed & square) set_page(files);
    } else if (page == apps_page) {
        if (pressed & (up | down | l2 | r2))
            move_cursor(installed_count, pressed & l2 ? -static_cast<int>(rows) : pressed & r2 ? static_cast<int>(rows) :
                                         pressed & up ? -1 : 1);
        const bool have = cursor < installed_count;
        if ((pressed & cross) && have) app_backup();
        if ((pressed & square) && have) {
            if (installed[cursor].has_backup) app_confirm = AppConfirm::restore;
            else snprintf(message, sizeof(message), "No backup yet. Cross makes one.");
        }
        if ((pressed & triangle) && have) {
            if (can_install) app_confirm = AppConfirm::uninstall;
            else snprintf(message, sizeof(message), "Uninstall is not in this build");
        }
        if (pressed & options) {
            start_apps_scan();
            snprintf(message, sizeof(message), "Looking for installed apps");
        }
    } else if (page == payloads_page) {
        if (pressed & (up | down | l2 | r2))
            move_cursor(payload_row_count, pressed & l2 ? -static_cast<int>(rows) : pressed & r2 ? static_cast<int>(rows) :
                                           pressed & up ? -1 : 1);
        if (pressed & cross) payload_action();
        if (pressed & square) loader_port_index = (loader_port_index + 1) % loader_port_count;
        if (pressed & triangle) {
            typing = Typing::repo;
            typed[0] = '\0';
            type_cursor = 0;
        }
        if (pressed & options) {
            refresh_payloads();
            snprintf(message, sizeof(message), "Found %u payload file%s", local_count, local_count == 1 ? "" : "s");
        }
    } else if (page == settings) {
        if (pressed & up) setting_cursor = setting_cursor ? setting_cursor - 1 : 0;
        if (pressed & down && setting_cursor + 1 < setting_count) ++setting_cursor;
        if (pressed & (cross | right)) change_setting(1);
        if (pressed & left) change_setting(-1);
    }
    pthread_mutex_unlock(&mutex);
    return redraw;
}

// ---------------------------------------------------------------- shared chrome
struct Hint { const char *key; Glyph glyph; const char *label; };
constexpr Hint face(Glyph glyph, const char *label) { return {nullptr, glyph, label}; }
constexpr Hint key(const char *name, const char *label) { return {name, Glyph::cross, label}; }

void draw_header(Canvas &canvas) noexcept {
    rounded(canvas, 96, 34, 44, 44, 11, blue);
    rounded(canvas, 105, 47, 26, 18, 4, white);
    rounded(canvas, 108, 50, 20, 12, 2, blue);
    canvas.rectangle(111, 57, 8, 2, white);
    text(canvas, 156, 42, "DriveManager", 4, white);

    unsigned x = 470;
    x += key_badge(canvas, x, 39, "L1", bg) + 12;
    for (unsigned i = 0; i < tab_count; ++i) {
        const auto width = text_width(strlen(tab_names[i]), 3);
        unsigned count = 0;
        if (i == queue_page) count = waiting_jobs();
        char number[12];
        snprintf(number, sizeof(number), "%u", count);
        const unsigned extra = count ? text_width(strlen(number), 2) + 30 : 0;
        const unsigned pill = width + 40 + extra;
        if (page == i) rounded(canvas, x, 30, pill, 52, 26, white);
        text(canvas, x + 20, 46, tab_names[i], 3, page == i ? bg : soft);
        if (count) {
            rounded(canvas, x + 20 + width + 12, 43, extra - 12, 26, 13, badge_blue);
            text(canvas, x + 20 + width + 21, 49, number, 2, white);
        }
        x += pill + 6;
    }
    key_badge(canvas, x + 6, 39, "R1", bg);

    canvas.circle(1676, 56, 6, pad_was_ready ? green : amber);
    text(canvas, 1690, 49, "Pad", 2, pad_was_ready ? soft : amber);
    const bool on = page == settings;
    canvas.circle(1798, 56, 27, on ? white : edge);
    canvas.circle(1798, 56, 25, on ? white : surface);
    gear(canvas, 1798, 56, on ? bg : white, on ? white : surface);
}

void draw_footer(Canvas &canvas, const Hint *hints, unsigned count) noexcept {
    canvas.rectangle(0, 992, 1920, 88, bg);
    canvas.rectangle(0, 992, 1920, 1, track);
    unsigned x = 96;
    for (unsigned i = 0; i < count; ++i) {
        if (hints[i].key) x += key_badge(canvas, x, 1019, hints[i].key, bg) + 12;
        else { pad_glyph(canvas, x + 15, 1036, hints[i].glyph, muted, bg); x += 42; }
        x += text(canvas, x, 1029, hints[i].label, 3, muted) + 40;
    }
    char free_text[64], size[24];
    if (model.accessible[destination_volume] && model.disks[destination_volume].capacity) {
        bytes(destination_free(), size, sizeof(size));
        snprintf(free_text, sizeof(free_text), "Console storage %s free", size);
        // Only when it fits beside the hints; the Storage tab always shows it.
        if (x + text_width(strlen(free_text), 3) <= 1640) text_right(canvas, 1640, 1029, free_text, 3, soft);
    }
    text_right(canvas, 1824, 1031, "BUILD 0.2.2", 2, muted);
}

void draw_message(Canvas &canvas) noexcept {
    if (!*message) return;
    const unsigned w = text_width(strlen(message), 2) + 48;
    panel(canvas, 1824 - w, 112, w, 46, 12, badge_blue, raised);
    text(canvas, 1824 - w + 24, 128, message, 2, white);
}

void draw_tile(Canvas &canvas, unsigned x, unsigned y, unsigned size, const Entry &entry,
               bool focused) noexcept {
    if (focused) focus_ring(canvas, x, y, size, size, 18);
    if (focused && art_ready()) {
        canvas.image(x, y, size, size, model.artwork.pixels, model.artwork.width, model.artwork.height);
    } else {
        rounded(canvas, x, y, size, size, 18, raised);
        char name[name_size], letters[4];
        display_name(entry, false, name, sizeof(name));
        initials(name, letters);
        const unsigned scale = size / 26;
        const auto w = text_width(strlen(letters), scale);
        text(canvas, x + (size - w) / 2, y + (size - 7 * scale) / 2, letters, scale, edge);
    }
    const char *tag = entry.kind == Kind::pkg_candidate ? "PKG" : entry.kind == Kind::game_folder ? "GAME" : "FILE";
    const unsigned tw = text_width(strlen(tag), 2) + 18;
    rounded(canvas, x + 12, y + 12, tw, 28, 6, entry.kind == Kind::pkg_candidate ? badge_blue : bg);
    text(canvas, x + 21, y + 19, tag, 2, white);
}

// Used/added/free bar for console storage after a copy of `size` bytes.
void space_after(Canvas &canvas, unsigned x, unsigned y, unsigned w, std::uint64_t size,
                 const char *caption) noexcept {
    const auto &disk = model.disks[destination_volume];
    if (!model.accessible[destination_volume] || !disk.capacity) {
        text(canvas, x, y, "Console storage capacity unavailable", 2, muted);
        return;
    }
    const auto free_now = disk.available;
    const auto after = free_now > size ? free_now - size : 0;
    char summary[64], value[24], total[24];
    bytes(after, value, sizeof(value));
    bytes(disk.capacity, total, sizeof(total));
    snprintf(summary, sizeof(summary), "%s free of %s", value, total);
    // Narrow panels drop the caption so the free-space figure stays readable.
    const bool narrow = text_width(strlen(caption) + strlen(summary), 2) + 36 > w;
    if (!narrow) text(canvas, x, y, caption, 2, soft);
    text_right(canvas, x + w, y, summary, 2, fits(size) ? white : amber);
    const double used = 1.0 - static_cast<double>(free_now) / disk.capacity;
    const double added = static_cast<double>(size < free_now ? size : free_now) / disk.capacity;
    const unsigned by = y + 28;
    rounded(canvas, x, by, w, 14, 7, track);
    const auto used_px = static_cast<unsigned>(w * used);
    const auto add_px = static_cast<unsigned>(w * added);
    if (used_px) rounded(canvas, x, by, used_px < 14 ? 14 : used_px, 14, 7, blue);
    if (add_px) canvas.rectangle(x + used_px, by, add_px, 14, fits(size) ? light : amber);
    if (model.reserve_bytes && model.reserve_bytes < disk.capacity) {
        const auto mark = x + static_cast<unsigned>(w * (1.0 - static_cast<double>(model.reserve_bytes) / disk.capacity));
        canvas.rectangle(mark, by - 6, 3, 26, white);
    }
    swatch(canvas, x, by + 30, blue, "In use");
    swatch(canvas, x + 150, by + 30, fits(size) ? light : amber, "This copy");
    if (model.reserve_bytes) {
        char reserve[48];
        snprintf(reserve, sizeof(reserve), "Keeps %u GB free", reserve_options[reserve_index]);
        const unsigned rx = narrow ? x : x + 330, ry = narrow ? by + 58 : by + 30;
        canvas.rectangle(rx, ry - 2, 3, 20, white);
        text(canvas, rx + 14, ry + 2, reserve, 2, soft);
    }
}

// ---------------------------------------------------------------- Home
void draw_recent(Canvas &canvas) noexcept {
    constexpr unsigned x = 1268, y = 168, w = 556;
    const Job *active = nullptr;
    unsigned finished[3], finished_count = 0;
    for (unsigned i = model.job_count; i-- > 0;) {
        const auto &job = model.jobs[i];
        if (active_state(job.report.state)) active = &job;
        else if (terminal(job.report.state) && finished_count < 3) finished[finished_count++] = i;
    }
    const unsigned h = 96 + (active ? 120 : 0) + (finished_count ? finished_count * 72 : 64);
    panel(canvas, x, y, w, h, 20, line, surface);
    text(canvas, x + 32, y + 30, "Copies", 3, white);
    char waiting[40];
    unsigned queued = 0;
    for (unsigned i = 0; i < model.job_count; ++i)
        if (model.jobs[i].report.state == CopyState::waiting) ++queued;
    snprintf(waiting, sizeof(waiting), "%u waiting", queued);
    text_right(canvas, x + w - 32, y + 34, waiting, 2, muted);
    unsigned row = y + 84;
    if (active) {
        const auto ratio = active->report.total ? static_cast<double>(active->report.processed) / active->report.total : 1;
        char percent[12], detail[80], speed[24], left_text[40];
        snprintf(percent, sizeof(percent), "%.0f%%", ratio * 100);
        canvas.circle(x + 40, row + 12, 6, blue);
        text(canvas, x + 58, row + 2, active->name, 3, white, w - 190);
        text_right(canvas, x + w - 32, row + 2, percent, 3, white);
        bar(canvas, x + 32, row + 40, w - 64, 10, ratio);
        bytes(static_cast<std::uint64_t>(active->current), speed, sizeof(speed));
        if (active->average > 0)
            remaining_text((active->report.total - active->report.processed) / active->average, left_text, sizeof(left_text));
        else snprintf(left_text, sizeof(left_text), "measuring");
        snprintf(detail, sizeof(detail), "%s - %s/s - %s", state_name(*active), speed, left_text);
        text(canvas, x + 32, row + 66, detail, 2, muted, w - 64);
        row += 120;
    }
    if (!finished_count) {
        text(canvas, x + 32, row + 4, "Finished copies show up here.", 2, muted);
        return;
    }
    for (unsigned i = 0; i < finished_count; ++i) {
        const auto &job = model.jobs[finished[i]];
        const auto tint = state_color(job);
        if (job.report.state == CopyState::complete) check_icon(canvas, x + 32, row + 6, tint);
        else cross_icon(canvas, x + 32, row + 6, tint);
        text(canvas, x + 66, row, job.name, 3, white, w - 100);
        char detail[96], size[24];
        bytes(job.report.total, size, sizeof(size));
        snprintf(detail, sizeof(detail), "%s - %s", job.report.state == CopyState::failed ?
                 error_text(job.report.error) : state_name(job), size);
        text(canvas, x + 66, row + 32, detail, 2, tint, w - 100);
        row += 72;
    }
}

void draw_home(Canvas &canvas) noexcept {
    const auto *entry = selected_entry();
    if (entry && art_ready()) {
        canvas.image(0, 0, 1920, 1080, model.artwork.pixels, model.artwork.width, model.artwork.height,
                     Scrim{bg, 70, 250, 1500, 255, 640});
    }
    char drive[32], heading[96];
    volume_name(current_volume, drive, sizeof(drive));
    draw_recent(canvas);

    if (model.scan_revision != work.scan_revision) {
        text(canvas, 96, 240, "Reading drive...", 6, muted);
    } else if (!entry) {
        snprintf(heading, sizeof(heading), "%s - %s", drive, relative_folder());
        text(canvas, 96, 176, heading, 2, light, 1100);
        text(canvas, 96, 214, query[0] ? "No matches" : "No titles here", 9, white);
        text(canvas, 96, 310, "Game folders and .pkg files in this folder show up here.", 3, soft, 1100);
        text(canvas, 96, 350, "Up and Down switch drives. Files shows everything else.", 3, soft, 1100);
    } else {
        const bool meta = metadata_ready(*entry);
        const bool copyable = entry->kind == Kind::pkg_candidate || entry->kind == Kind::file;
        char name[name_size], size[24];
        display_name(*entry, meta, name, sizeof(name));
        snprintf(heading, sizeof(heading), "%s ON %s", entry->kind == Kind::pkg_candidate ? "PACKAGE" : "GAME FOLDER", drive);
        for (char *p = heading; *p; ++p) if (*p >= 'a' && *p <= 'z') *p = static_cast<char>(*p - 32);
        text(canvas, 96, 176, heading, 2, light);
        const auto length = strlen(name);
        const unsigned scale = length <= 18 ? 10 : length <= 24 ? 8 : 6;
        text(canvas, 96, 208, name, scale, white, 1120);

        unsigned cx = 96;
        auto chip = [&](const char *value, Color ink, Color border, Color fill) {
            const unsigned w = text_width(strlen(value), 2) + 32;
            panel(canvas, cx, 300, w, 42, 10, border, fill);
            text(canvas, cx + 16, 314, value, 2, ink);
            cx += w + 12;
        };
        if (meta && model.metadata.title_id[0]) chip(model.metadata.title_id, white, line, surface);
        if (entry->bytes) { bytes(entry->bytes, size, sizeof(size)); chip(size, white, line, surface); }
        if (meta && model.metadata.version[0]) {
            char version[48];
            snprintf(version, sizeof(version), "Version %s", model.metadata.version);
            chip(version, white, line, surface);
        }
        if (copyable && !(entry->kind == Kind::pkg_candidate && can_install)) {
            if (fits(entry->bytes)) chip("Fits on console storage", green, color(46,99,86), color(15,40,40));
            else chip("Not enough free space", amber, color(110,80,35), color(40,30,15));
        }

        const bool installs = entry->kind == Kind::pkg_candidate && can_install;
        const char *action = installs ? "Install package" : copyable ? "Copy to console storage" : "Open in Files";
        const unsigned aw = text_width(strlen(action), 3) + 112;
        focus_ring(canvas, 96, 372, aw, 72, 16);
        rounded(canvas, 96, 372, aw, 72, 16, white);
        pad_glyph(canvas, 136, 408, Glyph::cross, bg, white);
        text(canvas, 172, 398, action, 3, bg);
        const unsigned dx = 96 + aw + 24;
        panel(canvas, dx, 372, 230, 72, 16, edge, surface);
        pad_glyph(canvas, dx + 40, 408, Glyph::triangle, white, surface);
        text(canvas, dx + 74, 398, "Details", 3, white);
        if (installs && meta && model.package.platform) {
            char line_text[160], firmware[32];
            firmware_text(model.package.required, firmware, sizeof(firmware));
            snprintf(line_text, sizeof(line_text), "%s package  -  needs firmware %s", model.package.platform,
                     model.package.required[0] && strcmp(firmware, "0.00") ? firmware : "any");
            text(canvas, 96, 482, line_text, 3, soft, 1100);
            if (model.package.content_id[0]) text(canvas, 96, 526, model.package.content_id, 2, muted, 1100);
        } else if (copyable) space_after(canvas, 96, 478, 640, entry->bytes, "Console storage after copy");
    }

    // Title rail.
    snprintf(heading, sizeof(heading), "Titles on %s", drive);
    const unsigned hw = text(canvas, 96, 604, heading, 3, white);
    char count[32];
    snprintf(count, sizeof(count), "%u found", visible_count);
    text(canvas, 96 + hw + 20, 608, count, 2, muted);
    const unsigned origin = cursor > 5 ? cursor - 5 : 0;
    unsigned x = 96;
    for (unsigned i = origin; i < visible_count && x < 1700; ++i) {
        const bool focused = i == cursor;
        const unsigned size = focused ? 250 : 200;
        const auto &item = model.listing.entries[visible[i]];
        draw_tile(canvas, x, 900 - size, size, item, focused);
        char name[name_size];
        display_name(item, focused && metadata_ready(item), name, sizeof(name));
        text(canvas, x, 920, name, focused ? 3 : 2, focused ? white : soft, size);
        x += size + 28;
    }
    if (!visible_count && model.scan_revision == work.scan_revision)
        text(canvas, 96, 660, "Nothing to show on this drive yet.", 3, muted);
}

// ---------------------------------------------------------------- Library and Files
void draw_details(Canvas &canvas, unsigned x, unsigned y, unsigned w, unsigned h) noexcept {
    panel(canvas, x, y, w, h, 20, line, surface);
    const auto *entry = selected_entry();
    if (!entry) { text(canvas, x + 28, y + 32, "Nothing selected", 3, muted); return; }
    const bool meta = metadata_ready(*entry);
    const unsigned art_h = 250;
    if (art_ready()) canvas.image(x + 2, y + 2, w - 4, art_h, model.artwork.pixels, model.artwork.width, model.artwork.height);
    else {
        rounded(canvas, x + 2, y + 2, w - 4, art_h, 18, raised);
        canvas.rectangle(x + 2, y + art_h - 16, w - 4, 18, raised);
        if (entry->kind == Kind::folder || entry->kind == Kind::game_folder) folder_icon(canvas, x + w / 2 - 14, y + 112, edge, raised);
        else if (entry->kind == Kind::pkg_candidate) package_icon(canvas, x + w / 2 - 14, y + 112, edge, raised);
        else file_icon(canvas, x + w / 2 - 14, y + 112, edge, raised);
    }
    char name[name_size], value[64];
    display_name(*entry, meta, name, sizeof(name));
    unsigned ty = y + art_h + 28;
    text(canvas, x + 28, ty, name, 4, white, w - 56);
    ty += 52;
    auto row = [&](const char *label, const char *text_value) {
        text(canvas, x + 28, ty, label, 2, muted);
        text(canvas, x + 220, ty, text_value, 2, white, w - 248);
        ty += 32;
    };
    char drive[32];
    volume_name(current_volume, drive, sizeof(drive));
    row("Location", drive);
    if (entry->kind == Kind::pkg_candidate && meta && model.package.platform) {
        snprintf(value, sizeof(value), "%s package", model.package.platform);
        row("Type", value);
    } else row("Type", entry->kind == Kind::pkg_candidate ? "Package (.pkg)" : entry->kind == Kind::game_folder ?
                "Game folder" : entry->kind == Kind::folder ? "Folder" : "File");
    if (entry->kind == Kind::pkg_candidate || entry->kind == Kind::file) {
        bytes(entry->bytes, value, sizeof(value));
        row("Size", value);
    } else row("Size", "Not measured");
    if (meta && model.metadata.title_id[0]) row("Title ID", model.metadata.title_id);
    if (meta && model.metadata.version[0]) row("Version", model.metadata.version);
    if (meta && model.metadata.required[0]) {
        firmware_text(model.metadata.required, value, sizeof(value));
        row("Needs firmware", value);
    }
    const bool copyable = entry->kind == Kind::pkg_candidate || entry->kind == Kind::file;
    const bool installs = entry->kind == Kind::pkg_candidate && can_install;
    if (copyable && !installs && !ntfs_selected() && ty + 190 < y + h) space_after(canvas, x + 28, ty + 16, w - 56, entry->bytes, "After copy");
    const char *action = installs ? "Install package" : copyable ? "Copy to console" : "Open folder";
    rounded(canvas, x + 28, y + h - 92, w - 56, 64, 14, white);
    pad_glyph(canvas, x + 64, y + h - 60, Glyph::cross, bg, white);
    text(canvas, x + 96, y + h - 70, action, 3, bg, w - 140);
}

void draw_filter_bar(Canvas &canvas, unsigned y, unsigned right) noexcept {
    char drive[32], label[64];
    volume_name(current_volume, drive, sizeof(drive));
    panel(canvas, 96, y, 380, 56, 14, query[0] ? light : edge, surface);
    if (query[0]) snprintf(label, sizeof(label), "Search: %s", query);
    else snprintf(label, sizeof(label), "Options to search");
    text(canvas, 120, y + 20, label, 2, query[0] ? white : muted, 330);
    unsigned x = 496;
    auto chip = [&](const char *value, bool strong) {
        const unsigned w = text_width(strlen(value), 2) + 40;
        if (strong) rounded(canvas, x, y + 4, w, 48, 24, white);
        else panel(canvas, x, y + 4, w, 48, 24, edge, surface);
        text(canvas, x + 20, y + 21, value, 2, strong ? bg : soft);
        x += w + 12;
    };
    chip(drive, true);
    chip(sort_mode ? "Sort: Largest" : "Sort: Name", false);
    if (page == library) chip(grid ? "View: Grid" : "View: List", false);
    char count[40];
    snprintf(count, sizeof(count), "%u %s", visible_count, page == library ? "titles" : "items");
    text_right(canvas, right, y + 21, count, 2, muted);
}

void entry_row(Canvas &canvas, unsigned x, unsigned y, unsigned w, const Entry &entry, bool focused) noexcept {
    if (focused) panel(canvas, x, y, w, 58, 14, light, raised);
    const auto base = focused ? raised : bg;
    if (entry.kind == Kind::folder || entry.kind == Kind::game_folder) folder_icon(canvas, x + 18, y + 15, light, base);
    else if (entry.kind == Kind::pkg_candidate) package_icon(canvas, x + 18, y + 15, green, base);
    else file_icon(canvas, x + 18, y + 15, muted, base);
    text(canvas, x + 64, y + 19, entry.name, 3, white, w - 360);
    const char *kind = entry.kind == Kind::folder ? "Folder" : entry.kind == Kind::game_folder ? "Game folder" :
                       entry.kind == Kind::pkg_candidate ? "Package" : "File";
    text(canvas, x + w - 280, y + 22, kind, 2, muted);
    if (entry.kind == Kind::pkg_candidate || entry.kind == Kind::file) {
        char size[24];
        bytes(entry.bytes, size, sizeof(size));
        text_right(canvas, x + w - 20, y + 22, size, 2, soft);
    }
}

void list_notes(Canvas &canvas, unsigned x, unsigned y) noexcept {
    if (model.listing.error) {
        char error[80];
        snprintf(error, sizeof(error), "Could not read this folder (error %d)", model.listing.error);
        text(canvas, x, y, error, 2, amber);
    } else if (model.listing.limited || model.listing.skipped)
        text(canvas, x, y, model.listing.limited ? "Folder has more entries than can be listed" :
                                                   "Some entries could not be read", 2, amber);
}

void draw_library(Canvas &canvas) noexcept {
    draw_filter_bar(canvas, 140, 1290);
    if (model.scan_revision != work.scan_revision) { text(canvas, 96, 260, "Reading drive...", 4, muted); return; }
    if (!visible_count) {
        text(canvas, 96, 260, query[0] ? "No matches" : "No game folders or packages here", 4, muted);
        text(canvas, 96, 320, "Switch drives on Home or in Files. Circle goes up a folder.", 2, muted);
    }
    if (grid) {
        const auto origin = cursor / cards * cards;
        for (unsigned i = origin; i < visible_count && i - origin < cards; ++i) {
            const unsigned index = i - origin;
            const unsigned x = 96 + index % columns * 296, y = 236 + index / columns * 360;
            const auto &item = model.listing.entries[visible[i]];
            draw_tile(canvas, x, y, 260, item, i == cursor);
            char name[name_size], size[24];
            display_name(item, i == cursor && metadata_ready(item), name, sizeof(name));
            text(canvas, x, y + 278, name, 3, white, 260);
            if (item.kind == Kind::pkg_candidate) bytes(item.bytes, size, sizeof(size));
            else snprintf(size, sizeof(size), "Game folder");
            text(canvas, x, y + 310, size, 2, muted);
        }
    } else {
        const auto origin = cursor / rows * rows;
        for (unsigned i = origin; i < visible_count && i - origin < rows; ++i)
            entry_row(canvas, 96, 236 + (i - origin) * 64, 1194, model.listing.entries[visible[i]], i == cursor);
    }
    list_notes(canvas, 96, 960);
    draw_details(canvas, 1360, 140, 464, 816);
}

void draw_files(Canvas &canvas) noexcept {
    text(canvas, 96, 140, "DRIVES", 2, muted);
    unsigned y = 172;
    for (unsigned i = 0; i < volume_count && y < 880; ++i) {
        if (!model.accessible[i]) continue;
        const bool on = i == current_volume;
        if (on) panel(canvas, 96, y, 320, 88, 16, light, raised);
        else panel(canvas, 96, y, 320, 88, 16, line, bg);
        char name[32], detail[48], free_text[24];
        volume_name(i, name, sizeof(name));
        text(canvas, 120, y + 20, name, 3, white, 272);
        if (model.disks[i].capacity) {
            bytes(model.disks[i].available, free_text, sizeof(free_text));
            snprintf(detail, sizeof(detail), "%s free", free_text);
        } else snprintf(detail, sizeof(detail), "Capacity unavailable");
        text(canvas, 120, y + 54, detail, 2, muted);
        y += 100;
    }

    text(canvas, 456, 140, "FOLDER", 2, muted);
    text(canvas, 456, 168, relative_folder(), 3, white, 600);
    char summary[64];
    snprintf(summary, sizeof(summary), "%u items - %s", visible_count, sort_mode ? "largest first" : "by name");
    text_right(canvas, 1340, 172, summary, 2, muted);
    if (query[0]) {
        char filter[48];
        snprintf(filter, sizeof(filter), "Search: %s", query);
        text_right(canvas, 1340, 142, filter, 2, light);
    }
    text(canvas, 520, 212, "NAME", 2, muted);
    text(canvas, 1060, 212, "TYPE", 2, muted);
    text_right(canvas, 1320, 212, "SIZE", 2, muted);
    if (model.scan_revision != work.scan_revision) text(canvas, 456, 260, "Reading folder...", 3, muted);
    else if (!visible_count) text(canvas, 456, 260, query[0] ? "No matches" : "This folder is empty", 3, muted);
    const auto origin = cursor / rows * rows;
    for (unsigned i = origin; i < visible_count && i - origin < rows; ++i)
        entry_row(canvas, 456, 240 + (i - origin) * 64, 884, model.listing.entries[visible[i]], i == cursor);
    list_notes(canvas, 456, 960);
    draw_details(canvas, 1380, 140, 444, 816);
}

// ---------------------------------------------------------------- Queue
void draw_queue(Canvas &canvas) noexcept {
    const Job *active = nullptr;
    unsigned active_index = 0, waiting = 0;
    std::uint64_t pending = 0;
    for (unsigned i = 0; i < model.job_count; ++i) {
        const auto &job = model.jobs[i];
        if (active_state(job.report.state)) { active = &job; active_index = i; }
        if (!terminal(job.report.state))
            pending += job.report.state == CopyState::waiting || job.report.state == CopyState::verifying
                       ? (job.report.state == CopyState::waiting ? job.report.total : 0)
                       : job.report.total - job.report.processed;
        if (job.report.state == CopyState::waiting) ++waiting;
    }
    constexpr unsigned px = 96, py = 140, pw = 1084, ph = 420;
    panel(canvas, px, py, pw, ph, 24, line, surface);
    if (active && active->install) {
        text(canvas, px + 44, py + 48, "Sending to PS5 installer", 5, white);
        text(canvas, px + 44, py + 148, active->name, 3, soft, pw-88);
    } else if (active) {
        const auto &job = *active;
        const auto ratio = job.report.total ? static_cast<double>(job.report.processed) / job.report.total : 1;
        char eyebrow[64], percent[12], left_text[40];
        snprintf(eyebrow, sizeof(eyebrow), "%s - %u OF %u",
                 job.report.state == CopyState::verifying ? "CHECKING COPY" :
                 job.report.state == CopyState::syncing ? "SAVING COPY" : "COPYING", active_index + 1, model.job_count);
        text(canvas, px + 44, py + 40, eyebrow, 2, light);
        text(canvas, px + 44, py + 72, job.name, 6, white, 700);
        snprintf(percent, sizeof(percent), "%.0f%%", ratio * 100);
        text_right(canvas, px + pw - 44, py + 40, percent, 12, white);
        if (job.average > 0) remaining_text((job.report.total - job.report.processed) / job.average, left_text, sizeof(left_text));
        else snprintf(left_text, sizeof(left_text), "measuring speed");
        text_right(canvas, px + pw - 44, py + 136, left_text, 3, soft);

        // Route: source -> console storage.
        const unsigned ry = py + 190;
        const unsigned from_w = text_width(strlen(job.from), 3) + 40;
        panel(canvas, px + 44, ry, from_w, 76, 14, edge, raised);
        text(canvas, px + 64, ry + 14, "FROM", 2, muted);
        text(canvas, px + 64, ry + 40, job.from, 3, white);
        const char *to = "Console storage";
        const unsigned to_w = text_width(strlen(to), 3) + 40;
        panel(canvas, px + pw - 44 - to_w, ry, to_w, 76, 14, edge, raised);
        text(canvas, px + pw - 24 - to_w, ry + 14, "TO", 2, muted);
        text(canvas, px + pw - 24 - to_w, ry + 40, to, 3, white);
        const unsigned tx = px + 44 + from_w + 24, tw = pw - 88 - from_w - to_w - 48;
        bar(canvas, tx, ry + 32, tw, 14, ratio, job.report.state == CopyState::verifying ? green : blue);
        const unsigned knob = tx + static_cast<unsigned>(tw * (ratio > 1 ? 1 : ratio));
        canvas.circle(knob, ry + 39, 16, light);
        canvas.circle(knob, ry + 39, 11, white);

        char done[24], total[24], value[64];
            auto stat = [&](unsigned column, const char *label, const char *v) {
            constexpr unsigned offsets[] = {0, 400, 640, 880};
            text(canvas, px + 44 + offsets[column], py + 312, label, 2, muted);
            text(canvas, px + 44 + offsets[column], py + 342, v, 3, white, column ? 230 : 380);
        };
        bytes(job.report.processed, done, sizeof(done));
        bytes(job.report.total, total, sizeof(total));
        snprintf(value, sizeof(value), "%s / %s", done, total);
        stat(0, job.report.state == CopyState::verifying ? "Checked" : "Copied", value);
        bytes(static_cast<std::uint64_t>(job.current), done, sizeof(done));
        snprintf(value, sizeof(value), "%s/s", done);
        stat(1, "Speed now", value);
        bytes(static_cast<std::uint64_t>(job.average), done, sizeof(done));
        snprintf(value, sizeof(value), "%s/s", done);
        stat(2, "Average", value);
        clock_text(job.last_time - job.started, value, sizeof(value));
        stat(3, "Elapsed", value);
    } else {
        text(canvas, px + 44, py + 40, "QUEUE", 2, light);
        text(canvas, px + 44, py + 76, waiting ? "Ready to start" : "Queue idle", 7, white);
        char line_text[96];
        if (waiting) snprintf(line_text, sizeof(line_text), "%u waiting. Press Cross to start the queue.", waiting);
        else snprintf(line_text, sizeof(line_text), "Pick a .pkg in Home, Library or Files and press Cross.");
        text(canvas, px + 44, py + 170, line_text, 3, soft, pw - 88);
        text(canvas, px + 44, py + 214, "For NTFS installs, keep DriveManager open while the PS5 reads the package.", 2, muted, pw - 88);
    }

    // Controls row.
    unsigned bx = px;
    const unsigned by = py + ph + 28;
    if (waiting && !model.copying) {
        rounded(canvas, bx, by, 300, 68, 16, white);
        pad_glyph(canvas, bx + 40, by + 34, Glyph::cross, bg, white);
        text(canvas, bx + 74, by + 24, "Start queue", 3, bg);
        bx += 324;
    }
    if (model.copying && active && !active->install) {
        panel(canvas, bx, by, 300, 68, 16, edge, surface);
        pad_glyph(canvas, bx + 40, by + 34, Glyph::circle, white, surface);
        text(canvas, bx + 74, by + 24, "Cancel copy", 3, white);
    }
    char check[48];
    snprintf(check, sizeof(check), "Copy check: %s", model.verify ? "On" : "Off");
    panel(canvas, px + pw - 330, by, 330, 68, 16, line, surface);
    canvas.circle(px + pw - 300, by + 34, 7, model.verify ? green : slate);
    text(canvas, px + pw - 280, by + 24, check, 3, soft);

    // Space once the queue is done.
    const unsigned sy = by + 108;
    panel(canvas, px, sy, pw, 120, 20, line, surface);
    if (pending) space_after(canvas, px + 32, sy + 26, pw - 64, pending, "Console storage after the rest of the queue");
    else text(canvas, px + 32, sy + 48, active ? "Finishing the current copy." :
                                                  "No copies left in the queue.", 2, muted);

    // Job list.
    constexpr unsigned lx = 1220, lw = 604;
    text(canvas, lx, 144, "Jobs", 4, white);
    char summary[64], total_text[24];
    bytes(pending, total_text, sizeof(total_text));
    snprintf(summary, sizeof(summary), "%u waiting - %s to go", waiting, total_text);
    text_right(canvas, lx + lw, 152, summary, 2, muted);
    if (!model.job_count) text(canvas, lx, 210, "Nothing queued yet.", 3, muted);
    const unsigned visible_rows = 7;
    const unsigned origin = cursor >= visible_rows ? cursor - visible_rows + 1 : 0;
    for (unsigned i = origin; i < model.job_count && i - origin < visible_rows; ++i) {
        const auto &job = model.jobs[i];
        const unsigned y = 200 + (i - origin) * 108;
        const bool on = i == cursor;
        if (on) panel(canvas, lx, y, lw, 96, 18, light, raised);
        else panel(canvas, lx, y, lw, 96, 18, line, surface);
        char number[12], detail[96], size[24];
        snprintf(number, sizeof(number), "%u", i + 1);
        text(canvas, lx + 24, y + 36, number, 3, on ? light : muted);
        text(canvas, lx + 72, y + 22, job.name, 3, white, lw - 110);
        bytes(job.report.total, size, sizeof(size));
        snprintf(detail, sizeof(detail), "%s - %s", size, job.report.state == CopyState::failed ?
                 error_text(job.report.error) : state_name(job));
        if (job.install && job.report.state == CopyState::failed)
            snprintf(detail, sizeof(detail), "Install failed (0x%08X)", static_cast<unsigned>(job.report.error));
        text(canvas, lx + 72, y + 56, detail, 2, state_color(job), lw - 110);
        if (active_state(job.report.state) && job.report.total)
            bar(canvas, lx + 72, y + 82, lw - 110, 6,
                static_cast<double>(job.report.processed) / job.report.total);
    }
}

// ---------------------------------------------------------------- Storage analyzer
constexpr Color category_colors[category_count] = {
    color(66,135,255),  // Games
    color(115,221,189), // Packages
    color(176,132,255), // Video
    color(255,184,77),  // Images
    color(255,128,170), // Audio
    color(77,208,225),  // Archives
    color(135,150,176), // Other
};
constexpr Color free_color = color(32,46,68);
constexpr Color system_color = color(70,84,108);

void percent_text(std::uint64_t part, std::uint64_t whole, char *out, std::size_t size) noexcept {
    const double value = whole ? 100.0 * static_cast<double>(part) / static_cast<double>(whole) : 0;
    snprintf(out, size, value > 0 && value < 1 ? "<1%%" : "%.0f%%", value);
}

// Ring chart: slices of `whole`, then the remainder in `rest`.
void donut(Canvas &canvas, unsigned cx, unsigned cy, unsigned outer, unsigned inner,
           const std::uint64_t *parts, const Color *tints, unsigned count, std::uint64_t whole, Color rest) noexcept {
    canvas.ring(cx, cy, outer, inner, 0, 1, rest);
    if (!whole) return;
    double at = 0;
    for (unsigned i = 0; i < count; ++i) {
        const double share = static_cast<double>(parts[i]) / static_cast<double>(whole);
        if (share <= 0) continue;
        const double end = at + share > 1 ? 1 : at + share;
        // A thin gap between slices keeps neighbours readable.
        const double gap = end - at > 0.01 ? 0.002 : 0;
        canvas.ring(cx, cy, outer, inner, static_cast<float>(at), static_cast<float>(end - gap), tints[i]);
        at = end;
    }
}

// Squarified treemap of buckets into the rectangle; returns how many were placed.
struct Tile { unsigned x, y, w, h, index; };
unsigned treemap(const Bucket *items, unsigned count, unsigned x, unsigned y, unsigned w, unsigned h,
                 Tile *tiles) noexcept {
    std::uint64_t total = 0;
    for (unsigned i = 0; i < count; ++i) total += items[i].bytes;
    if (!total) return 0;
    unsigned placed = 0, start = 0;
    double rx = x, ry = y, rw = w, rh = h;
    double remaining = static_cast<double>(total);
    while (start < count && rw >= 4 && rh >= 4 && items[start].bytes) {
        const bool wide = rw >= rh;
        const double side = wide ? rh : rw;
        const double area = rw * rh;
        auto worst = [&](unsigned from, unsigned to, double sum) {
            const double length = sum / remaining * area / side;
            double result = 0;
            for (unsigned i = from; i < to; ++i) {
                const double piece = static_cast<double>(items[i].bytes) / remaining * area / length;
                const double ratio = piece > length ? piece / length : length / piece;
                if (ratio > result) result = ratio;
            }
            return result;
        };
        unsigned end = start + 1;
        double sum = static_cast<double>(items[start].bytes);
        while (end < count && items[end].bytes) {
            const double next = sum + static_cast<double>(items[end].bytes);
            if (worst(start, end + 1, next) > worst(start, end, sum)) break;
            sum = next;
            ++end;
        }
        const double length = sum / remaining * area / side; // Thickness of this strip.
        double offset = 0;
        for (unsigned i = start; i < end; ++i) {
            const double piece = static_cast<double>(items[i].bytes) / sum * side;
            Tile tile{};
            if (wide) tile = {static_cast<unsigned>(rx), static_cast<unsigned>(ry + offset),
                              static_cast<unsigned>(length), static_cast<unsigned>(piece), i};
            else tile = {static_cast<unsigned>(rx + offset), static_cast<unsigned>(ry),
                         static_cast<unsigned>(piece), static_cast<unsigned>(length), i};
            offset += piece;
            if (tile.w >= 3 && tile.h >= 3) tiles[placed++] = tile;
        }
        if (wide) { rx += length; rw -= length; } else { ry += length; rh -= length; }
        remaining -= sum;
        start = end;
        if (remaining <= 0) break;
    }
    return placed;
}

Color bucket_color(const Bucket &bucket, unsigned rank) noexcept {
    constexpr Color folder_tints[] = {color(66,135,255), color(115,221,189), color(176,132,255), color(255,184,77),
                                      color(77,208,225), color(255,128,170), color(140,190,110), color(230,150,90)};
    if (!bucket.folder) return category_colors[categorize(bucket.name)];
    return folder_tints[rank % (sizeof(folder_tints) / sizeof(*folder_tints))];
}

Color darker(Color tint) noexcept {
    const auto v = static_cast<std::uint32_t>(tint);
    const auto r = (v & 0xff) * 3 / 5, g = ((v >> 8) & 0xff) * 3 / 5, b = ((v >> 16) & 0xff) * 3 / 5;
    return static_cast<Color>(0xff000000U | (b << 16) | (g << 8) | r);
}

void draw_drive_cards(Canvas &canvas) noexcept {
    text(canvas, 96, 132, "DRIVES", 2, muted);
    unsigned y = 160;
    for (unsigned i = 0; i < volume_count && y < 900; ++i) {
        if (!model.accessible[i]) continue;
        const auto &disk = model.disks[i];
        const bool on = i == current_volume;
        if (on) focus_ring(canvas, 96, y, 560, 132, 20);
        panel(canvas, 96, y, 560, 132, 20, on ? light : line, on ? raised : surface);
        const std::uint64_t used = disk.capacity > disk.available ? disk.capacity - disk.available : 0;
        const auto ratio = disk.capacity ? static_cast<double>(used) / disk.capacity : 0;
        const Color tint = ratio > .9 ? red : ratio > .75 ? amber : blue;
        canvas.ring(166, y + 66, 46, 32, 0, 1, free_color);
        if (disk.capacity) canvas.ring(166, y + 66, 46, 32, 0, static_cast<float>(ratio), tint);
        char name[32], line_text[64], free_text[24], total[24], pct[12];
        if (disk.capacity) {
            percent_text(used, disk.capacity, pct, sizeof(pct));
            text(canvas, 166 - text_width(strlen(pct), 2) / 2, y + 60, pct, 2, white);
        }
        volume_name(i, name, sizeof(name));
        text(canvas, 236, y + 28, name, 3, white, 400);
        if (disk.capacity) {
            bytes(disk.available, free_text, sizeof(free_text));
            bytes(disk.capacity, total, sizeof(total));
            snprintf(line_text, sizeof(line_text), "%s free of %s", free_text, total);
        } else snprintf(line_text, sizeof(line_text), "Capacity unavailable");
        text(canvas, 236, y + 70, line_text, 2, soft, 400);
        if (model.analysis_volume == i && model.analysis.done && !model.analysis.error)
            text(canvas, 236, y + 98, "Analyzed", 2, green);
        else if (model.analysis_volume == i && model.analysis.running)
            text(canvas, 236, y + 98, "Analyzing...", 2, light);
        y += 152;
    }
}

void draw_storage(Canvas &canvas) noexcept {
    draw_drive_cards(canvas);
    constexpr unsigned x = 720, w = 1104;
    const auto &disk = model.disks[current_volume];
    const auto &a = model.analysis;
    const bool mine = model.analysis_volume == current_volume && (a.running || a.done || a.canceled);
    char name[32], value[24], total[24], line_text[160];
    volume_name(current_volume, name, sizeof(name));
    text(canvas, x, 132, name, 6, white, 620);
    const std::uint64_t used = disk.capacity > disk.available ? disk.capacity - disk.available : 0;
    if (disk.capacity) {
        bytes(disk.available, value, sizeof(value));
        bytes(disk.capacity, total, sizeof(total));
        snprintf(line_text, sizeof(line_text), "%s free", value);
        text_right(canvas, x + w, 128, line_text, 6, white);
        char pct[12];
        percent_text(used, disk.capacity, pct, sizeof(pct));
        snprintf(line_text, sizeof(line_text), "of %s  -  %s used  -  %s", total, pct,
                 disk.filesystem[0] ? disk.filesystem : "file system unknown");
        text_right(canvas, x + w, 184, line_text, 2, muted);
    }

    if (!mine) {
        // Overview before an analysis: used against free, and a call to action.
        const std::uint64_t parts[] = {used};
        const Color tints[] = {blue};
        donut(canvas, x + 210, 470, 200, 128, parts, tints, 1, disk.capacity, free_color);
        if (disk.capacity) {
            char pct[12];
            percent_text(used, disk.capacity, pct, sizeof(pct));
            text(canvas, x + 210 - text_width(strlen(pct), 7) / 2, 440, pct, 7, white);
            text(canvas, x + 210 - text_width(4, 2) / 2, 500, "used", 2, muted);
        }
        swatch(canvas, x + 40, 700, blue, "Used");
        swatch(canvas, x + 200, 700, free_color, "Free", soft);
        panel(canvas, x + 470, 260, w - 470, 420, 24, line, surface);
        text(canvas, x + 510, 300, "See what fills this drive", 4, white, w - 540);
        text(canvas, x + 510, 362, "Analyze walks every folder and shows:", 2, soft, w - 540);
        const char *points[] = {"Space by type: games, packages, video, images, audio, archives",
                                "A map of the biggest folders, sized by how much they hold",
                                "The ten largest files anywhere on the drive"};
        for (unsigned i = 0; i < 3; ++i) {
            canvas.circle(x + 522, 412 + i * 44, 6, category_colors[i]);
            text(canvas, x + 540, 404 + i * 44, points[i], 2, soft, w - 580);
        }
        rounded(canvas, x + 510, 572, 330, 68, 16, white);
        pad_glyph(canvas, x + 550, 606, Glyph::cross, bg, white);
        text(canvas, x + 584, 596, "Analyze drive", 3, bg);
        text(canvas, x + 40, 760, ntfs_selected() ? "On NTFS drives, Analyze covers the folder open in Files." :
             "Large drives can take a few minutes. You can keep using the app.", 2, muted, w - 80);
        return;
    }

    if (a.error) {
        text(canvas, x, 300, "This drive could not be read.", 4, amber);
        return;
    }
    // Category ring with the drive's free space and unscanned (system or unreadable) space.
    std::uint64_t parts[category_count + 2];
    Color tints[category_count + 2];
    unsigned n = 0;
    for (unsigned c = 0; c < category_count; ++c) { parts[n] = a.by_category[c]; tints[n++] = category_colors[c]; }
    const std::uint64_t whole = disk.capacity ? disk.capacity : a.total;
    const std::uint64_t unscanned = used > a.total ? used - a.total : 0;
    if (a.done) { parts[n] = unscanned; tints[n++] = system_color; }
    constexpr unsigned cx = x + 190, cy = 430;
    donut(canvas, cx, cy, 180, 112, parts, tints, n, whole, free_color);
    bytes(a.total, value, sizeof(value));
    text(canvas, cx - text_width(strlen(value), 5) / 2, cy - 30, value, 5, white);
    snprintf(line_text, sizeof(line_text), "%llu files", static_cast<unsigned long long>(a.files));
    text(canvas, cx - text_width(strlen(line_text), 2) / 2, cy + 22, line_text, 2, muted);

    // Legend with bars.
    constexpr unsigned lx = x + 420, lw = w - 420;
    if (a.running) {
        static const char spinner[] = "|/-\\";
        snprintf(line_text, sizeof(line_text), "Analyzing %c  %llu folders so far", spinner[(a.files / 256) % 4],
                 static_cast<unsigned long long>(a.folders));
        text(canvas, lx, 236, line_text, 3, light, lw);
    } else {
        snprintf(line_text, sizeof(line_text), a.canceled ? "Stopped early - partial results" : "Analysis complete");
        text(canvas, lx, 236, line_text, 3, a.canceled ? amber : green, lw);
    }
    std::uint64_t largest_part = 1;
    for (unsigned c = 0; c < category_count; ++c) if (a.by_category[c] > largest_part) largest_part = a.by_category[c];
    unsigned ly = 282;
    for (unsigned c = 0; c < category_count; ++c) {
        char size[24], pct[12], count[24];
        bytes(a.by_category[c], size, sizeof(size));
        percent_text(a.by_category[c], whole, pct, sizeof(pct));
        snprintf(count, sizeof(count), "%u files", a.count_category[c]);
        rounded(canvas, lx, ly + 2, 18, 18, 5, category_colors[c]);
        text(canvas, lx + 32, ly + 2, category_name(c), 2, white);
        text(canvas, lx + 190, ly + 2, size, 2, white);
        text(canvas, lx + 330, ly + 2, pct, 2, soft);
        text(canvas, lx + 410, ly + 2, count, 2, muted);
        bar(canvas, lx + 32, ly + 26, lw - 32, 6, static_cast<double>(a.by_category[c]) / largest_part, category_colors[c]);
        ly += 44;
    }
    if (a.done && unscanned) {
        bytes(unscanned, value, sizeof(value));
        snprintf(line_text, sizeof(line_text), "System or unreadable %s", value);
        swatch(canvas, lx, ly + 2, system_color, line_text, muted);
    }
    if (a.skipped) {
        snprintf(line_text, sizeof(line_text), "%u items could not be read", a.skipped);
        text_right(canvas, x + w, ly + 4, line_text, 2, amber);
    }

    // Treemap of the biggest top-level items, and the largest files.
    constexpr unsigned ty = 660, th = 296, tw = 640;
    text(canvas, x, ty - 36, "Biggest folders", 3, white);
    panel(canvas, x, ty, tw, th, 16, line, surface);
    if (a.done || a.canceled) {
        Tile tiles[top_limit];
        const unsigned count = treemap(a.top, a.top_count > 16 ? 16 : a.top_count, x + 6, ty + 6, tw - 12, th - 12, tiles);
        for (unsigned i = 0; i < count; ++i) {
            const auto &tile = tiles[i];
            const auto &bucket = a.top[tile.index];
            const Color tint = bucket_color(bucket, tile.index);
            rounded(canvas, tile.x + 2, tile.y + 2, tile.w - 4, tile.h - 4, 6, darker(tint));
            canvas.rectangle(tile.x + 2, tile.y + 2, tile.w - 4, tile.h > 10 ? 4 : 1, tint);
            if (tile.w > 70 && tile.h > 46) {
                text(canvas, tile.x + 12, tile.y + 14, bucket.name, 2, white, tile.w - 24);
                bytes(bucket.bytes, value, sizeof(value));
                if (tile.h > 64) text(canvas, tile.x + 12, tile.y + 40, value, 2, soft, tile.w - 24);
            }
        }
        if (!count) text(canvas, x + 24, ty + 24, "Nothing measurable here.", 2, muted);
    } else text(canvas, x + 24, ty + 24, "The map appears when the scan finishes.", 2, muted, tw - 48);

    constexpr unsigned fx = x + tw + 32, fw = w - tw - 32;
    text(canvas, fx, ty - 36, "Largest files", 3, white);
    panel(canvas, fx, ty, fw, th, 16, line, surface);
    const auto top_bytes = a.largest_count ? a.largest[0].bytes : 1;
    for (unsigned i = 0; i < a.largest_count && i < 7; ++i) {
        const auto &file = a.largest[i];
        const unsigned ry = ty + 16 + i * 40;
        const char *base = strrchr(file.name, '/');
        text(canvas, fx + 20, ry, base ? base + 1 : file.name, 2, white, fw - 160);
        bytes(file.bytes, value, sizeof(value));
        text_right(canvas, fx + fw - 20, ry, value, 2, soft);
        bar(canvas, fx + 20, ry + 22, fw - 40, 5, static_cast<double>(file.bytes) / top_bytes,
            category_colors[categorize(file.name)]);
    }
    if (!a.largest_count) text(canvas, fx + 20, ty + 24, "No files yet.", 2, muted);
}

// ---------------------------------------------------------------- Settings
// ---------------------------------------------------------------- payloads page
Color category_tint(const char *category) noexcept {
    if (!strcmp(category, "Loader")) return blue;
    if (!strcmp(category, "Homebrew enabler")) return amber;
    if (!strcmp(category, "Games")) return green;
    if (!strcmp(category, "Network")) return light;
    if (!strcmp(category, "Developer")) return color(196, 160, 255);
    if (!strcmp(category, "Tools")) return color(255, 150, 200);
    return soft;
}

unsigned pill(Canvas &canvas, unsigned x, unsigned y, const char *label, Color tint) noexcept {
    const unsigned w = text_width(strlen(label), 2) + 24;
    rounded(canvas, x, y, w, 30, 15, darker(tint));
    text(canvas, x + 12, y + 8, label, 2, tint);
    return w;
}

// Word-wraps text into lines of at most max_width pixels. Returns the y below the last line.
unsigned wrapped(Canvas &canvas, unsigned x, unsigned y, const char *value, unsigned scale, Color tint,
                 unsigned max_width, unsigned line_height, unsigned max_lines = 6) noexcept {
    const unsigned per_line = (max_width + scale) / (6 * scale);
    char line_text[208];
    unsigned lines = 0;
    while (*value && lines < max_lines) {
        while (*value == ' ') ++value;
        unsigned length = static_cast<unsigned>(strnlen(value, 200));
        if (length > per_line) {
            unsigned cut = per_line;
            while (cut > 0 && value[cut] != ' ') --cut;
            length = cut ? cut : per_line;
        }
        snprintf(line_text, sizeof(line_text), "%.*s", static_cast<int>(length), value);
        text(canvas, x, y, line_text, scale, tint, max_width);
        value += length;
        y += line_height;
        ++lines;
    }
    return y;
}

void draw_payloads(Canvas &canvas) noexcept {
    text(canvas, 96, 132, "Payloads", 6, white);
    char summary[120];
    snprintf(summary, sizeof(summary), "%u on your drives   %u projects   %u added by you", local_count, catalog_count,
             user_repo_count);
    text(canvas, 96, 196, summary, 2, muted);

    // List.
    constexpr unsigned list_x = 96, list_w = 880, top_y = 236, row_h = 60, visible_rows = 12;
    const unsigned first = cursor >= visible_rows ? cursor - visible_rows + 1 : 0;
    for (unsigned r = 0; r < visible_rows && first + r < payload_row_count; ++r) {
        const unsigned i = first + r, y = top_y + r * row_h;
        const auto row = payload_rows[i];
        const bool on = i == cursor;
        if (on) panel(canvas, list_x, y, list_w, row_h - 8, 14, light, raised);
        else if (r % 2 == 0) rounded(canvas, list_x, y, list_w, row_h - 8, 14, surface);
        const char *name = "", *category = "", *status = "";
        Color status_tint = muted, tint = soft;
        char size[24];
        if (row.kind == RowKind::local) {
            const auto &item = local_payloads[row.index];
            name = item.name;
            category = "Ready";
            tint = green;
            bytes(item.size, size, sizeof(size));
            status = size;
            status_tint = soft;
        } else if (row.kind == RowKind::catalog) {
            const auto &entry = catalog[row.index];
            name = entry.name;
            category = entry.category;
            tint = category_tint(category);
            const bool have = local_copy(row.index) != nullptr;
            status = have ? "On a drive" : *entry.file ? "Download" : "Browse";
            status_tint = have ? green : muted;
        } else {
            name = user_repos[row.index];
            category = "Your repo";
            tint = light;
            status = "Added";
        }
        const unsigned pw = pill(canvas, list_x + 18, y + 11, category, tint);
        text(canvas, list_x + 18 + pw + 18, y + 13, name, 3, on ? white : soft, list_w - pw - 220);
        text_right(canvas, list_x + list_w - 22, y + 17, status, 2, status_tint);
    }
    if (payload_row_count > visible_rows) {
        const unsigned track_h = visible_rows * row_h - 8;
        const unsigned thumb = track_h * visible_rows / payload_row_count;
        const unsigned offset = (track_h - thumb) * first / (payload_row_count - visible_rows);
        rounded(canvas, list_x + list_w + 10, top_y, 6, track_h, 3, track);
        rounded(canvas, list_x + list_w + 10, top_y + offset, 6, thumb, 3, slate);
    }

    // Details.
    constexpr unsigned x = 1010, w = 814;
    panel(canvas, x, 126, w, 470, 22, line, surface);
    if (cursor < payload_row_count) {
        const auto row = payload_rows[cursor];
        char repo_line[160], status_text[240];
        const LocalPayload *copy = nullptr;
        const char *title = "", *category = "", *description = "", *repo = nullptr;
        if (row.kind == RowKind::local) {
            copy = &local_payloads[row.index];
            title = copy->name;
            category = "Ready";
            const int match = catalog_match(copy->name);
            if (match >= 0) { repo = catalog[match].repo; description = catalog[match].description; }
            else description = "A payload file found on your drives.";
        } else if (row.kind == RowKind::catalog) {
            const auto &entry = catalog[row.index];
            title = entry.name;
            category = entry.category;
            description = entry.description;
            repo = entry.repo;
            copy = local_copy(row.index);
        } else {
            title = user_repos[row.index];
            category = "Your repo";
            repo = user_repos[row.index];
            description = "Added by you. Check its releases page for payload files.";
        }
        text(canvas, x + 36, 158, title, 5, white, w - 72);
        pill(canvas, x + 36, 222, category, row.kind == RowKind::local ? green :
                                            row.kind == RowKind::user ? light : category_tint(category));
        unsigned y = 276;
        if (repo) {
            snprintf(repo_line, sizeof(repo_line), "github.com/%s/releases", repo);
            text(canvas, x + 36, y, repo_line, 2, light, w - 72);
            y += 40;
        }
        y = wrapped(canvas, x + 36, y, description, 3, soft, w - 72, 34, 3) + 14;
        if (copy) {
            char size[24];
            bytes(copy->size, size, sizeof(size));
            snprintf(status_text, sizeof(status_text), "Found %s (%s)", copy->path + strlen(DM_VOLUME_ROOT), size);
            canvas.circle(x + 44, y + 9, 7, green);
            wrapped(canvas, x + 62, y, status_text, 2, green, w - 100, 28, 2);
            snprintf(status_text, sizeof(status_text), "Cross sends it to the loader on port %u.", loader_ports[loader_port_index]);
            text(canvas, x + 36, 540, status_text, 2, white, w - 72);
        } else if (row.kind == RowKind::user) {
            wrapped(canvas, x + 36, y, "Download a payload from it on a phone or PC, then put it in a payloads "
                    "folder on a USB drive or upload it over FTP.", 2, muted, w - 72, 28, 3);
            text(canvas, x + 36, 540, "Cross removes it from your list.", 2, white, w - 72);
        } else {
            wrapped(canvas, x + 36, y, "Not on your drives yet. This build cannot download over HTTPS, so get the "
                    "release on a phone or PC, then put it in a payloads folder on a USB drive or upload it over FTP.",
                    2, muted, w - 72, 28, 4);
            text(canvas, x + 36, 540, "Release notes say which firmware each version supports.", 2, amber, w - 72);
        }
    }

    // Loader port.
    panel(canvas, x, 616, w, 150, 22, line, surface);
    static const char *const loader_names[] = {"elfldr", "etaHEN loader", "Exploit loader"};
    text(canvas, x + 36, 640, "Send to", 2, muted);
    char port_text[16];
    snprintf(port_text, sizeof(port_text), "%u", loader_ports[loader_port_index]);
    const unsigned pw = text(canvas, x + 36, 674, port_text, 6, white);
    text(canvas, x + 36 + pw + 24, 694, loader_names[loader_port_index], 3, soft);
    pad_glyph(canvas, x + w - 220, 700, Glyph::square, muted, surface);
    text(canvas, x + w - 192, 690, "Switch port", 2, muted);

    // FTP.
    const bool running = ftp_running(), web = web_running();
    panel(canvas, x, 786, w, 190, 22, running || web ? green : line, surface);
    canvas.circle(x + 46, 818, 8, running || web ? green : slate);
    text(canvas, x + 66, 810, running ? "FTP server is on" : web ? "Upload page is on" : "FTP and upload page are off",
         3, white);
    if (running) {
        char where[80];
        snprintf(where, sizeof(where), "ftp://%s:%u", ftp_address[0] ? ftp_address : "<console IP>", ftp_port());
        text(canvas, x + 36, 856, where, 4, green, w - 72);
        text(canvas, x + 36, 912, "Upload payloads to /download0/DriveManager/payloads,", 2, muted, w - 72);
        text(canvas, x + 36, 940, "then press Options here to look again.", 2, muted, w - 72);
    } else if (web_running()) {
        char where[80];
        snprintf(where, sizeof(where), "http://%s:%u", ftp_address[0] ? ftp_address : "<console IP>", web_port());
        text(canvas, x + 36, 856, where, 4, green, w - 72);
        text(canvas, x + 36, 912, "Open it in a phone or PC browser on the same network;", 2, muted, w - 72);
        text(canvas, x + 36, 940, "payloads sent there show up here.", 2, muted, w - 72);
    } else {
        wrapped(canvas, x + 36, 856, "Turn on the FTP server or the phone upload page in Settings to send payloads "
                "and packages straight to the console.", 2, muted, w - 72, 30, 3);
    }
}

// ---------------------------------------------------------------- apps page
void draw_apps(Canvas &canvas) noexcept {
    text(canvas, 96, 132, "Apps", 6, white);
    char summary[120], size[24];
    std::uint64_t total = 0;
    unsigned saved = 0;
    for (unsigned i = 0; i < installed_count; ++i) {
        total += installed[i].bytes;
        if (installed[i].has_backup) ++saved;
    }
    bytes(total, size, sizeof(size));
    if (apps_scanning && !apps_loaded) snprintf(summary, sizeof(summary), "Looking for installed apps...");
    else snprintf(summary, sizeof(summary), "%u installed   %s   %u with a save backup", installed_count, size, saved);
    text(canvas, 96, 196, summary, 2, muted);

    constexpr unsigned list_x = 96, list_w = 880, top_y = 236, row_h = 60, visible_rows = 12;
    if (apps_loaded && !installed_count) {
        panel(canvas, list_x, top_y, list_w, 220, 22, line, surface);
        text(canvas, list_x + 36, top_y + 40, "No installed apps were found", 3, white);
        wrapped(canvas, list_x + 36, top_y + 92, "DriveManager reads /user/app, which needs the console's homebrew "
                "access. Load your homebrew enabler, then press Options to look again.", 2, muted, list_w - 72, 30, 3);
    }
    const unsigned first = cursor >= visible_rows ? cursor - visible_rows + 1 : 0;
    std::uint64_t largest = 1;
    for (unsigned i = 0; i < installed_count; ++i) if (installed[i].bytes > largest) largest = installed[i].bytes;
    for (unsigned r = 0; r < visible_rows && first + r < installed_count; ++r) {
        const unsigned i = first + r, y = top_y + r * row_h;
        const auto &app = installed[i];
        const bool on = i == cursor;
        if (on) panel(canvas, list_x, y, list_w, row_h - 8, 14, light, raised);
        else if (r % 2 == 0) rounded(canvas, list_x, y, list_w, row_h - 8, 14, surface);
        const unsigned pw = pill(canvas, list_x + 18, y + 11, app.ps4 ? "PS4" : "PS5", app.ps4 ? amber : blue);
        text(canvas, list_x + 18 + pw + 18, y + 13, app.title, 3, on ? white : soft, list_w - pw - 300);
        bytes(app.bytes, size, sizeof(size));
        text_right(canvas, list_x + list_w - 22, y + 10, size, 2, soft);
        // Size bar relative to the largest app.
        bar(canvas, list_x + list_w - 142, y + 34, 120, 6, double(app.bytes) / double(largest), app.ps4 ? amber : blue);
        if (app.has_backup) canvas.circle(list_x + list_w - 160, y + 26, 6, green);
    }
    if (installed_count > visible_rows) {
        const unsigned track_h = visible_rows * row_h - 8;
        const unsigned thumb = track_h * visible_rows / installed_count;
        const unsigned offset = (track_h - thumb) * first / (installed_count - visible_rows);
        rounded(canvas, list_x + list_w + 10, top_y, 6, track_h, 3, track);
        rounded(canvas, list_x + list_w + 10, top_y + offset, 6, thumb, 3, slate);
    }

    constexpr unsigned x = 1010, w = 814;
    panel(canvas, x, 126, w, 520, 22, line, surface);
    if (cursor < installed_count) {
        const auto &app = installed[cursor];
        char line_text[160];
        text(canvas, x + 36, 158, app.title, 5, white, w - 72);
        unsigned px = x + 36;
        px += pill(canvas, px, 222, app.ps4 ? "PS4" : "PS5", app.ps4 ? amber : blue) + 12;
        px += pill(canvas, px, 222, app.id, soft) + 12;
        if (app.version[0]) pill(canvas, px, 222, app.version, soft);
        bytes(app.bytes, size, sizeof(size));
        snprintf(line_text, sizeof(line_text), "%s installed", size);
        text(canvas, x + 36, 282, line_text, 4, white);
        canvas.circle(x + 46, 362, 7, app.has_save ? green : slate);
        text(canvas, x + 64, 354, app.has_save ? "Save data on this console" : "No save data found", 2, soft);
        canvas.circle(x + 46, 398, 7, app.has_backup ? green : slate);
        snprintf(line_text, sizeof(line_text), app.has_backup ? "Backup in %s" : "No backup in %s",
                 backup_root + strlen(DM_VOLUME_ROOT));
        text(canvas, x + 64, 390, line_text, 2, soft, w - 100);
        wrapped(canvas, x + 36, 450, "Backups are plain copies of the save folders. They restore on this console "
                "and account; they do not move saves to another console.", 2, muted, w - 72, 28, 3);
        text(canvas, x + 36, 590, "Close the game before restoring its saves.", 2, amber, w - 72);
    }

    panel(canvas, x, 666, w, 310, 22, line, surface);
    text(canvas, x + 36, 692, "Where backups go", 3, white);
    wrapped(canvas, x + 36, 744, "Backups go to DriveManager/saves on the first connected USB drive, or to "
            "/download0/DriveManager/saves when there is none. Each title keeps its latest backup; a new one replaces "
            "it only after it finishes.", 2, muted, w - 72, 30, 5);
    if (apps_scanning) text(canvas, x + 36, 924, "Refreshing the list...", 2, light);
}

void draw_settings(Canvas &canvas) noexcept {
    text(canvas, 96, 150, "Settings", 7, white);
    text(canvas, 96, 228, "Changes apply right away", 2, muted);
    text(canvas, 96, 256, "and are kept for next time.", 2, muted);

    struct Row { const char *label; const char *detail; };
    constexpr Row items[setting_count] = {
        {"Check copies after finishing", "Re-reads both files and compares every byte. Adds about the copy time."},
        {"Keep free space", "Blocks copies that would leave less than this free on console storage."},
        {"Sort lists by", "Applies to Home, Library and Files. Square also switches it there."},
        {"Library view", "Triangle also switches it in Library."},
        {"Save activity log", "Writes installs, copies and file actions to log.txt next to your copies."},
        {"FTP server", "Port 2121. Browse and upload from a PC or phone on the same network."},
        {"Phone upload page", "Port 8090. Send payloads and packages from any web browser."},
        {"Copy destination", "Copies, settings, the log and uploaded payloads are saved here."},
    };
    constexpr unsigned x = 560, w = 1264, step = 106, h = 94;
    for (unsigned i = 0; i < setting_count; ++i) {
        const unsigned y = 126 + i * step;
        const bool on = i == setting_cursor;
        if (on) focus_ring(canvas, x, y, w, h, 18);
        panel(canvas, x, y, w, h, 18, on ? light : line, on ? raised : surface);
        text(canvas, x + 32, y + 18, items[i].label, 3, white);
        text(canvas, x + 32, y + 58, items[i].detail, 2, muted, w - 320);
        const unsigned right = x + w - 32;
        if (i == 0 || i == 4 || i == 5 || i == 6) {
            const bool value_on = i == 0 ? model.verify : i == 4 ? logging : i == 5 ? ftp_enabled : web_enabled;
            rounded(canvas, right - 72, y + 28, 72, 38, 19, value_on ? blue : edge);
            canvas.circle(value_on ? right - 19 : right - 53, y + 47, 14, white);
            if ((i == 5 && ftp_enabled) || (i == 6 && web_enabled)) {
                char where[80];
                snprintf(where, sizeof(where), "%s://%s:%u", i == 5 ? "ftp" : "http",
                         ftp_address[0] ? ftp_address : "<console IP>", i == 5 ? ftp_port() : web_port());
                text_right(canvas, right - 96, y + 36, where, 2, green);
            }
            continue;
        }
        char value[48];
        if (i == 1) {
            if (reserve_options[reserve_index]) snprintf(value, sizeof(value), "%u GB", reserve_options[reserve_index]);
            else snprintf(value, sizeof(value), "Off");
        } else if (i == 2) snprintf(value, sizeof(value), sort_mode ? "Largest first" : "Name");
        else if (i == 3) snprintf(value, sizeof(value), grid ? "Grid" : "List");
        else snprintf(value, sizeof(value), "/download0/DriveManager");
        if (i == 7) { text_right(canvas, right, y + 36, value, 2, soft); continue; }
        const auto vw = text_width(strlen(value), 3);
        text(canvas, right - vw - 34, y + 34, value, 3, white);
        if (on) {
            text(canvas, right - vw - 64, y + 34, "<", 3, light);
            text(canvas, right - 15, y + 34, ">", 3, light);
        }
    }
    text(canvas, 96, 320, "Not in this build:", 2, muted);
    text(canvas, 96, 348, "keeping the console awake", 2, muted);
    text(canvas, 96, 376, "during copies.", 2, muted);
}

// ---------------------------------------------------------------- dialogs
void draw_dialog(Canvas &canvas) noexcept {
    constexpr unsigned x = 410, y = 300, w = 1100, h = 420;
    rounded(canvas, x - 12, y - 12, w + 24, h + 24, 32, bg);
    panel(canvas, x, y, w, h, 24, light, raised, 3);
    auto button = [&](unsigned bx, unsigned width, Glyph glyph, const char *label, bool primary) {
        if (primary) rounded(canvas, bx, y + h - 104, width, 68, 16, white);
        else panel(canvas, bx, y + h - 104, width, 68, 16, edge, surface);
        pad_glyph(canvas, bx + 40, y + h - 70, glyph, primary ? bg : white, primary ? white : surface);
        text(canvas, bx + 74, y + h - 80, label, 3, primary ? bg : white);
        return bx + width + 24;
    };
    if (menu) {
        const auto *entry = selected_entry();
        text(canvas, x + 48, y + 36, "Actions", 5, white);
        if (entry) text(canvas, x + 48, y + 92, entry->name, 2, muted, w - 96);
        for (unsigned i = 0; i < menu_count; ++i) {
            const unsigned ry = y + 126 + i * 46;
            if (i == menu_cursor) rounded(canvas, x + 36, ry - 8, w - 72, 42, 10, white);
            text(canvas, x + 60, ry + 2, menu_items[i].label, 3, i == menu_cursor ? bg : soft);
        }
        return;
    }
    if (app_confirm != AppConfirm::none && cursor < installed_count) {
        const auto &app = installed[cursor];
        const bool restore = app_confirm == AppConfirm::restore;
        text(canvas, x + 48, y + 44, restore ? "Restore saves?" : "Uninstall this app?", 5, white);
        text(canvas, x + 48, y + 120, app.title, 3, soft, w - 96);
        text(canvas, x + 48, y + 180, restore ? "Save files with the same names are replaced by the backup. Close the game first." :
             "The app is removed from the console. Its save data is kept.", 2, amber, w - 96);
        text(canvas, x + 48, y + 214, restore ? "Saves only work on the console and account they were made on." :
             "You can install it again from its package.", 2, muted, w - 96);
        const unsigned next = button(x + 48, restore ? 260 : 300, Glyph::cross, restore ? "Restore" : "Uninstall", true);
        button(next, 220, Glyph::circle, "Back", false);
        return;
    }
    if (delete_confirm && delete_repo) {
        text(canvas, x + 48, y + 44, "Remove this repo?", 5, white);
        if (cursor < payload_row_count && payload_rows[cursor].kind == RowKind::user)
            text(canvas, x + 48, y + 120, user_repos[payload_rows[cursor].index], 3, soft, w - 96);
        text(canvas, x + 48, y + 180, "It is taken off your list. Payload files on your drives are kept.", 2, muted, w - 96);
        const unsigned next = button(x + 48, 260, Glyph::cross, "Remove", true);
        button(next, 220, Glyph::circle, "Back", false);
        return;
    }
    if (delete_confirm) {
        const auto *entry = selected_entry();
        text(canvas, x + 48, y + 44, "Delete for good?", 5, white);
        if (entry) text(canvas, x + 48, y + 120, entry->name, 3, soft, w - 96);
        text(canvas, x + 48, y + 180, entry && (entry->kind == Kind::folder || entry->kind == Kind::game_folder) ?
             "The folder and everything inside it will be removed. This cannot be undone." :
             "The file will be removed. This cannot be undone.", 2, amber, w - 96);
        const unsigned next = button(x + 48, 260, Glyph::cross, "Delete", true);
        button(next, 220, Glyph::circle, "Back", false);
        return;
    }
    if (typing != Typing::none) {
        text(canvas, x + 48, y + 36, typing == Typing::rename ? "Rename" : typing == Typing::repo ?
             "Add a GitHub repo" : "New folder name", 5, white);
        if (typing == Typing::repo) text(canvas, x + 600, y + 52, "owner/name", 3, muted);
        panel(canvas, x + 48, y + 108, w - 96, 76, 16, light, surface);
        text(canvas, x + 76, y + 132, typed[0] ? typed : " ", 4, white, w - 160);
        char strip[16];
        for (int k = -5; k <= 5; ++k) {
            const unsigned size = typing_alphabet_size();
            const unsigned index = (type_cursor + size + static_cast<unsigned>(k + 5) - 5) % size;
            const unsigned cx = x + 48 + static_cast<unsigned>(k + 5) * 64;
            const char letter = typing_alphabet()[index];
            snprintf(strip, sizeof(strip), "%c", letter == ' ' ? '_' : letter);
            if (!k) rounded(canvas, cx, y + 210, 56, 56, 12, white);
            text(canvas, cx + 16, y + 224, strip, 4, k ? muted : bg);
        }
        text(canvas, x + 48, y + 290, "Left/Right letter   Up/Down jump   Cross add   Square delete", 2, muted);
        text(canvas, x + 48, y + 324, "Options save   Circle cancel   (_ is a space)", 2, muted);
        return;
    }
    if (confirm && pending_install) {
        text(canvas, x + 48, y + 44, "Install this package?", 5, white);
        text(canvas, x + 48, y + 112, pending_name, 3, soft, w - 96);
        text(canvas, x + 48, y + 168, "It is added to the Queue. Start the Queue to send it to the PS5 installer.", 2, soft, w - 96);
        text(canvas, x + 48, y + 204, "Keep the drive connected and DriveManager open while the PS5 reads it.", 2, muted, w - 96);
        unsigned next = button(x + 48, 320, Glyph::cross, "Add to queue", true);
        if (!ntfs_selected()) next = button(next, 300, Glyph::square, "Copy instead", false);
        button(next, 220, Glyph::circle, "Back", false);
        return;
    }
    if (confirm) {
        const bool ok = fits(pending_bytes);
        text(canvas, x + 48, y + 44, "Copy to console storage?", 5, white);
        text(canvas, x + 48, y + 112, pending_name, 3, soft, w - 96);
        space_after(canvas, x + 48, y + 168, w - 96, pending_bytes, "Console storage after copy");
        if (!ok) text(canvas, x + 48, y + 268, model.reserve_bytes ? "This would go below your free-space setting." :
                                                                    "There is not enough free space.", 3, amber);
        else text(canvas, x + 48, y + 268, "Saved to /download0/DriveManager. Nothing is installed.", 2, muted);
        unsigned bx = x + 48;
        if (ok) {
            rounded(canvas, bx, y + h - 104, 320, 68, 16, white);
            pad_glyph(canvas, bx + 40, y + h - 70, Glyph::cross, bg, white);
            text(canvas, bx + 74, y + h - 80, "Add to queue", 3, bg);
            bx += 344;
        }
        panel(canvas, bx, y + h - 104, 220, 68, 16, edge, surface);
        pad_glyph(canvas, bx + 40, y + h - 70, Glyph::circle, white, surface);
        text(canvas, bx + 74, y + h - 80, "Back", 3, white);
    } else {
        text(canvas, x + 48, y + 44, "Search names", 5, white);
        panel(canvas, x + 48, y + 120, w - 96, 84, 16, edge, surface);
        text(canvas, x + 76, y + 146, query[0] ? query : "Type with Cross", 4, query[0] ? white : muted);
        const char letter[2] = {alphabet[search_cursor], 0};
        text(canvas, x + 48, y + 244, "Letter", 2, muted);
        text(canvas, x + 140, y + 236, "<", 4, light);
        rounded(canvas, x + 180, y + 222, 64, 60, 12, white);
        text(canvas, x + 200, y + 238, letter, 4, bg);
        text(canvas, x + 264, y + 236, ">", 4, light);
        text(canvas, x + 48, y + h - 70, "Left/Right letter   Cross add   Square delete   Circle done", 2, muted);
    }
}

void draw(Canvas &canvas) noexcept {
    pthread_mutex_lock(&mutex);
    canvas.clear(bg);
    switch (page) {
    case home: draw_home(canvas); break;
    case library: draw_library(canvas); break;
    case files: draw_files(canvas); break;
    case queue_page: draw_queue(canvas); break;
    case storage_page: draw_storage(canvas); break;
    case payloads_page: draw_payloads(canvas); break;
    case apps_page: draw_apps(canvas); break;
    default: draw_settings(canvas); break;
    }
    draw_header(canvas);
    if (!worker_ready) text(canvas, 96, 120, "Storage worker unavailable", 2, amber);
    static constexpr Hint home_hints[] = {face(Glyph::cross, "Install / open"), face(Glyph::triangle, "Details"),
                                          key("Left Right", "Titles"), key("Up Down", "Drive")};
    static constexpr Hint library_hints[] = {face(Glyph::cross, "Install / open"), face(Glyph::triangle, "Grid / list"),
                                             face(Glyph::square, "Sort"), key("Options", "Search"), face(Glyph::circle, "Up")};
    static constexpr Hint file_hints[] = {face(Glyph::cross, "Open"), face(Glyph::triangle, "Actions"),
                                          key("Left Right", "Drive"), face(Glyph::square, "Sort"),
                                          key("Options", "Search"), face(Glyph::circle, "Up")};
    static constexpr Hint queue_hints[] = {face(Glyph::cross, "Start"), face(Glyph::circle, "Cancel"),
                                           face(Glyph::square, "Move up"), face(Glyph::triangle, "Remove")};
    static constexpr Hint storage_hints[] = {key("Up Down", "Drive"), face(Glyph::cross, "Analyze"),
                                             face(Glyph::circle, "Stop"), face(Glyph::square, "Open in Files")};
    static constexpr Hint payload_hints[] = {face(Glyph::cross, "Send / remove"), face(Glyph::square, "Port"),
                                             face(Glyph::triangle, "Add repo"), key("Options", "Look again")};
    static constexpr Hint app_hints[] = {face(Glyph::cross, "Back up saves"), face(Glyph::square, "Restore"),
                                         face(Glyph::triangle, "Uninstall"), key("Options", "Refresh")};
    static constexpr Hint settings_hints[] = {key("Up Down", "Choose"), face(Glyph::cross, "Change"), key("Left Right", "Adjust")};
    static constexpr Hint dialog_hints[] = {face(Glyph::cross, "Confirm"), face(Glyph::circle, "Back")};
    const bool dialog = confirm || search || menu || delete_confirm || typing != Typing::none ||
                        app_confirm != AppConfirm::none;
    if (dialog) draw_footer(canvas, dialog_hints, 2);
    else switch (page) {
    case home: draw_footer(canvas, home_hints, 4); break;
    case library: draw_footer(canvas, library_hints, 5); break;
    case files: draw_footer(canvas, file_hints, 6); break;
    case queue_page: draw_footer(canvas, queue_hints, 4); break;
    case storage_page: draw_footer(canvas, storage_hints, 4); break;
    case payloads_page: draw_footer(canvas, payload_hints, 4); break;
    case apps_page: draw_footer(canvas, app_hints, 4); break;
    default: draw_footer(canvas, settings_hints, 3); break;
    }
    draw_message(canvas);
    if (dialog) draw_dialog(canvas);
    pthread_mutex_unlock(&mutex);
}

} // namespace

int main() {
    // Settings and the log live next to copies in the app's private storage.
    mkdir(destination, 0700);
    const auto saved = load_settings(settings_file);
    model.verify = saved.verify;
    reserve_index = saved.reserve_index;
    model.reserve_bytes = reserve_options[reserve_index] * gigabyte;
    sort_mode = saved.sort_mode;
    grid = saved.grid;
    logging = saved.logging;
    log_open(logging ? log_file : nullptr);
    log_line("DriveManager 0.2.2 started");
    mkdir(payload_folder, 0700);
    ftp_enabled = saved.ftp;
    if (ftp_enabled) apply_ftp();
    web_enabled = saved.web;
    if (web_enabled) apply_web();
    request_scan();
    pthread_t thread{};
    worker_ready = pthread_create(&thread, nullptr, worker, nullptr) == 0;
    ps5::demo::run(draw, update);
}
