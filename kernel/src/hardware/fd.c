#include "fd.h"
#include "../drivers/fs/fat32.h"
#include "../libs/stdio.h"
#include "../libs/string.h"
#include "serial.h"
#include "kalloc.h"

#define EBADF_L   9
#define EFAULT_L  14
#define ENOMEM_L  12
#define EINVAL_L  22
#define ENOENT_L  2
#define ENOTDIR_L 20
#define EISDIR_L  21
#define EMFILE_L  24
#define ESPIPE_L  29

static void fd_zero(fd_entry_t *e) {
	e->kind = FD_NONE;
	e->flags = 0;
	e->refcount = 0;
	e->obj = NULL;
}

void fd_init_std(struct process *p) {
	if (!p) return;
	for (int i = 0; i < PROC_MAX_FDS; i++) fd_zero(&p->fds[i]);
	p->fds[0].kind = FD_CONSOLE_IN;
	p->fds[0].refcount = 1;
	p->fds[1].kind = FD_CONSOLE_OUT;
	p->fds[1].refcount = 1;
	p->fds[2].kind = FD_CONSOLE_OUT;
	p->fds[2].refcount = 1;
}

void fd_clone_std(struct process *dst, struct process *src) {
	if (!dst) return;
	for (int i = 0; i < PROC_MAX_FDS; i++) fd_zero(&dst->fds[i]);
	/* For now clone only console stdio; FAT32 handles are not inherited. */
	for (int i = 0; i < 3; i++) {
		if (src && src->fds[i].kind != FD_NONE) {
			dst->fds[i] = src->fds[i];
			dst->fds[i].obj = NULL;
			dst->fds[i].refcount = 1;
		} else {
			if (i == 0) dst->fds[i].kind = FD_CONSOLE_IN;
			else dst->fds[i].kind = FD_CONSOLE_OUT;
			dst->fds[i].refcount = 1;
		}
	}
}

static int fd_alloc(struct process *p) {
	for (int i = 0; i < PROC_MAX_FDS; i++) {
		if (p->fds[i].kind == FD_NONE) return i;
	}
	return -1;
}

int fd_open(struct process *p, const char *path, int flags) {
	if (!p || !path) return -EINVAL_L;
	int slot = fd_alloc(p);
	if (slot < 0) return -EMFILE_L;

	int accmode = flags & O_ACCMODE;
	int create = (flags & O_CREAT) ? 1 : 0;
	int trunc  = (flags & O_TRUNC) ? 1 : 0;
	int want_dir = (flags & O_DIRECTORY) != 0;

	/* Directories cannot be opened for writing. */
	if (want_dir && (accmode != O_RDONLY || create || trunc)) return -EINVAL_L;

	if (!want_dir && accmode == O_RDONLY && !create && !trunc) {
		/* Try directory first for plain read-only opens (common for ls). */
		fat32_dir_t *d = fat32_opendir(path);
		if (d) {
			p->fds[slot].kind = FD_FAT32_DIR;
			p->fds[slot].flags = flags;
			p->fds[slot].refcount = 1;
			p->fds[slot].obj = d;
			return slot;
		}
	}

	FILE *f = fat32_fopen_flags(path, create, trunc);
	if (f) {
		if (flags & O_APPEND) {
			fseek(f, 0, SEEK_END_L);
		}
		p->fds[slot].kind = FD_FAT32;
		p->fds[slot].flags = flags;
		p->fds[slot].refcount = 1;
		p->fds[slot].obj = f;
		return slot;
	}

	if (!want_dir && !create) {
		fat32_dir_t *d = fat32_opendir(path);
		if (d) {
			p->fds[slot].kind = FD_FAT32_DIR;
			p->fds[slot].flags = flags;
			p->fds[slot].refcount = 1;
			p->fds[slot].obj = d;
			return slot;
		}
	}

	return want_dir ? -ENOTDIR_L : -ENOENT_L;
}

