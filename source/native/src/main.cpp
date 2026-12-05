// SPDX-License-Identifier: GPL-3.0-or-later
#include "artwork.hpp"
#include "controller.hpp"
#include "demo_renderer.hpp"
#include "storage.hpp"
#ifdef DM_NATIVE_NTFS
#include "ntfs.h"
int submit_ntfs_package(const char *path,const char *title);
#endif

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <strings.h>
#include <sys/stat.h>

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
constexpr const char *tab_names[] = {"Home", "Library", "Files", "Queue", "Storage"};
constexpr unsigned page_count = 6;          // The five tabs plus Settings.
constexpr unsigned queue_limit = 20;
constexpr unsigned rows = 11;               // File and list rows per screen.
constexpr unsigned columns = 4, cards = 8;  // Library grid.
constexpr std::uint64_t gigabyte = 1000ULL * 1000 * 1000;
constexpr unsigned reserve_options[] = {0, 10, 25, 50, 100};
constexpr unsigned reserve_count = sizeof(reserve_options) / sizeof(*reserve_options);
constexpr unsigned setting_count = 5;

enum Page { home, library, files, queue_page, storage_page, settings };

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

struct Model {
    Storage disks[volume_count];
    bool accessible[volume_count];
    Listing listing;
    Metadata metadata;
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
bool confirm = false;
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
#ifdef DM_NATIVE_NTFS
            if (job->install) {
                report.error = submit_ntfs_package(job->path, job->name);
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
        if (selected != request.selection_revision) {
            Metadata meta{};
            Image image{};
            if (request.title_path[0]) {
                char path[path_size];
                metadata(request.title_path, meta);
                if (artwork(request.title_path, true, path)) image = load_png(path);
                if (!image.pixels && artwork(request.title_path, false, path)) image = load_png(path);
            }
            pthread_mutex_lock(&mutex);
            if (work.selection_revision == request.selection_revision) {
                release(model.artwork);
                model.artwork = image;
                model.metadata = meta;
                model.selection_revision = request.selection_revision;
                model.changed = true;
            } else release(image);
            pthread_mutex_unlock(&mutex);
            selected = request.selection_revision;
        }
        if (!job) (void)sceKernelUsleep(50000);
    }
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
    return entry.kind == Kind::game_folder && model.selection_revision == work.selection_revision;
}

void select_art() noexcept {
    char path[path_size]{};
    if (const auto *entry = selected_entry())
        if (entry->kind == Kind::game_folder && !child_path(folder, entry->name, path)) path[0] = '\0';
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

void enqueue() noexcept {
    bool install = false;
#ifdef DM_NATIVE_NTFS
    install = usbntfs_path(pending_path);
#endif
    for (unsigned i = 0; i < model.job_count; ++i) {
        const auto &job = model.jobs[i];
        if (job.install == install && (install ? strcmp(job.path, pending_path) : strcmp(job.name, pending_name)) == 0 && job.report.state != CopyState::failed &&
            job.report.state != CopyState::canceled) {
            snprintf(message, sizeof(message), "A copy with that name is already in the queue");
            return;
        }
    }
    if (model.job_count == queue_limit) {
        snprintf(message, sizeof(message), "Queue is full. Remove waiting copies to free slots.");
        return;
    }
    if (!install && !fits(pending_bytes)) {
        snprintf(message, sizeof(message), "Not added: not enough free space for this copy");
        return;
    }
    auto &job = model.jobs[model.job_count++];
    job = {};
    job.install = install;
    snprintf(job.path, sizeof(job.path), "%s", pending_path);
    snprintf(job.name, sizeof(job.name), "%s", pending_name);
    volume_name(current_volume, job.from, sizeof(job.from));
    job.report.state = CopyState::waiting;
    job.report.total = pending_bytes;
    snprintf(message, sizeof(message), "Added to the queue. Start it from Queue.");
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
        confirm = true;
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
    default: break;
    }
}

