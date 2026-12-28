#include "fd.h"
#include "../drivers/fs/fs.h"
#include "../libs/stdio.h"
#include "../libs/string.h"
#include "serial.h"
#include "kalloc.h"

#define EPERM_L    1
#define ENOENT_L   2
#define ESRCH_L    3
#define EIO_L      5
#define EBADF_L    9
#define EACCES_L   13
#define EFAULT_L   14
#define EEXIST_L   17
#define ENOTDIR_L  20
#define EISDIR_L   21
#define EINVAL_L   22
#define EMFILE_L   24
#define ENOTTY_L   25
#define ESPIPE_L   29
#define EROFS_L    30
#define ENOSYS_L   38
#define ENOTEMPTY_L 39

#define F_DUPFD_L  0
#define F_GETFD_L  1
#define F_SETFD_L  2
#define F_GETFL_L  3
#define F_SETFL_L  4

#define FD_CLOEXEC_L 1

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

static size_t k_strlen(const char *s){ size_t n=0; if(!s) return 0; while(s[n]) n++; return n; }
static void k_memset(void *dst,int v,size_t n){ uint8_t*d=(uint8_t*)dst; for(size_t i=0;i<n;i++) d[i]=(uint8_t)v; }
static int is_sep(char c){ return c=='/'; }

static int path_normalize(const char *in, char *out, size_t out_size) {
	if (!in || !out || out_size < 2) return -EINVAL_L;
	char tmp[256];
	size_t len = k_strlen(in);
	if (len >= sizeof(tmp)) return -EINVAL_L;
	for (size_t i = 0; i <= len; i++) tmp[i] = in[i];

	const char *segs[64];
	int seg_lens[64];
	int segc = 0;
	int i = 0;
	while (tmp[i]) {
		while (tmp[i] && is_sep(tmp[i])) i++;
		if (!tmp[i]) break;
		int start = i;
		while (tmp[i] && !is_sep(tmp[i])) i++;
		int slen = i - start;
		char saved = tmp[i]; tmp[i] = 0;
		if (slen == 1 && tmp[start] == '.') {
			/* skip */
		} else if (slen == 2 && tmp[start] == '.' && tmp[start+1] == '.') {
			if (segc > 0) segc--;
		} else {
			if (segc < 64) { segs[segc] = &tmp[start]; seg_lens[segc] = slen; segc++; }
		}
		tmp[i] = saved;
		if (tmp[i]) i++;
	}
	size_t pos = 0;
	out[pos++] = '/';
	for (int s = 0; s < segc; s++) {
		if (s > 0) { if (pos + 1 >= out_size) return -EINVAL_L; out[pos++] = '/'; }
		for (int j = 0; j < seg_lens[s]; j++) { if (pos + 1 >= out_size) return -EINVAL_L; out[pos++] = segs[s][j]; }
	}
	out[pos] = 0;
	return 0;
}

static void get_cwd(const struct process *p, char *out, size_t out_size) {
	const char *c = (p && p->cwd[0]) ? p->cwd : "/";
	size_t n = k_strlen(c); if (n >= out_size) n = out_size - 1;
	for (size_t i = 0; i < n; i++) out[i] = c[i]; out[n] = 0;
}

int fd_resolve_path(struct process *p, int dirfd, const char *path, char *out, size_t out_size) {
	if (!path || !out || out_size < 2) return -EINVAL_L;
	char combined[256];
	if (path[0] == '/') {
		size_t n = k_strlen(path); if (n >= sizeof(combined)) return -EINVAL_L;
		for (size_t i = 0; i <= n; i++) combined[i] = path[i];
	} else {
		char base[256];
		if (dirfd == AT_FDCWD_L) get_cwd(p, base, sizeof(base));
		else {
			/* only AT_FDCWD supported for now; dirfd must be a dir fd - resolve as cwd fallback */
			if (p && dirfd >= 0 && dirfd < PROC_MAX_FDS && p->fds[dirfd].kind == FD_DIR) {
				/* no per-fd path tracked; use cwd as conservative fallback */
				get_cwd(p, base, sizeof(base));
			} else {
				return -EBADF_L;
			}
		}
		size_t bl = k_strlen(base), pl = k_strlen(path);
		if (bl + 1 + pl + 1 > sizeof(combined)) return -EINVAL_L;
		size_t pos = 0;
		for (size_t i = 0; i < bl; i++) combined[pos++] = base[i];
		if (pos == 0 || combined[pos-1] != '/') combined[pos++] = '/';
		for (size_t i = 0; i <= pl; i++) combined[pos++] = path[i];
	}
	return path_normalize(combined, out, out_size);
}

