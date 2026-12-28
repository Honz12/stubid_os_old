#include "syscall.h"
#include "gdt.h"
#include "sched.h"
#include "fd.h"
#include "time.h"
#include "qemu.h"
#include "../drivers/fs/fs.h"
#include "serial.h"
#include "../libs/stdio.h"
#include "../libs/string.h"

#define MSR_EFER  0xC0000080
#define MSR_STAR  0xC0000081
#define MSR_LSTAR 0xC0000082
#define MSR_SFMASK 0xC0000084
#define EFER_SCE  (1ULL << 0)

#define ENOENT  2
#define ESRCH   3
#define EBADF   9
#define ENOMEM  12
#define EFAULT  14
#define EINVAL  22
#define ENOTTY  25
#define ENOSYS  38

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

struct utsname_k {
	char sysname[65];
	char nodename[65];
	char release[65];
	char version[65];
	char machine[65];
	char domainname[65];
};

static void uts_copy(char *dst, const char *src) {
	size_t i = 0;
	for (; i < 64 && src[i]; i++) dst[i] = src[i];
	for (; i < 65; i++) dst[i] = 0;
}

static int64_t sys_uname(struct utsname_k *u) {
	if (!u) return -EFAULT;
	for (size_t i = 0; i < sizeof(*u); i++) ((char *)u)[i] = 0;
	uts_copy(u->sysname, "StubidOS");
	uts_copy(u->nodename, "stubid");
	uts_copy(u->release, "0.1");
	uts_copy(u->version, "ext2");
	uts_copy(u->machine, "x86_64");
	uts_copy(u->domainname, "(none)");
	return 0;
}

