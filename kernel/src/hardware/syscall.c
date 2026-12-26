#include "syscall.h"
#include "gdt.h"
#include "sched.h"
#include "fd.h"
#include "../drivers/fs/fat32.h"
#include "serial.h"
#include "../libs/stdio.h"
#include "../libs/string.h"

#define MSR_EFER  0xC0000080
#define MSR_STAR  0xC0000081
#define MSR_LSTAR 0xC0000082
#define MSR_SFMASK 0xC0000084
#define EFER_SCE  (1ULL << 0)

struct syscall_regs {
	uint64_t r15;
	uint64_t r14;
	uint64_t r13;
	uint64_t r12;
	uint64_t rbp;
	uint64_t rbx;
	uint64_t r9;
	uint64_t r8;
	uint64_t r10;
	uint64_t rdx;
	uint64_t rsi;
	uint64_t rdi;
	uint64_t rax;
	uint64_t rcx;   // user rip
	uint64_t r11;   // user rflags
	uint64_t user_rsp;
};

extern void syscall_entry(void);
uint64_t syscall_kernel_rsp = 0;
uint64_t syscall_user_rsp = 0;

static inline void wrmsr(uint32_t msr, uint64_t val) {
	uint32_t lo = (uint32_t)val;
	uint32_t hi = (uint32_t)(val >> 32);
	__asm__ volatile("wrmsr" :: "c"(msr), "a"(lo), "d"(hi));
}

static inline uint64_t rdmsr(uint32_t msr) {
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((uint64_t)hi << 32) | lo;
}

static int64_t sys_read(int fd, void *buf, size_t count) {
	struct process *p = sched_current();
	return fd_read(p, fd, buf, count);
}

static int64_t sys_write(int fd, const void *buf, size_t count) {
	struct process *p = sched_current();
	return fd_write(p, fd, buf, count);
}

static int64_t sys_getdents64(int fd, void *dirp, size_t count) {
	struct process *p = sched_current();
	if (!p || !p->is_user) return -9;
	return fd_getdents64(p, fd, dirp, count);
}

static int64_t sys_open(const char *path, int flags, int mode) {
	(void)mode;
	struct process *p = sched_current();
	if (!path) return -14;
	return fd_open(p, path, flags);
}

static int64_t sys_close(int fd) {
	struct process *p = sched_current();
	return fd_close(p, fd);
}

static int64_t sys_lseek(int fd, int64_t offset, int whence) {
	struct process *p = sched_current();
	return fd_lseek(p, fd, offset, whence);
}

static int64_t sys_exit(int code) {
	fprintf(&serial, "proc: exit code=%d pid=%lu\n", code,
	        (unsigned long)(sched_current() ? sched_current()->pid : 0));
	extern void sched_set_exit_code(int code);
	sched_set_exit_code(code);
	sched_exit();
	return 0;
}

static int64_t sys_getpid(void) {
	struct process *p = sched_current();
	return p ? (int64_t)p->pid : -1;
}

static int64_t sys_brk(uint64_t addr) {
	(void)addr;
	return 0;
}

static int64_t sys_mmap(uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags, uint64_t fd, uint64_t off) {
	(void)addr; (void)prot; (void)flags; (void)fd; (void)off;
	(void)len;
	return -12; // ENOMEM
}

static void zero_user(void *p, size_t n) {
	uint8_t *b = (uint8_t *)p;
	for (size_t i = 0; i < n; i++) b[i] = 0;
}