static void fd_zero(fd_entry_t *e) { e->kind = FD_NONE; e->flags = 0; e->refcount = 0; e->obj = NULL; }

static void fd_init_entry(fd_entry_t *e, fd_kind_t kind, int flags, void *obj) {
	e->kind = kind; e->flags = flags; e->refcount = 1; e->obj = obj;
}

void fd_init_std(struct process *p) {
	if (!p) return;
	for (int i = 0; i < PROC_MAX_FDS; i++) fd_zero(&p->fds[i]);
	p->cwd[0] = '/'; p->cwd[1] = 0;
	fd_init_entry(&p->fds[0], FD_CONSOLE_IN, O_RDONLY, NULL);
	fd_init_entry(&p->fds[1], FD_CONSOLE_OUT, O_WRONLY, NULL);
	fd_init_entry(&p->fds[2], FD_CONSOLE_OUT, O_WRONLY, NULL);
}

void fd_clone_std(struct process *dst, struct process *src) {
	if (!dst) return;
	for (int i = 0; i < PROC_MAX_FDS; i++) fd_zero(&dst->fds[i]);
	dst->cwd[0] = '/'; dst->cwd[1] = 0;
	if (src && src->cwd[0]) {
		size_t n = k_strlen(src->cwd); if (n >= PROC_CWD_LEN) n = PROC_CWD_LEN - 1;
		for (size_t i = 0; i < n; i++) dst->cwd[i] = src->cwd[i]; dst->cwd[n] = 0;
	}
	for (int i = 0; i < 3; i++) {
		if (src && (src->fds[i].kind == FD_CONSOLE_IN || src->fds[i].kind == FD_CONSOLE_OUT)) {
			dst->fds[i] = src->fds[i]; dst->fds[i].obj = NULL; dst->fds[i].refcount = 1;
		} else {
			if (i == 0) fd_init_entry(&dst->fds[i], FD_CONSOLE_IN, O_RDONLY, NULL);
			else fd_init_entry(&dst->fds[i], FD_CONSOLE_OUT, O_WRONLY, NULL);
		}
	}
}

static int fd_alloc(struct process *p, int minfd) {
	for (int i = minfd; i < PROC_MAX_FDS; i++) if (p->fds[i].kind == FD_NONE) return i;
	return -1;
}

static int fd_refs_to_obj(struct process *p, void *obj, fd_kind_t kind) {
	int n = 0;
	if (!p || !obj) return 0;
	for (int i = 0; i < PROC_MAX_FDS; i++) if (p->fds[i].kind == kind && p->fds[i].obj == obj) n++;
	return n;
}

int fd_openat(struct process *p, int dirfd, const char *path, int flags) {
	if (!p || !path) return -EINVAL_L;
	char rpath[256];
	int rr = fd_resolve_path(p, dirfd, path, rpath, sizeof(rpath));
	if (rr != 0) return rr;

	int slot = fd_alloc(p, 0);
	if (slot < 0) return -EMFILE_L;

	int accmode = flags & O_ACCMODE;
	int create = (flags & O_CREAT) ? 1 : 0;
	int trunc  = (flags & O_TRUNC) ? 1 : 0;
	int want_dir = (flags & O_DIRECTORY) != 0;

	if (accmode != O_RDONLY && accmode != O_WRONLY && accmode != O_RDWR) return -EINVAL_L;
	if (want_dir && (accmode != O_RDONLY || create || trunc)) return -EINVAL_L;

	if (!want_dir && accmode == O_RDONLY && !create && !trunc) {
		fs_dir_t *d = fs_opendir(rpath);
		if (d) { fd_init_entry(&p->fds[slot], FD_DIR, flags, d); return slot; }
	}

	if (!want_dir) {
		FILE *f = fs_fopen_flags(rpath, create, trunc);
		if (f) {
			if (flags & O_APPEND) fseek(f, 0, SEEK_END_L);
			fd_init_entry(&p->fds[slot], FD_FILE, flags, f);
			return slot;
		}
	}

	if (!want_dir && !create) {
		fs_dir_t *d = fs_opendir(rpath);
		if (d) {
			if (accmode != O_RDONLY) { fs_closedir(d); return -EISDIR_L; }
			fd_init_entry(&p->fds[slot], FD_DIR, flags, d); return slot;
		}
	}

	if (want_dir) {
		FILE *f = fs_fopen_flags(rpath, 0, 0);
		if (f) { fclose(f); return -ENOTDIR_L; }
		return -ENOENT_L;
	}
	return -ENOENT_L;
}

