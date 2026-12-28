#include "syscalls.h"

long stubid_syscall0(long n) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n) : "rcx", "r11", "memory");
    return ret;
}
long stubid_syscall1(long n, long a1) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n), "D"(a1) : "rcx", "r11", "memory");
    return ret;
}
long stubid_syscall2(long n, long a1, long a2) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2) : "rcx", "r11", "memory");
    return ret;
}
long stubid_syscall3(long n, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
    return ret;
}
long stubid_syscall6(long n, long a1, long a2, long a3, long a4, long a5, long a6) {
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    register long r9  __asm__("r9")  = a6;
    __asm__ volatile ("syscall" : "=a"(ret)
        : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory");
    return ret;
}

stubid_ssize_t sys_read(int fd, void *buf, size_t count) { return (stubid_ssize_t)stubid_syscall3(SYS_read, (long)fd, (long)buf, (long)count); }
stubid_ssize_t sys_write(int fd, const void *buf, size_t count) { return (stubid_ssize_t)stubid_syscall3(SYS_write, (long)fd, (long)buf, (long)count); }
int sys_open(const char *path, int flags, int mode) { return (int)stubid_syscall3(SYS_open, (long)path, (long)flags, (long)mode); }
int sys_close(int fd) { return (int)stubid_syscall1(SYS_close, (long)fd); }
long sys_lseek(int fd, long offset, int whence) { return stubid_syscall3(SYS_lseek, (long)fd, (long)offset, (long)whence); }
int sys_stat(const char *path, struct stubid_stat *st) { return (int)stubid_syscall2(SYS_stat, (long)path, (long)st); }
int sys_fstat(int fd, struct stubid_stat *st) { return (int)stubid_syscall2(SYS_fstat, (long)fd, (long)st); }
int sys_lstat(const char *path, struct stubid_stat *st) { return (int)stubid_syscall2(SYS_lstat, (long)path, (long)st); }
int sys_newfstatat(int dirfd, const char *path, struct stubid_stat *st, int flags) { return (int)stubid_syscall6(SYS_newfstatat, (long)dirfd, (long)path, (long)st, (long)flags, 0, 0); }
int sys_dup(int oldfd) { return (int)stubid_syscall1(SYS_dup, (long)oldfd); }
int sys_dup2(int oldfd, int newfd) { return (int)stubid_syscall2(SYS_dup2, (long)oldfd, (long)newfd); }
int sys_fcntl(int fd, int cmd, long arg) { return (int)stubid_syscall3(SYS_fcntl, (long)fd, (long)cmd, (long)arg); }
long sys_getcwd(char *buf, size_t size) { return stubid_syscall2(SYS_getcwd, (long)buf, (long)size); }
int sys_chdir(const char *path) { return (int)stubid_syscall1(SYS_chdir, (long)path); }
int sys_mkdir(const char *path, int mode) { return (int)stubid_syscall2(SYS_mkdir, (long)path, (long)mode); }
int sys_rmdir(const char *path) { return (int)stubid_syscall1(SYS_rmdir, (long)path); }
int sys_unlink(const char *path) { return (int)stubid_syscall1(SYS_unlink, (long)path); }
int sys_readlink(const char *path, char *buf, size_t bufsiz) { return (int)stubid_syscall3(SYS_readlink, (long)path, (long)buf, (long)bufsiz); }
int sys_access(const char *path, int mode) { return (int)stubid_syscall2(21, (long)path, (long)mode); }
int sys_ioctl(int fd, unsigned long req, void *arg) { return (int)stubid_syscall3(SYS_ioctl, (long)fd, (long)req, (long)arg); }
int sys_getdents64(int fd, void *dirp, size_t count) { return (int)stubid_syscall3(SYS_getdents64, (long)fd, (long)dirp, (long)count); }
int sys_openat(int dirfd, const char *path, int flags, int mode) { return (int)stubid_syscall6(SYS_openat, (long)dirfd, (long)path, (long)flags, (long)mode, 0, 0); }
void *sys_mmap(void *addr, size_t len, int prot, int flags, int fd, long off) {
    long r = stubid_syscall6(SYS_mmap, (long)addr, (long)len, (long)prot, (long)flags, (long)fd, (long)off);
    return (void *)r;
}
long sys_brk(void *addr) { return stubid_syscall1(SYS_brk, (long)addr); }
stubid_pid_t sys_getpid(void) { return (stubid_pid_t)stubid_syscall0(SYS_getpid); }
int sys_nanosleep(const void *req, void *rem) { return (int)stubid_syscall2(SYS_nanosleep, (long)req, (long)rem); }
int sys_gettimeofday(void *tv, void *tz) { return (int)stubid_syscall2(SYS_gettimeofday, (long)tv, (long)tz); }
long sys_time(long *t) { return stubid_syscall1(SYS_time, (long)t); }
int sys_clock_gettime(int clk, void *ts) { return (int)stubid_syscall2(SYS_clock_gettime, (long)clk, (long)ts); }
int sys_sched_yield(void) { return (int)stubid_syscall0(SYS_sched_yield); }
int sys_kill(stubid_pid_t pid, int sig) { return (int)stubid_syscall2(SYS_kill, (long)pid, (long)sig); }
int sys_uname(struct stubid_utsname *buf) { return (int)stubid_syscall1(SYS_uname, (long)buf); }
int sys_truncate(const char *path, long length) { return (int)stubid_syscall2(SYS_truncate, (long)path, (long)length); }
int sys_rename(const char *oldpath, const char *newpath) { return (int)stubid_syscall2(SYS_rename, (long)oldpath, (long)newpath); }
int sys_getuid(void) { return (int)stubid_syscall0(SYS_getuid); }
int sys_getgid(void) { return (int)stubid_syscall0(SYS_getgid); }
int sys_geteuid(void) { return (int)stubid_syscall0(SYS_geteuid); }
int sys_getegid(void) { return (int)stubid_syscall0(SYS_getegid); }
stubid_pid_t sys_getppid(void) { return (stubid_pid_t)stubid_syscall0(SYS_getppid); }
int sys_sync(void) { return (int)stubid_syscall0(SYS_sync); }
int sys_reboot(unsigned long magic1, unsigned long magic2, unsigned long cmd, void *arg) { return (int)stubid_syscall6(SYS_reboot, (long)magic1, (long)magic2, (long)cmd, (long)arg, 0, 0); }
int sys_mkdirat(int dirfd, const char *path, int mode) { return (int)stubid_syscall3(SYS_mkdirat, (long)dirfd, (long)path, (long)mode); }
int sys_unlinkat(int dirfd, const char *path, int flags) { return (int)stubid_syscall3(SYS_unlinkat, (long)dirfd, (long)path, (long)flags); }
int sys_renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath) { return (int)stubid_syscall6(SYS_renameat, (long)olddirfd, (long)oldpath, (long)newdirfd, (long)newpath, 0, 0); }
void sys_exit(int status) { (void)stubid_syscall1(SYS_exit, (long)status); for (;;) __asm__ volatile ("hlt"); }
void sys_exit_group(int status) { (void)stubid_syscall1(SYS_exit_group, (long)status); for (;;) __asm__ volatile ("hlt"); }
long sys_arch_prctl(int code, unsigned long addr) { return stubid_syscall2(SYS_arch_prctl, (long)code, (long)addr); }