void syscall_dispatch(struct syscall_regs *r) {
	struct process *p = sched_current();
	int64_t ret = -ENOSYS;
	switch (r->rax) {
		case 0:   /* read */        ret = fd_read(p, (int)r->rdi, (void *)r->rsi, (size_t)r->rdx); break;
		case 1:   /* write */       ret = fd_write(p, (int)r->rdi, (const void *)r->rsi, (size_t)r->rdx); break;
		case 2:   /* open */        ret = fd_open(p, (const char *)r->rdi, (int)r->rsi); break;
		case 3:   /* close */       ret = fd_close(p, (int)r->rdi); break;
		case 4:   /* stat */        ret = fd_stat_path(p, (const char *)r->rdi, (void *)r->rsi, 144); break;
		case 5:   /* fstat */       ret = fd_fstat(p, (int)r->rdi, (void *)r->rsi, 144); break;
		case 6:   /* lstat */       ret = fd_stat_path(p, (const char *)r->rdi, (void *)r->rsi, 144); break;
		case 8:   /* lseek */       ret = fd_lseek(p, (int)r->rdi, (int64_t)r->rsi, (int)r->rdx); break;
		case 9:   /* mmap */        ret = -ENOMEM; break;
		case 12:  /* brk */         ret = 0; break;
		case 16:  /* ioctl */       ret = -ENOTTY; break;
		case 21:  /* access */    { struct { uint64_t _b[18]; } tmp; int64_t r0 = fd_stat_path(p, (const char *)r->rdi, &tmp, sizeof(tmp)); ret = (r0 == 0) ? 0 : r0; break; }
		case 24:  /* sched_yield */ { sched_yield(); ret = 0; break; }
		case 32:  /* dup */         ret = fd_dup(p, (int)r->rdi); break;
		case 33:  /* dup2 */        ret = fd_dup2(p, (int)r->rdi, (int)r->rsi); break;
		case 35:  /* nanosleep */ {
			struct { int64_t tv_sec; int64_t tv_nsec; } *req = (void *)r->rdi;
			uint64_t ms = 0;
			if (req) {
				if (req->tv_sec > 0) ms += (uint64_t)req->tv_sec * 1000ULL;
				if (req->tv_nsec > 0) ms += (uint64_t)req->tv_nsec / 1000000ULL;
			}
			uint64_t start = time_uptime_ms();
			while (time_uptime_ms() - start < ms) { __asm__ volatile("sti; hlt"); }
			ret = 0; break;
		}
		case 39:  /* getpid */      ret = sys_getpid(); break;
		case 60:  /* exit */        ret = sys_exit((int)r->rdi); break;
		case 62:  /* kill */        ret = (sched_kill((uint64_t)r->rdi) == 0) ? 0 : -ESRCH; break;
		case 63:  /* uname */       ret = sys_uname((struct utsname_k *)r->rdi); break;
		case 72:  /* fcntl */       ret = fd_fcntl(p, (int)r->rdi, (int)r->rsi, (long)r->rdx); break;
		case 76:  /* truncate */ {
			/* simple: truncate to 0 only */
			if ((int64_t)r->rsi != 0) { ret = -EINVAL; break; }
			FILE *f = NULL;
			char rp[256]; int rr = fd_resolve_path(p, AT_FDCWD_L, (const char *)r->rdi, rp, sizeof(rp));
			if (rr != 0) { ret = rr; break; }
			f = fs_fopen_flags(rp, 0, 1);
			if (!f) { ret = -ENOENT; break; }
			fclose(f); ret = 0; break;
		}
		case 79:  /* getcwd */      ret = fd_getcwd(p, (char *)r->rdi, (size_t)r->rsi); break;
		case 80:  /* chdir */       ret = fd_chdir(p, (const char *)r->rdi); break;
		case 82:  /* rename */      ret = fd_rename(p, (const char *)r->rdi, (const char *)r->rsi); break;
		case 83:  /* mkdir */       ret = fd_mkdir(p, (const char *)r->rdi); break;
		case 84:  /* rmdir */       ret = fd_rmdir(p, (const char *)r->rdi); break;
		case 87:  /* unlink */      ret = fd_unlink(p, (const char *)r->rdi); break;
		case 89:  /* readlink */    ret = -EINVAL; break; /* no symlinks */
		case 102: /* getuid */      ret = 0; break;
		case 104: /* getgid */      ret = 0; break;
		case 107: /* geteuid */     ret = 0; break;
		case 108: /* getegid */     ret = 0; break;
		case 110: /* getppid */     ret = 1; break;
		case 162: /* sync */        ret = 0; break;
		case 169: /* reboot */ {
			/* Linux: reboot(magic1, magic2, cmd, arg). Accept simple use. */
			uint64_t cmd = r->rdx;
			if (cmd == 0x01234567) { qemu_reboot(); ret = 0; break; }
			qemu_shutdown();
			ret = 0; break;
		}
		case 96:  /* gettimeofday */ {
			struct k_timeval tv; time_gettimeofday(&tv);
			if (r->rdi) { struct k_timeval *u = (struct k_timeval *)r->rdi; *u = tv; }
			ret = 0; break;
		}
		case 158: /* arch_prctl */  ret = 0; break;
		case 201: /* time */ {
			int64_t t = time_now_seconds();
			if (r->rdi) { *(int64_t *)r->rdi = t; }
			ret = t; break;
		}
		case 217: /* getdents64 */  ret = fd_getdents64(p, (int)r->rdi, (void *)r->rsi, (size_t)r->rdx); break;
		case 228: /* clock_gettime */ {
			struct k_timespec ts;
			int clk = (int)r->rdi;
			if (clk == 1) time_clock_gettime_monotonic(&ts); else time_clock_gettime_realtime(&ts);
			if (r->rsi) { struct k_timespec *u = (struct k_timespec *)r->rsi; *u = ts; }
			ret = 0; break;
		}
		case 231: /* exit_group */  ret = sys_exit((int)r->rdi); break;
		case 257: /* openat */      ret = fd_openat(p, (int)r->rdi, (const char *)r->rsi, (int)r->rdx); break;
		case 258: /* mkdirat */     ret = fd_mkdirat(p, (int)r->rdi, (const char *)r->rsi); break;
		case 262: /* newfstatat */  ret = fd_statat(p, (int)r->rdi, (const char *)r->rsi, (void *)r->rdx, 144, (int)r->r10); break;
		case 263: /* unlinkat */    ret = fd_unlinkat(p, (int)r->rdi, (const char *)r->rsi, (int)r->rdx); break;
		case 264: /* renameat */    ret = fd_renameat(p, (int)r->rdi, (const char *)r->rsi, (int)r->rdx, (const char *)r->r10); break;
		default:
			fprintf(&serial, "syscall: unknown rax=%lu\n", (unsigned long)r->rax);
			ret = -ENOSYS;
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
