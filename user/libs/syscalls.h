#ifndef STUBID_SYSCALLS_H
#define STUBID_SYSCALLS_H

#include <stdint.h>
#include <stddef.h>

/*
 * StubidOS Linux x86-64 syscall ABI (current kernel implementation).
 *
 * Calling convention:
 *   rax = syscall number
 *   rdi = arg1, rsi = arg2, rdx = arg3, r10 = arg4, r8 = arg5, r9 = arg6
 *   return in rax (>= 0 success, negative -errno on error)
 *   clobbered by syscall instruction: rcx, r11
 */

typedef long stubid_ssize_t;
typedef long stubid_pid_t;

/* Syscall numbers (Linux x86-64) */
#define SYS_read       0
#define SYS_write      1
#define SYS_open       2
#define SYS_close      3
#define SYS_lseek      8
#define SYS_mmap       9
#define SYS_brk        12
#define SYS_getpid     39
#define SYS_exit       60
#define SYS_arch_prctl 158
#define SYS_getdents64 217
#define SYS_exit_group 231
#define SYS_openat     257

/* Common errno values returned by current kernel */
#define STUBID_EBADF   9
#define STUBID_EFAULT  14
#define STUBID_ENOMEM  12
#define STUBID_EINVAL  22
#define STUBID_ENOENT  2
#define STUBID_EMFILE  24
#define STUBID_ESPIPE  29
#define STUBID_ENOSYS  38

/* open flags (Linux-compatible) */
#define O_RDONLY    0x0000
#define O_WRONLY    0x0001
#define O_RDWR      0x0002
#define O_ACCMODE   0x0003
#define O_CREAT     0x0040
#define O_TRUNC     0x0200
#define O_APPEND    0x0400
#define O_DIRECTORY 0x10000

/* lseek whence */
#define SEEK_SET  0
#define SEEK_CUR  1
#define SEEK_END  2

/* Raw syscall wrappers */
long stubid_syscall0(long n);
long stubid_syscall1(long n, long a1);
long stubid_syscall2(long n, long a1, long a2);
long stubid_syscall3(long n, long a1, long a2, long a3);
long stubid_syscall6(long n, long a1, long a2, long a3, long a4, long a5, long a6);

/* Typed wrappers */
stubid_ssize_t sys_read(int fd, void *buf, size_t count);
stubid_ssize_t sys_write(int fd, const void *buf, size_t count);
int sys_open(const char *path, int flags, int mode);
int sys_close(int fd);
long sys_lseek(int fd, long offset, int whence);
void *sys_mmap(void *addr, size_t len, int prot, int flags, int fd, long off); /* stub: -ENOMEM */
long sys_brk(void *addr);                                            /* stub: returns 0 */
stubid_pid_t sys_getpid(void);
void sys_exit(int status) __attribute__((noreturn));
void sys_exit_group(int status) __attribute__((noreturn));
long sys_arch_prctl(int code, unsigned long addr);                   /* stub: returns 0 */
int sys_getdents64(int fd, void *dirp, size_t count);
int sys_openat(int dirfd, const char *path, int flags, int mode);

#endif /* STUBID_SYSCALLS_H */
