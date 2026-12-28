#include <syscalls.h>
#include <stdio.h>

int main(int argc, char **argv) {
	if (argc < 2) {
		printf("usage: mkdir <path>...\n");
		return 1;
	}
	int rc = 0;
	for (int i = 1; i < argc; i++) {
		int r = sys_mkdir(argv[i], 0755);
		if (r < 0) {
			printf("mkdir: cannot create '%s' (%d)\n", argv[i], r);
			rc = 1;
		}
	}
	return rc;
}