/* Minimal Linux x86_64 struct stat (144 bytes). */
struct kstat {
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

static int64_t sys_fstat(int fd, struct kstat *st) {
	if (!st) return -14;
	zero_user(st, sizeof(*st));
	struct process *p = sched_current();
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -9;
	fd_entry_t *e = &p->fds[fd];
	switch (e->kind) {
		case FD_CONSOLE_IN:
		case FD_CONSOLE_OUT:
			st->st_mode = 0020666;
			st->st_rdev = 0x0501;
			st->st_nlink = 1;
			return 0;
		case FD_FAT32_DIR:
			st->st_mode = 0040755;
			st->st_nlink = 2;
			return 0;
		case FD_FAT32:
			st->st_mode = 0100644;
			st->st_nlink = 1;
			return 0;
		default:
			return -9;
	}
}

static int64_t sys_openat(int dirfd, const char *path, int flags, int mode) {
	(void)dirfd; /* AT_FDCWD/absolute paths */
	return sys_open(path, flags, mode);
}

void syscall_dispatch(struct syscall_regs *r) {
	int64_t ret = -38; // ENOSYS
	switch (r->rax) {
		case 0:   ret = sys_read((int)r->rdi, (void *)r->rsi, (size_t)r->rdx); break;
		case 1:   ret = sys_write((int)r->rdi, (const void *)r->rsi, (size_t)r->rdx); break;
		case 2:   ret = sys_open((const char *)r->rdi, (int)r->rsi, (int)r->rdx); break;
		case 3:   ret = sys_close((int)r->rdi); break;
		case 5:   ret = sys_fstat((int)r->rdi, (struct kstat *)r->rsi); break;
		case 8:   ret = sys_lseek((int)r->rdi, (int64_t)r->rsi, (int)r->rdx); break;
		case 9:   ret = sys_mmap(r->rdi,r->rsi,r->rdx,r->r10,r->r8,r->r9); break;
		case 12:  ret = sys_brk(r->rdi); break;
		case 16:  ret = -25; break; /* ioctl: ENOTTY */
		case 20:  ret = -38; break; /* writev */
		case 39:  ret = sys_getpid(); break;
		case 60:  ret = sys_exit((int)r->rdi); break;
		case 72:  ret = -38; break; /* fcntl */
		case 79:  { /* getcwd */
			char *buf = (char *)r->rdi;
			size_t size = (size_t)r->rsi;
			if (!buf || size < 2) { ret = -22; break; }
			buf[0] = '/'; buf[1] = 0;
			ret = 2;
			break;
		}
		case 158: ret = 0; break; // arch_prctl stub
		case 217: ret = sys_getdents64((int)r->rdi, (void *)r->rsi, (size_t)r->rdx); break;
		case 231: ret = sys_exit((int)r->rdi); break;
		case 257: ret = sys_openat((int)r->rdi, (const char *)r->rsi, (int)r->rdx, (int)r->r10); break;
		case 262: { /* newfstatat */
			const char *path = (const char *)r->rsi;
			struct kstat *st = (struct kstat *)r->rdx;
			(void)r->rdi; (void)r->r10;
			if (!st) { ret = -14; break; }
			zero_user(st, sizeof(*st));
			if (path) {
				fat32_dir_t *d = fat32_opendir(path);
				if (d) {
					fat32_closedir(d);
					st->st_mode = 0040755;
					st->st_nlink = 2;
					ret = 0;
					break;
				}
				FILE *f = fat32_fopen_flags(path, 0, 0);
				if (f) {
					st->st_mode = 0100644;
					st->st_nlink = 1;
					st->st_size = (int64_t)f->data_size;
					fat32_fclose(f);
					ret = 0;
					break;
				}
			}
			ret = -2; /* ENOENT */
			break;
		}
		default:
			fprintf(&serial, "syscall: unknown rax=%lu\n", (unsigned long)r->rax);
			ret = -38;
			break;
	}
	r->rax = (uint64_t)ret;
	sched_maybe_yield();
}

void syscall_init(void) {
	uint64_t efer = rdmsr(MSR_EFER);
	efer |= EFER_SCE;
	wrmsr(MSR_EFER, efer);

	uint64_t star = ((uint64_t)0x10 << 48) | ((uint64_t)KERNEL_CS << 32);
	wrmsr(MSR_STAR, star);
	wrmsr(MSR_LSTAR, (uint64_t)&syscall_entry);
	wrmsr(MSR_SFMASK, 0);

	fprintf(&serial, "syscall: initialized (LSTAR=%p)\n", syscall_entry);
}
