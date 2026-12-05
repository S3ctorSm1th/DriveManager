// SPDX-License-Identifier: GPL-3.0-or-later
// Functions the app needs that the bundled libc.prx does not export.
//
// The app's libc imports are served by sce_module/libc.prx, which exports a fixed list of
// symbols (native/tooling/native/runtime/api-surface.txt). An import missing from that list
// stops the console from starting the app. Defining these here keeps them inside eboot.bin.
// scripts/check-imports.py fails the build if a libc import outside the list comes back.
#ifdef __PROSPERO__
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int getdents(int fd, char *buffer, int size); // libkernel

// Kept internal by native/tooling/native/app-symbols.map: the module converter accepts
// imports only, no exports. The attribute documents intent; the PS5 target ignores it.
#define LOCAL __attribute__((visibility("hidden")))

struct _dirdesc {
    int fd;
    int position, length;
    _Alignas(8) char buffer[16384];
};

LOCAL DIR *fdopendir(int fd) {
    DIR *dir = calloc(1, sizeof(*dir));
    if (!dir) { errno = ENOMEM; return NULL; }
    dir->fd = fd;
    return dir;
}

LOCAL DIR *opendir(const char *path) {
    const int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return NULL;
    DIR *dir = fdopendir(fd);
    if (!dir) close(fd);
    return dir;
}

LOCAL struct dirent *readdir(DIR *dir) {
    for (;;) {
        if (dir->position >= dir->length) {
            const int count = getdents(dir->fd, dir->buffer, (int)sizeof(dir->buffer));
            if (count <= 0) return NULL;
            dir->length = count;
            dir->position = 0;
        }
        struct dirent *entry = (struct dirent *)(dir->buffer + dir->position);
        if (entry->d_reclen == 0 || dir->position + entry->d_reclen > dir->length) {
            dir->length = 0; // Malformed record: stop rather than read past the buffer.
            return NULL;
        }
        dir->position += entry->d_reclen;
        if (entry->d_fileno) return entry;
    }
}

LOCAL void rewinddir(DIR *dir) {
    lseek(dir->fd, 0, SEEK_SET);
    dir->position = dir->length = 0;
}

LOCAL int dirfd(DIR *dir) { return dir->fd; }

LOCAL int closedir(DIR *dir) {
    const int result = close(dir->fd);
    free(dir);
    return result;
}

LOCAL char *strcasestr(const char *haystack, const char *needle) {
    const size_t n = strlen(needle);
    if (!n) return (char *)haystack;
    for (; *haystack; ++haystack)
        if (!strncasecmp(haystack, needle, n)) return (char *)haystack;
    return NULL;
}

// Referenced by the NTFS library. Its log output is switched off in ntfs.c, so these streams
// are never written to; they only have to exist for the app to load.
LOCAL FILE *__stdoutp;
LOCAL FILE *__stderrp;

// xorshift64*: the NTFS library uses random() only for new identifiers, which this
// read-only reader never creates.
static uint64_t random_state = 0x9E3779B97F4A7C15ULL;
LOCAL void srandom(unsigned long seed) { random_state = seed ? seed : 0x9E3779B97F4A7C15ULL; }
LOCAL long random(void) {
    random_state ^= random_state >> 12;
    random_state ^= random_state << 25;
    random_state ^= random_state >> 27;
    return (long)((random_state * 0x2545F4914F6CDD1DULL) >> 33);
}
#else
typedef int ps5_runtime_unused; // Host builds use the system C library.
#endif
