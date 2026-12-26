#pragma once
#include <stdint.h>
#include <stddef.h>
#include "sched.h"

/* Linux-compatible open flags (minimal set) */
#define O_RDONLY    0x0000
#define O_WRONLY    0x0001
#define O_RDWR      0x0002
#define O_ACCMODE   0x0003
#define O_CREAT     0x0040
#define O_TRUNC     0x0200
#define O_APPEND    0x0400
#define O_DIRECTORY 0x10000

#define SEEK_SET_L 0
#define SEEK_CUR_L 1
#define SEEK_END_L 2

void fd_init_std(struct process *p);
void fd_clone_std(struct process *dst, struct process *src);
int fd_open(struct process *p, const char *path, int flags);
int fd_close(struct process *p, int fd);
void fd_close_all(struct process *p);
int64_t fd_read(struct process *p, int fd, void *buf, size_t count);
int64_t fd_write(struct process *p, int fd, const void *buf, size_t count);
int64_t fd_lseek(struct process *p, int fd, int64_t offset, int whence);
int64_t fd_getdents64(struct process *p, int fd, void *dirp, size_t count);
