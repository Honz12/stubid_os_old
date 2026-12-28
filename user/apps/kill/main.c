#include <syscalls.h>
#include <stdio.h>

static long parse_pid(const char *s) {
	long v = 0;
	if (!s || !*s) return -1;
	while (*s) {
		if (*s < '0' || *s > '9') return -1;
		v = v * 10 + (*s - '0');
		s++;
	}
	return v;
}

int main(int argc, char **argv) {
	if (argc != 2) {
		printf("usage: kill <pid>\n");
		return 1;
	}
	long pid = parse_pid(argv[1]);
	if (pid <= 0) {
		printf("kill: invalid pid '%s'\n", argv[1]);
		return 1;
	}
	int r = sys_kill((stubid_pid_t)pid, 9);
	if (r < 0) {
		printf("kill: failed (%d)\n", r);
		return 1;
	}
	return 0;
}