int fd_open(struct process *p, const char *path, int flags) {
	return fd_openat(p, AT_FDCWD_L, path, flags);
}

int fd_close(struct process *p, int fd) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind == FD_NONE) return -EBADF_L;
	void *obj = e->obj; fd_kind_t kind = e->kind;
	fd_zero(e);
	if (obj && fd_refs_to_obj(p, obj, kind) == 0) {
		/* no more refs; close underlying */
		if (kind == FD_FILE) fclose((FILE *)obj);
		else if (kind == FD_DIR) fs_closedir((fs_dir_t *)obj);
	}
	return 0;
}

void fd_close_all(struct process *p) {
	if (!p) return;
	for (int i = 0; i < PROC_MAX_FDS; i++) {
		if (p->fds[i].kind != FD_NONE) {
			fd_entry_t *e = &p->fds[i];
			void *obj = e->obj; fd_kind_t kind = e->kind;
			fd_zero(e);
			if (obj && fd_refs_to_obj(p, obj, kind) == 0) {
				if (kind == FD_FILE) fclose((FILE *)obj);
				else if (kind == FD_DIR) fs_closedir((fs_dir_t *)obj);
			}
		}
	}
}

int fd_dup(struct process *p, int oldfd) {
	if (!p || oldfd < 0 || oldfd >= PROC_MAX_FDS) return -EBADF_L;
	if (p->fds[oldfd].kind == FD_NONE) return -EBADF_L;
	int nfd = fd_alloc(p, 0);
	if (nfd < 0) return -EMFILE_L;
	p->fds[nfd] = p->fds[oldfd];
	return nfd;
}

int fd_dup2(struct process *p, int oldfd, int newfd) {
	if (!p || oldfd < 0 || oldfd >= PROC_MAX_FDS) return -EBADF_L;
	if (newfd < 0 || newfd >= PROC_MAX_FDS) return -EBADF_L;
	if (p->fds[oldfd].kind == FD_NONE) return -EBADF_L;
	if (oldfd == newfd) return newfd;
	if (p->fds[newfd].kind != FD_NONE) fd_close(p, newfd);
	p->fds[newfd] = p->fds[oldfd];
	return newfd;
}

int64_t fd_read(struct process *p, int fd, void *buf, size_t count) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind == FD_NONE) return -EBADF_L;
	if (!buf && count > 0) return -EFAULT_L;
	switch (e->kind) {
		case FD_CONSOLE_IN: {
			char *c = (char *)buf;
			for (size_t i = 0; i < count; i++) {
				int ch = getc();
				c[i] = (char)ch;
				if (ch == '\n' || ch == '\r') return (int64_t)(i + 1);
			}
			return (int64_t)count;
		}
		case FD_FILE:
			if (!e->obj) return -EBADF_L;
			return (int64_t)fread(buf, 1, count, (FILE *)e->obj);
		case FD_DIR:
			return -EISDIR_L;
		default:
			return -EBADF_L;
	}
}

int64_t fd_write(struct process *p, int fd, const void *buf, size_t count) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind == FD_NONE) return -EBADF_L;
	if (!buf && count > 0) return -EFAULT_L;
	switch (e->kind) {
		case FD_CONSOLE_OUT: {
			extern struct io_stream *stdio_stream;
			struct io_stream *out = stdio_stream;
			if (!out) out = &serial;
			const char *c = (const char *)buf;
			for (size_t i = 0; i < count; i++) fputc(out, c[i]);
			return (int64_t)count;
		}
		case FD_FILE:
			if (!e->obj) return -EBADF_L;
			if (e->flags & O_APPEND) fseek((FILE *)e->obj, 0, SEEK_END_L);
			return (int64_t)fwrite(buf, 1, count, (FILE *)e->obj);
		case FD_DIR:
			return -EISDIR_L;
		default:
			return -EBADF_L;
	}
}

