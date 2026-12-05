#pragma once

#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#ifdef __cplusplus
extern "C" {
#endif

/* App-local USB filesystem; these are not kernel mounts. */
int usbntfs_path(const char *path);
int usbntfs_fd(int fd);
size_t usbntfs_roots(char (*roots)[48], size_t capacity);
int usbntfs_present(const char *path);
void usbntfs_reap_idle(void);
int usbntfs_stat(const char *path, struct stat *st);
int usbntfs_statvfs(const char *path, struct statvfs *st);
typedef struct usbntfs_dir usbntfs_dir_t;
usbntfs_dir_t *usbntfs_opendir(const char *path);
const char *usbntfs_readdir_name(usbntfs_dir_t *dir);
int usbntfs_closedir(usbntfs_dir_t *dir);
int usbntfs_open(const char *path, int flags);
int usbntfs_close(int fd);
int usbntfs_fstat(int fd, struct stat *st);
ssize_t usbntfs_read(int fd, void *data, size_t size);
ssize_t usbntfs_pread(int fd, void *data, size_t size, off_t offset);

#ifdef __cplusplus
}
#endif