bool update() noexcept {
    const auto raw_buttons = poll_controller();
    static std::uint32_t queued_buttons = 0;
    queued_buttons |= raw_buttons;
    const bool pad_ready = controller_ready();
    if (pthread_mutex_trylock(&mutex) != 0) return false;
    const auto pressed = queued_buttons;
    queued_buttons = 0;
    const bool data_changed = model.changed;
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
    if (lists_entries()) rebuild_list();

    if (confirm) {
        if (pressed & circle) confirm = false;
        else if (pressed & cross) { confirm = false; enqueue(); }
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
        if (page == library && (pressed & triangle)) grid = !grid;
        if (pressed & options) search = true;
        if (pressed & square) { sort_mode = 1 - sort_mode; request_scan(); }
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
        if (pressed & cross) set_page(files);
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

    unsigned x = 520;
    x += key_badge(canvas, x, 39, "L1", bg) + 14;
    for (unsigned i = 0; i < 5; ++i) {
        const auto width = text_width(strlen(tab_names[i]), 3);
        unsigned count = 0;
        if (i == queue_page) count = waiting_jobs();
        char number[12];
        snprintf(number, sizeof(number), "%u", count);
        const unsigned extra = count ? text_width(strlen(number), 2) + 30 : 0;
        const unsigned pill = width + 48 + extra;
        if (page == i) rounded(canvas, x, 30, pill, 52, 26, white);
        text(canvas, x + 24, 46, tab_names[i], 3, page == i ? bg : soft);
        if (count) {
            rounded(canvas, x + 24 + width + 12, 43, extra - 12, 26, 13, badge_blue);
            text(canvas, x + 24 + width + 21, 49, number, 2, white);
        }
        x += pill + 8;
    }
    key_badge(canvas, x + 6, 39, "R1", bg);

    canvas.circle(1494, 56, 6, pad_was_ready ? green : amber);
    text(canvas, 1512, 49, pad_was_ready ? "Controller ready" : "No controller", 2, soft);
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
    text_right(canvas, 1824, 1031, "BUILD 0.1.2", 2, muted);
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
        if (copyable) {
            if (fits(entry->bytes)) chip("Fits on console storage", green, color(46,99,86), color(15,40,40));
            else chip("Not enough free space", amber, color(110,80,35), color(40,30,15));
        }

        const char *action = copyable ? (ntfs_selected() ? "Install package" : "Copy to console storage") : "Open in Files";
        const unsigned aw = text_width(strlen(action), 3) + 112;
        focus_ring(canvas, 96, 372, aw, 72, 16);
        rounded(canvas, 96, 372, aw, 72, 16, white);
        pad_glyph(canvas, 136, 408, Glyph::cross, bg, white);
        text(canvas, 172, 398, action, 3, bg);
        const unsigned dx = 96 + aw + 24;
        panel(canvas, dx, 372, 230, 72, 16, edge, surface);
        pad_glyph(canvas, dx + 40, 408, Glyph::triangle, white, surface);
        text(canvas, dx + 74, 398, "Details", 3, white);
        if (copyable) space_after(canvas, 96, 478, 640, entry->bytes, "Console storage after copy");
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
    row("Type", entry->kind == Kind::pkg_candidate ? "Package (.pkg)" : entry->kind == Kind::game_folder ?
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
    if (copyable && !ntfs_selected() && ty + 190 < y + h) space_after(canvas, x + 28, ty + 16, w - 56, entry->bytes, "After copy");
    const char *action = copyable ? (ntfs_selected() ? "Install package" : "Copy to console") : "Open folder";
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

// ---------------------------------------------------------------- Storage
void draw_storage(Canvas &canvas) noexcept {
    unsigned y = 140;
    for (unsigned i = 0; i < volume_count && y < 900; ++i) {
        if (!model.accessible[i]) continue;
        const auto &disk = model.disks[i];
        const bool on = i == current_volume;
        if (on) focus_ring(canvas, 96, y, 560, 120, 18);
        panel(canvas, 96, y, 560, 120, 18, on ? light : line, on ? raised : surface);
        char name[32], free_text[24], detail[64];
        volume_name(i, name, sizeof(name));
        text(canvas, 124, y + 24, name, 3, white, 300);
        if (disk.capacity) {
            bytes(disk.available, free_text, sizeof(free_text));
            snprintf(detail, sizeof(detail), "%s free", free_text);
            text_right(canvas, 628, y + 26, detail, 2, soft);
            bar(canvas, 124, y + 70, 504, 12, 1.0 - static_cast<double>(disk.available) / disk.capacity);
        } else text(canvas, 124, y + 70, "Capacity unavailable", 2, muted);
        y += 140;
    }

    constexpr unsigned x = 720, w = 1104;
    const auto &disk = model.disks[current_volume];
    char name[32], value[24], total[24], line_text[128];
    volume_name(current_volume, name, sizeof(name));
    text(canvas, x, 140, name, 6, white, 640);
    snprintf(line_text, sizeof(line_text), "%s  -  %s", disk.filesystem[0] ? disk.filesystem : "unknown",
             current_volume == destination_volume ? "copy destination" : current_volume == 0 ? "app files, read-only" : "copy source");
    text(canvas, x, 196, line_text, 2, muted);
    if (!disk.capacity) { text(canvas, x, 280, "Capacity unavailable for this drive.", 3, muted); return; }
    bytes(disk.available, value, sizeof(value));
    bytes(disk.capacity, total, sizeof(total));
    snprintf(line_text, sizeof(line_text), "%s free", value);
    text_right(canvas, x + w, 134, line_text, 7, white);
    const auto used = disk.capacity - (disk.available < disk.capacity ? disk.available : disk.capacity);
    snprintf(line_text, sizeof(line_text), "of %s - %.0f%% used", total, 100.0 * used / disk.capacity);
    text_right(canvas, x + w, 196, line_text, 2, muted);

    // Breakdown of the scanned folder against the drive's used space.
    std::uint64_t packages = 0, others = 0;
    unsigned biggest[5]{entry_limit, entry_limit, entry_limit, entry_limit, entry_limit};
    const bool scanned = model.scan_revision == work.scan_revision;
    if (scanned) for (unsigned i = 0; i < model.listing.count; ++i) {
        const auto &entry = model.listing.entries[i];
        if (entry.kind == Kind::pkg_candidate) {
            packages += entry.bytes;
            for (unsigned j = 0; j < 5; ++j) {
                if (biggest[j] != entry_limit && entry.bytes <= model.listing.entries[biggest[j]].bytes) continue;
                for (unsigned shift = 4; shift > j; --shift) biggest[shift] = biggest[shift - 1];
                biggest[j] = i;
                break;
            }
        } else if (entry.kind == Kind::file) others += entry.bytes;
    }
    // Sparse or compressed files can report more bytes than the drive uses; clamp to it.
    if (packages > used) packages = used;
    if (packages + others > used) others = used - packages;
    const auto rest = used - packages - others;
    const unsigned by = 252, bh = 32;
    rounded(canvas, x, by, w, bh, 12, track);
    unsigned bx = x;
    auto segment = [&](std::uint64_t amount, Color tint) {
        const auto px = static_cast<unsigned>(static_cast<double>(w) * amount / disk.capacity);
        if (!px) return;
        if (bx == x) rounded(canvas, bx, by, px < 24 ? 24 : px, bh, 12, tint);
        else canvas.rectangle(bx, by, px, bh, tint);
        bx += px;
    };
    segment(packages, blue);
    segment(others, light);
    segment(rest, slate);
    char p[24], o[24], r[24], legend[64];
    bytes(packages, p, sizeof(p));
    bytes(others, o, sizeof(o));
    bytes(rest, r, sizeof(r));
    snprintf(legend, sizeof(legend), "Packages here %s", p);
    swatch(canvas, x, by + 52, blue, legend);
    snprintf(legend, sizeof(legend), "Other files here %s", o);
    swatch(canvas, x + 340, by + 52, light, legend);
    snprintf(legend, sizeof(legend), "Rest of drive %s", r);
    swatch(canvas, x + 700, by + 52, slate, legend);
    snprintf(line_text, sizeof(line_text), "\"Here\" is %s on this drive. Subfolder sizes are not counted.", relative_folder());
    text(canvas, x, by + 92, line_text, 2, muted, w);

    const unsigned ly = 420;
    panel(canvas, x, ly, w, 520, 22, line, surface);
    text(canvas, x + 32, ly + 30, "Biggest packages here", 3, white);
    text_right(canvas, x + w - 32, ly + 34, "Cross opens this drive in Files", 2, muted);
    if (!scanned) { text(canvas, x + 32, ly + 92, "Reading folder...", 2, muted); return; }
    if (biggest[0] == entry_limit) {
        text(canvas, x + 32, ly + 92, "No .pkg files in this folder.", 3, muted);
        return;
    }
    const auto largest = model.listing.entries[biggest[0]].bytes;
    for (unsigned j = 0; j < 5 && biggest[j] != entry_limit; ++j) {
        const auto &entry = model.listing.entries[biggest[j]];
        const unsigned ry = ly + 86 + j * 84;
        package_icon(canvas, x + 32, ry + 6, green, surface);
        char display[name_size], size[24];
        display_name(entry, false, display, sizeof(display));
        text(canvas, x + 80, ry, display, 3, white, 700);
        bytes(entry.bytes, size, sizeof(size));
        text_right(canvas, x + w - 32, ry + 2, size, 3, soft);
        bar(canvas, x + 80, ry + 36, w - 112, 8, largest ? static_cast<double>(entry.bytes) / largest : 0);
    }
}

// ---------------------------------------------------------------- Settings
void draw_settings(Canvas &canvas) noexcept {
    text(canvas, 96, 150, "Settings", 7, white);
    text(canvas, 96, 228, "Changes apply right away.", 2, muted);
    text(canvas, 96, 256, "They reset when DriveManager", 2, muted);
    text(canvas, 96, 284, "closes.", 2, muted);

    struct Row { const char *label; const char *detail; };
    constexpr Row items[setting_count] = {
        {"Check copies after finishing", "Re-reads both files and compares every byte. Adds about the copy time."},
        {"Keep free space", "Blocks copies that would leave less than this free on console storage."},
        {"Sort lists by", "Applies to Home, Library and Files. Square also switches it there."},
        {"Library view", "Triangle also switches it in Library."},
        {"Copy destination", "Copies are saved here. Nothing is installed or overwritten."},
    };
    constexpr unsigned x = 560, w = 1264;
    for (unsigned i = 0; i < setting_count; ++i) {
        const unsigned y = 140 + i * 128;
        const bool on = i == setting_cursor;
        if (on) focus_ring(canvas, x, y, w, 108, 18);
        panel(canvas, x, y, w, 108, 18, on ? light : line, on ? raised : surface);
        text(canvas, x + 32, y + 26, items[i].label, 3, white);
        text(canvas, x + 32, y + 66, items[i].detail, 2, muted, w - 320);
        const unsigned right = x + w - 32;
        if (i == 0) {
            rounded(canvas, right - 72, y + 36, 72, 38, 19, model.verify ? blue : edge);
            canvas.circle(model.verify ? right - 19 : right - 53, y + 55, 14, white);
            continue;
        }
        char value[48];
        if (i == 1) {
            if (reserve_options[reserve_index]) snprintf(value, sizeof(value), "%u GB", reserve_options[reserve_index]);
            else snprintf(value, sizeof(value), "Off");
        } else if (i == 2) snprintf(value, sizeof(value), sort_mode ? "Largest first" : "Name");
        else if (i == 3) snprintf(value, sizeof(value), grid ? "Grid" : "List");
        else snprintf(value, sizeof(value), "/download0/DriveManager");
        if (i == 4) { text_right(canvas, right, y + 44, value, 2, soft); continue; }
        const auto vw = text_width(strlen(value), 3);
        text(canvas, right - vw - 34, y + 42, value, 3, white);
        if (on) {
            text(canvas, right - vw - 64, y + 42, "<", 3, light);
            text(canvas, right - 15, y + 42, ">", 3, light);
        }
    }
    text(canvas, 560, 800, "Not available in this build:", 2, muted);
    text(canvas, 560, 828, "keeping the console awake during copies. The runtime has no power API.", 2, muted);
}

// ---------------------------------------------------------------- dialogs
void draw_dialog(Canvas &canvas) noexcept {
    constexpr unsigned x = 410, y = 300, w = 1100, h = 420;
    rounded(canvas, x - 12, y - 12, w + 24, h + 24, 32, bg);
    panel(canvas, x, y, w, h, 24, light, raised, 3);
    if (confirm) {
#ifdef DM_NATIVE_NTFS
        if (usbntfs_path(pending_path)) {
            text(canvas,x+48,y+44,"Queue package install?",5,white);
            text(canvas,x+48,y+130,pending_name,3,soft,w-96);
            text(canvas,x+48,y+210,"Keep the drive connected and DriveManager open during installation.",2,soft,w-96);
            text(canvas,x+48,y+310,"Cross: add to Queue    Circle: back",3,light);
            return;
        }
#endif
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
    default: draw_settings(canvas); break;
    }
    draw_header(canvas);
    if (!worker_ready) text(canvas, 96, 120, "Storage worker unavailable", 2, amber);
    static constexpr Hint home_hints[] = {face(Glyph::cross, "Copy / open"), face(Glyph::triangle, "Details"),
                                          key("Left Right", "Titles"), key("Up Down", "Drive")};
    static constexpr Hint library_hints[] = {face(Glyph::cross, "Copy / open"), face(Glyph::triangle, "Grid / list"),
                                             face(Glyph::square, "Sort"), key("Options", "Search"), face(Glyph::circle, "Up")};
    static constexpr Hint file_hints[] = {face(Glyph::cross, "Open / copy"), key("Left Right", "Drive"),
                                          face(Glyph::square, "Sort"), key("Options", "Search"), face(Glyph::circle, "Up")};
    static constexpr Hint queue_hints[] = {face(Glyph::cross, "Start"), face(Glyph::circle, "Cancel"),
                                           face(Glyph::square, "Move up"), face(Glyph::triangle, "Remove")};
    static constexpr Hint storage_hints[] = {key("Up Down", "Drive"), face(Glyph::cross, "Open in Files")};
    static constexpr Hint settings_hints[] = {key("Up Down", "Choose"), face(Glyph::cross, "Change"), key("Left Right", "Adjust")};
    static constexpr Hint dialog_hints[] = {face(Glyph::cross, "Confirm"), face(Glyph::circle, "Back")};
    if (confirm || search) draw_footer(canvas, dialog_hints, 2);
    else switch (page) {
    case home: draw_footer(canvas, home_hints, 4); break;
    case library: draw_footer(canvas, library_hints, 5); break;
    case files: draw_footer(canvas, file_hints, 5); break;
    case queue_page: draw_footer(canvas, queue_hints, 4); break;
    case storage_page: draw_footer(canvas, storage_hints, 2); break;
    default: draw_footer(canvas, settings_hints, 3); break;
    }
    draw_message(canvas);
    if (confirm || search) draw_dialog(canvas);
    pthread_mutex_unlock(&mutex);
}

} // namespace

int main() {
    request_scan();
    pthread_t thread{};
    worker_ready = pthread_create(&thread, nullptr, worker, nullptr) == 0;
    ps5::demo::run(draw, update);
}
