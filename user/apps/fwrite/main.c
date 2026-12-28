#include <syscalls.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
	if (argc != 3) {
		printf("usage: fwrite <path> <text>\n");
		return 1;
	}
	int fd = sys_open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		printf("fwrite: cannot open '%s' (%d)\n", argv[1], fd);
		return 1;
	}
	size_t len = strlen(argv[2]);
	long w = sys_write(fd, argv[2], len);
	sys_close(fd);
	if (w < 0 || (size_t)w != len) {
		printf("fwrite: write failed (%ld)\n", w);
		return 1;
	}
	return 0;
}
