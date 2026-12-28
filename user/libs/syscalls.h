#ifndef STUBID_SYSCALLS_H
#define STUBID_SYSCALLS_H

#include <stdint.h>
#include <stddef.h>

/*
 * StubidOS Linux x86-64 syscall ABI (v0).
 *
 * Calling convention:
 *   rax = syscall number
 *   rdi = arg1, rsi = arg2, rdx = arg3, r10 = arg4, r8 = arg5, r9 = arg6
 *   return in rax (>= 0 success, negative -errno on error)
 *   clobbered by syscall instruction: rcx, r11
 */

typedef long stubid_ssize_t;
typedef long stubid_pid_t;
typedef long long stubid_off_t;

/* Syscall numbers (Linux x86-64 subset) */
#define SYS_read        0
#define SYS_write       1
#define SYS_open        2
#define SYS_close       3
#define SYS_stat        4
#define SYS_fstat       5
#define SYS_lstat       6
#define SYS_lseek       8
#define SYS_mmap        9
#define SYS_brk         12
#define SYS_ioctl       16
#define SYS_dup         32
#define SYS_dup2        33
#define SYS_nanosleep   35
#define SYS_getpid      39
#define SYS_exit        60
#define SYS_gettimeofday 96
#define SYS_time        201
#define SYS_clock_gettime 228
#define SYS_sched_yield 24
#define SYS_kill        62
#define SYS_uname       63
#define SYS_fcntl       72
#define SYS_truncate    76
#define SYS_getcwd      79
#define SYS_chdir       80
#define SYS_rename      82
#define SYS_mkdir       83
#define SYS_rmdir       84
#define SYS_unlink      87
#define SYS_readlink    89
#define SYS_getuid      102
#define SYS_getgid      104
#define SYS_geteuid     107
#define SYS_getegid     108
#define SYS_getppid     110
#define SYS_sync        162
#define SYS_reboot      169
#define SYS_arch_prctl  158
#define SYS_getdents64  217
#define SYS_exit_group  231
#define SYS_openat      257
#define SYS_mkdirat     258
#define SYS_newfstatat  262
#define SYS_unlinkat    263
#define SYS_renameat    264

/* errno (Linux-compatible) */
#define STUBID_EPERM    1
#define STUBID_ENOENT   2
#define STUBID_ESRCH    3
#define STUBID_EIO      5
#define STUBID_EBADF    9
#define STUBID_EAGAIN   11
#define STUBID_ENOMEM   12
#define STUBID_EACCES   13
#define STUBID_EFAULT   14
#define STUBID_EEXIST   17
#define STUBID_ENOTDIR  20
#define STUBID_EISDIR   21
#define STUBID_EINVAL   22
#define STUBID_EMFILE   24
#define STUBID_ENOTTY   25
#define STUBID_ESPIPE   29
#define STUBID_EROFS    30
#define STUBID_ENOSYS   38
#define STUBID_ENOTEMPTY 39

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

/* fcntl */
#define F_DUPFD  0
#define F_GETFD  1
#define F_SETFD  2
#define F_GETFL  3
#define F_SETFL  4

#define AT_FDCWD (-100)

/* Minimal Linux x86_64 struct stat (144 bytes). */
struct stubid_stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t __pad0;
    uint64_t st_rdev;
    int64_t  st_size;
    int64_t  st_blksize;
    int64_t  st_blocks;
    uint64_t st_atime;
    uint64_t st_atime_nsec;
    uint64_t st_mtime;
    uint64_t st_mtime_nsec;
    uint64_t st_ctime;
    uint64_t st_ctime_nsec;
    int64_t  __unused[3];
};

struct stubid_dirent64 {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[];
};

#define DT_UNKNOWN 0
#define DT_REG     8
#define DT_DIR     4

struct stubid_utsname {
    char sysname[65];
    char nodename[65];
    char release[65];
    char version[65];
    char machine[65];
    char domainname[65];
};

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
int sys_stat(const char *path, struct stubid_stat *st);
int sys_fstat(int fd, struct stubid_stat *st);
int sys_lstat(const char *path, struct stubid_stat *st);
int sys_newfstatat(int dirfd, const char *path, struct stubid_stat *st, int flags);
int sys_dup(int oldfd);
int sys_dup2(int oldfd, int newfd);
int sys_fcntl(int fd, int cmd, long arg);
long sys_getcwd(char *buf, size_t size);
int sys_chdir(const char *path);
int sys_mkdir(const char *path, int mode);
int sys_rmdir(const char *path);
int sys_unlink(const char *path);
int sys_readlink(const char *path, char *buf, size_t bufsiz);
int sys_access(const char *path, int mode);
int sys_ioctl(int fd, unsigned long req, void *arg);
int sys_getdents64(int fd, void *dirp, size_t count);
int sys_openat(int dirfd, const char *path, int flags, int mode);
void *sys_mmap(void *addr, size_t len, int prot, int flags, int fd, long off); /* stub: -ENOMEM */
long sys_brk(void *addr);                                            /* stub: returns 0 */
stubid_pid_t sys_getpid(void);
int sys_nanosleep(const void *req, void *rem);
int sys_gettimeofday(void *tv, void *tz);
long sys_time(long *t);
int sys_clock_gettime(int clk, void *ts);
int sys_sched_yield(void);
int sys_kill(stubid_pid_t pid, int sig);
int sys_uname(struct stubid_utsname *buf);
int sys_truncate(const char *path, long length);
int sys_rename(const char *oldpath, const char *newpath);
int sys_getuid(void);
int sys_getgid(void);
int sys_geteuid(void);
int sys_getegid(void);
stubid_pid_t sys_getppid(void);
int sys_sync(void);
int sys_reboot(unsigned long magic1, unsigned long magic2, unsigned long cmd, void *arg);
int sys_mkdirat(int dirfd, const char *path, int mode);
int sys_unlinkat(int dirfd, const char *path, int flags);
int sys_renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath);
void sys_exit(int status) __attribute__((noreturn));
void sys_exit_group(int status) __attribute__((noreturn));
long sys_arch_prctl(int code, unsigned long addr);

#endif /* STUBID_SYSCALLS_H */