int64_t fd_lseek(struct process *p, int fd, int64_t offset, int whence) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind == FD_NONE) return -EBADF_L;
	if (e->kind == FD_CONSOLE_IN || e->kind == FD_CONSOLE_OUT) return -ESPIPE_L;
	if (e->kind != FD_FILE || !e->obj) return -ESPIPE_L;
	if (whence != SEEK_SET_L && whence != SEEK_CUR_L && whence != SEEK_END_L) return -EINVAL_L;
	if (fseek((FILE *)e->obj, (long)offset, whence) != 0) return -EINVAL_L;
	return (int64_t)ftell((FILE *)e->obj);
}

struct linux_dirent64 {
	uint64_t d_ino;
	int64_t  d_off;
	uint16_t d_reclen;
	uint8_t  d_type;
	char     d_name[];
};

#define DT_UNKNOWN 0
#define DT_REG     8
#define DT_DIR     4

static uint16_t align_up_u16(uint16_t v, uint16_t a) { return (uint16_t)((v + a - 1) & ~(uint16_t)(a - 1)); }

int64_t fd_getdents64(struct process *p, int fd, void *dirp, size_t count) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	if (!dirp) return -EFAULT_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind == FD_NONE) return -EBADF_L;
	if (e->kind != FD_DIR || !e->obj) return -ENOTDIR_L;

	uint8_t *out = (uint8_t *)dirp;
	size_t used = 0;
	int64_t pos = 0;
	for (;;) {
		char name[256];
		uint8_t attr = 0;
		uint32_t size = 0;
		int rc = fs_readdir((fs_dir_t *)e->obj, name, sizeof(name), &attr, &size);
		if (rc < 0) return -EIO_L;
		if (rc == 0) break;
		size_t name_len = k_strlen(name);
		uint16_t reclen = align_up_u16((uint16_t)(19 + name_len + 1), 8);
		if (used + reclen > count) {
			if (used == 0) return -EINVAL_L;
			fs_readdir_unget((fs_dir_t *)e->obj, name, attr, size);
			break;
		}
		struct linux_dirent64 *de = (struct linux_dirent64 *)(out + used);
		de->d_ino = 1;
		de->d_off = pos + 1;
		de->d_reclen = reclen;
		de->d_type = (attr & 0x10) ? DT_DIR : DT_REG;
		for (size_t i = 0; i <= name_len; i++) de->d_name[i] = name[i];
		for (size_t i = 19 + name_len + 1; i < reclen; i++) out[used + i] = 0;
		used += reclen;
		pos++;
	}
	return (int64_t)used;
}

static void fill_kstat(struct kstat *st, uint32_t mode, uint32_t nlink, int64_t size) {
	k_memset(st, 0, sizeof(*st));
	st->st_mode = mode;
	st->st_nlink = nlink;
	st->st_size = size;
	st->st_blksize = 512;
	st->st_blocks = (size + 511) / 512;
}

static int64_t fs_file_size(FILE *f) {
	if (!f) return 0;
	long cur = ftell(f);
	if (cur < 0) return 0;
	if (fseek(f, 0, SEEK_END_L) != 0) { fseek(f, cur, SEEK_SET_L); return 0; }
	long end = ftell(f);
	fseek(f, cur, SEEK_SET_L);
	return end < 0 ? 0 : (int64_t)end;
}

int64_t fd_fstat(struct process *p, int fd, void *stbuf, size_t st_size) {
	if (!stbuf) return -EFAULT_L;
	if (st_size < sizeof(struct kstat)) return -EINVAL_L;
	struct kstat *st = (struct kstat *)stbuf;
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	fd_entry_t *e = &p->fds[fd];
	switch (e->kind) {
		case FD_CONSOLE_IN:
		case FD_CONSOLE_OUT:
			fill_kstat(st, 0020666, 1, 0);
			st->st_rdev = 0x0501;
			return 0;
		case FD_DIR:
			fill_kstat(st, 0040755, 2, 0);
			return 0;
		case FD_FILE:
			fill_kstat(st, 0100644, 1, fs_file_size((FILE *)e->obj));
			return 0;
		default:
			return -EBADF_L;
	}
}

