#include <syscalls.h>
#include <stdio.h>

int main(int argc, char **argv) {
	(void)argc; (void)argv;
	char buf[256];
	long r = sys_getcwd(buf, sizeof(buf));
	if (r < 0) {
		printf("pwd: failed (%ld)\n", r);
		return 1;
	}
	printf("%s\n", buf);
	return 0;
}
