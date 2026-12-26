#include "syscalls.h"

long stubid_syscall0(long n) {
    long ret;
    __asm__ volatile ("syscall"
        : "=a"(ret)
        : "a"(n)
        : "rcx", "r11", "memory");
    return ret;
}

long stubid_syscall1(long n, long a1) {
    long ret;
    __asm__ volatile ("syscall"
        : "=a"(ret)
        : "a"(n), "D"(a1)
        : "rcx", "r11", "memory");
    return ret;
}

long stubid_syscall2(long n, long a1, long a2) {
    long ret;
    __asm__ volatile ("syscall"
        : "=a"(ret)
        : "a"(n), "D"(a1), "S"(a2)
        : "rcx", "r11", "memory");
    return ret;
}

long stubid_syscall3(long n, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile ("syscall"
        : "=a"(ret)
        : "a"(n), "D"(a1), "S"(a2), "d"(a3)
        : "rcx", "r11", "memory");
    return ret;
}

long stubid_syscall6(long n, long a1, long a2, long a3, long a4, long a5, long a6) {
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    register long r9  __asm__("r9")  = a6;
    __asm__ volatile ("syscall"
        : "=a"(ret)
        : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory");
    return ret;
}

stubid_ssize_t sys_read(int fd, void *buf, size_t count) {
    return (stubid_ssize_t)stubid_syscall3(SYS_read, (long)fd, (long)buf, (long)count);
}

stubid_ssize_t sys_write(int fd, const void *buf, size_t count) {
    return (stubid_ssize_t)stubid_syscall3(SYS_write, (long)fd, (long)buf, (long)count);
}

int sys_open(const char *path, int flags, int mode) {
    return (int)stubid_syscall3(SYS_open, (long)path, (long)flags, (long)mode);
}

int sys_close(int fd) {
    return (int)stubid_syscall1(SYS_close, (long)fd);
}

long sys_lseek(int fd, long offset, int whence) {
    return stubid_syscall3(SYS_lseek, (long)fd, (long)offset, (long)whence);
}

void *sys_mmap(void *addr, size_t len, int prot, int flags, int fd, long off) {
    long r = stubid_syscall6(SYS_mmap, (long)addr, (long)len, (long)prot, (long)flags, (long)fd, (long)off);
    return (void *)r;
}

long sys_brk(void *addr) {
    return stubid_syscall1(SYS_brk, (long)addr);
}

stubid_pid_t sys_getpid(void) {
    return (stubid_pid_t)stubid_syscall0(SYS_getpid);
}

void sys_exit(int status) {
    (void)stubid_syscall1(SYS_exit, (long)status);
    for (;;) __asm__ volatile ("hlt");
}

void sys_exit_group(int status) {
    (void)stubid_syscall1(SYS_exit_group, (long)status);
    for (;;) __asm__ volatile ("hlt");
}

long sys_arch_prctl(int code, unsigned long addr) {
    return stubid_syscall2(SYS_arch_prctl, (long)code, (long)addr);
}

int sys_getdents64(int fd, void *dirp, size_t count) {
    return (int)stubid_syscall3(SYS_getdents64, (long)fd, (long)dirp, (long)count);
}

int sys_openat(int dirfd, const char *path, int flags, int mode) {
    return (int)stubid_syscall6(SYS_openat, (long)dirfd, (long)path, (long)flags, (long)mode, 0, 0);
}