static int stat_resolved_path(const char *rpath, struct kstat *st) {
	/* try directory */
	fs_dir_t *d = fs_opendir(rpath);
	if (d) {
		fs_closedir(d);
		fill_kstat(st, 0040755, 2, 0);
		return 0;
	}
	/* try file */
	FILE *f = fs_fopen_flags(rpath, 0, 0);
	if (f) {
		int64_t sz = fs_file_size(f);
		fclose(f);
		fill_kstat(st, 0100644, 1, sz);
		return 0;
	}
	return -ENOENT_L;
}

int64_t fd_stat_path(struct process *p, const char *path, void *stbuf, size_t st_size) {
	return fd_statat(p, AT_FDCWD_L, path, stbuf, st_size, 0);
}

int64_t fd_statat(struct process *p, int dirfd, const char *path, void *stbuf, size_t st_size, int flags) {
	(void)flags; /* AT_SYMLINK_NOFOLLOW ignored (no symlinks) */
	if (!stbuf) return -EFAULT_L;
	if (st_size < sizeof(struct kstat)) return -EINVAL_L;
	if (!path) return -EFAULT_L;

	/* empty path with AT_EMPTY_PATH not supported; just validate */
	char rpath[256];
	int rr = fd_resolve_path(p, dirfd, path, rpath, sizeof(rpath));
	if (rr != 0) return rr;

	/* root */
	if (rpath[0] == '/' && rpath[1] == 0) {
		fill_kstat((struct kstat *)stbuf, 0040755, 2, 0);
		return 0;
	}

	int r = stat_resolved_path(rpath, (struct kstat *)stbuf);
	return r;
}

int fd_getcwd(struct process *p, char *buf, size_t size) {
	if (!buf || size == 0) return -EINVAL_L;
	const char *c = (p && p->cwd[0]) ? p->cwd : "/";
	size_t n = k_strlen(c);
	if (n + 1 > size) return -EINVAL_L;
	for (size_t i = 0; i <= n; i++) buf[i] = c[i];
	return (int)(n + 1);
}

int fd_chdir(struct process *p, const char *path) {
	if (!p || !path) return -EINVAL_L;
	char rpath[256];
	int rr = fd_resolve_path(p, AT_FDCWD_L, path, rpath, sizeof(rpath));
	if (rr != 0) return rr;
	if (rpath[0] == '/' && rpath[1] == 0) {
		p->cwd[0] = '/'; p->cwd[1] = 0; return 0;
	}
	fs_dir_t *d = fs_opendir(rpath);
	if (!d) {
		/* exists as file? */
		FILE *f = fs_fopen_flags(rpath, 0, 0);
		if (f) { fclose(f); return -ENOTDIR_L; }
		return -ENOENT_L;
	}
	fs_closedir(d);
	size_t n = k_strlen(rpath);
	if (n >= PROC_CWD_LEN) return -EINVAL_L;
	for (size_t i = 0; i <= n; i++) p->cwd[i] = rpath[i];
	return 0;
}

int fd_mkdir(struct process *p, const char *path) {
	if (!p || !path) return -EINVAL_L;
	char rpath[256]; int rr = fd_resolve_path(p, AT_FDCWD_L, path, rpath, sizeof(rpath));
	if (rr != 0) return rr;
	return fs_mkdir(rpath) == 0 ? 0 : -EIO_L;
}

int fd_mkdirat(struct process *p, int dirfd, const char *path) {
	if (!p || !path) return -EINVAL_L;
	char rpath[256]; int rr = fd_resolve_path(p, dirfd, path, rpath, sizeof(rpath));
	if (rr != 0) return rr;
	return fs_mkdir(rpath) == 0 ? 0 : -EIO_L;
}

int fd_rmdir(struct process *p, const char *path) {
	if (!p || !path) return -EINVAL_L;
	char rpath[256]; int rr = fd_resolve_path(p, AT_FDCWD_L, path, rpath, sizeof(rpath));
	if (rr != 0) return rr;
	return fs_remove_dir(rpath) == 0 ? 0 : -EIO_L;
}

