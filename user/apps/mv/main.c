#include <syscalls.h>
#include <stdio.h>

/* Try rename syscall first; fallback to copy+unlink for regular files. */
int main(int argc, char **argv) {
	if (argc != 3) {
		printf("usage: mv <src> <dst>\n");
		return 1;
	}
	if (sys_rename(argv[1], argv[2]) == 0) return 0;

	struct stubid_stat st;
	if (sys_stat(argv[1], &st) == 0 && (st.st_mode & 0170000) == 0040000) {
		printf("mv: '%s' is a directory (rename not supported)\n", argv[1]);
		return 1;
	}

	int in = sys_open(argv[1], O_RDONLY, 0);
	if (in < 0) {
		printf("mv: cannot open '%s' (%d)\n", argv[1], in);
		return 1;
	}
	int out = sys_open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (out < 0) {
		printf("mv: cannot create '%s' (%d)\n", argv[2], out);
		sys_close(in);
		return 1;
	}
	char buf[512];
	for (;;) {
		long r = sys_read(in, buf, sizeof(buf));
		if (r < 0) {
			printf("mv: read error (%ld)\n", r);
			sys_close(in); sys_close(out);
			return 1;
		}
		if (r == 0) break;
		long off = 0;
		while (off < r) {
			long w = sys_write(out, buf + off, (size_t)(r - off));
			if (w <= 0) {
				printf("mv: write error (%ld)\n", w);
				sys_close(in); sys_close(out);
				return 1;
			}
			off += w;
		}
	}
	sys_close(in);
	sys_close(out);
	int ur = sys_unlink(argv[1]);
	if (ur < 0) {
		printf("mv: copied but failed to remove source '%s' (%d)\n", argv[1], ur);
		return 1;
	}
	return 0;
}