int fd_close(struct process *p, int fd) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind == FD_NONE) return -EBADF_L;
	if (e->kind == FD_FAT32 && e->obj) {
		fclose((FILE *)e->obj);
	} else if (e->kind == FD_FAT32_DIR && e->obj) {
		fat32_closedir((fat32_dir_t *)e->obj);
	}
	fd_zero(e);
	return 0;
}

void fd_close_all(struct process *p) {
	if (!p) return;
	for (int i = 0; i < PROC_MAX_FDS; i++) {
		if (p->fds[i].kind != FD_NONE) fd_close(p, i);
	}
}

int64_t fd_read(struct process *p, int fd, void *buf, size_t count) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	if (!buf) return -EFAULT_L;
	fd_entry_t *e = &p->fds[fd];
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
		case FD_FAT32:
			if (!e->obj) return -EBADF_L;
			return (int64_t)fread(buf, 1, count, (FILE *)e->obj);
		case FD_FAT32_DIR:
			return -EISDIR_L;
		default:
			return -EBADF_L;
	}
}

int64_t fd_write(struct process *p, int fd, const void *buf, size_t count) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	if (!buf) return -EFAULT_L;
	fd_entry_t *e = &p->fds[fd];
	switch (e->kind) {
		case FD_CONSOLE_OUT: {
			extern struct io_stream *stdio_stream;
			struct io_stream *out = stdio_stream;
			if (!out) out = &serial;
			const char *c = (const char *)buf;
			for (size_t i = 0; i < count; i++) fputc(out, c[i]);
			return (int64_t)count;
		}
		case FD_FAT32:
			if (!e->obj) return -EBADF_L;
			if (e->flags & O_APPEND) fseek((FILE *)e->obj, 0, SEEK_END_L);
			return (int64_t)fwrite(buf, 1, count, (FILE *)e->obj);
		case FD_FAT32_DIR:
			return -EISDIR_L;
		default:
			return -EBADF_L;
	}
}

int64_t fd_lseek(struct process *p, int fd, int64_t offset, int whence) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind != FD_FAT32 || !e->obj) return -ESPIPE_L;
	if (fseek((FILE *)e->obj, offset, whence) != 0) return -EINVAL_L;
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

static uint16_t align_up_u16(uint16_t v, uint16_t a) {
	return (uint16_t)((v + a - 1) & ~(uint16_t)(a - 1));
}

int64_t fd_getdents64(struct process *p, int fd, void *dirp, size_t count) {
	if (!p || fd < 0 || fd >= PROC_MAX_FDS) return -EBADF_L;
	if (!dirp) return -EFAULT_L;
	fd_entry_t *e = &p->fds[fd];
	if (e->kind != FD_FAT32_DIR || !e->obj) return -ENOTDIR_L;

	uint8_t *out = (uint8_t *)dirp;
	size_t used = 0;
	int64_t pos = 0;

	for (;;) {
		char name[256];
		uint8_t attr = 0;
		uint32_t size = 0;
		int rc = fat32_readdir((fat32_dir_t *)e->obj, name, sizeof(name), &attr, &size);
		if (rc < 0) return -EINVAL_L;
		if (rc == 0) break;

		size_t name_len = 0;
		while (name[name_len]) name_len++;
		uint16_t reclen = align_up_u16((uint16_t)(19 + name_len + 1), 8);
		if (used + reclen > count) {
			if (used == 0) return -EINVAL_L;
			fat32_readdir_unget((fat32_dir_t *)e->obj, name, attr, size);
			break;
		}

		struct linux_dirent64 *de = (struct linux_dirent64 *)(out + used);
		de->d_ino = 1;
		de->d_off = pos + 1;
		de->d_reclen = reclen;
		de->d_type = (attr & 0x10) ? DT_DIR : DT_REG;
		for (size_t i = 0; i <= name_len; i++) de->d_name[i] = name[i];
		/* zero padding */
		for (size_t i = 19 + name_len + 1; i < reclen; i++) out[used + i] = 0;

		used += reclen;
		pos++;
	}

	return (int64_t)used;
}