int fd_unlink(struct process *p, const char *path) {
	if (!p || !path) return -EINVAL_L;
	char rpath[256]; int rr = fd_resolve_path(p, AT_FDCWD_L, path, rpath, sizeof(rpath));
	if (rr != 0) return rr;
	/* if directory, return EISDIR */
	fs_dir_t *d = fs_opendir(rpath);
	if (d) { fs_closedir(d); return -EISDIR_L; }
	return fs_remove(rpath) == 0 ? 0 : -ENOENT_L;
}

int fd_unlinkat(struct process *p, int dirfd, const char *path, int flags) {
	if (!p || !path) return -EINVAL_L;
	char rpath[256]; int rr = fd_resolve_path(p, dirfd, path, rpath, sizeof(rpath));
	if (rr != 0) return rr;
	/* AT_REMOVEDIR = 0x200 */
	if (flags & 0x200) {
		return fs_remove_dir(rpath) == 0 ? 0 : -EIO_L;
	}
	fs_dir_t *d = fs_opendir(rpath);
	if (d) { fs_closedir(d); return -EISDIR_L; }
	return fs_remove(rpath) == 0 ? 0 : -ENOENT_L;
}

static int fd_rename_resolved(const char *ro, const char *rn) {
	if (strcmp(ro, rn) == 0) return 0;
	fs_dir_t *d = fs_opendir(ro);
	if (d) { fs_closedir(d); return -EISDIR_L; /* dir rename not supported */ }
	/* If destination exists as a regular file, remove it. */
	FILE *dstchk = fs_fopen_flags(rn, 0, 0);
	if (dstchk) {
		fclose(dstchk);
		if (fs_remove(rn) != 0) return -EIO_L;
	} else {
		fs_dir_t *dd = fs_opendir(rn);
		if (dd) { fs_closedir(dd); return -EISDIR_L; }
	}
	FILE *in = fs_fopen_flags(ro, 0, 0);
	if (!in) return -ENOENT_L;
	FILE *out = fs_fopen_flags(rn, 1, 1);
	if (!out) { fclose(in); return -EIO_L; }
	char buf[512];
	for (;;) {
		size_t r = fread(buf, 1, sizeof(buf), in);
		if (r == 0) break;
		size_t off = 0;
		while (off < r) {
			size_t w = fwrite(buf + off, 1, r - off, out);
			if (w == 0) { fclose(in); fclose(out); return -EIO_L; }
			off += w;
		}
	}
	fclose(in);
	fclose(out);
	if (fs_remove(ro) != 0) return -EIO_L;
	return 0;
}

int fd_rename(struct process *p, const char *oldpath, const char *newpath) {
	if (!p || !oldpath || !newpath) return -EINVAL_L;
	char ro[256], rn[256];
	int rr = fd_resolve_path(p, AT_FDCWD_L, oldpath, ro, sizeof(ro));
	if (rr != 0) return rr;
	rr = fd_resolve_path(p, AT_FDCWD_L, newpath, rn, sizeof(rn));
	if (rr != 0) return rr;
	return fd_rename_resolved(ro, rn);
}

int fd_renameat(struct process *p, int olddirfd, const char *oldpath, int newdirfd, const char *newpath) {
	if (!p || !oldpath || !newpath) return -EINVAL_L;
	char ro[256], rn[256];
	int rr = fd_resolve_path(p, olddirfd, oldpath, ro, sizeof(ro));
	if (rr != 0) return rr;
	rr = fd_resolve_path(p, newdirfd, newpath, rn, sizeof(rn));
	if (rr != 0) return rr;
	return fd_rename_resolved(ro, rn);
}

int fd_fcntl(struct process *p, int fd, int cmd, long arg) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind == FD_NONE) return -EBADF_L;
	switch (cmd) {
		case F_GETFD_L: return 0; /* no cloexec tracking yet */
		case F_SETFD_L: (void)arg; return 0;
		case F_GETFL_L: return e->flags;
		case F_SETFL_L: e->flags = (e->flags & O_ACCMODE) | ((int)arg & ~O_ACCMODE); return 0;
		case F_DUPFD_L: {
			int minfd = (int)arg;
			if (minfd < 0 || minfd >= PROC_MAX_FDS) return -EINVAL_L;
			int nfd = fd_alloc(p, minfd);
			if (nfd < 0) return -EMFILE_L;
			p->fds[nfd] = *e;
			return nfd;
		}
		default: return -EINVAL_L;
	}
}
