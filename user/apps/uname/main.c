#include <syscalls.h>
#include <stdio.h>

int main(int argc, char **argv) {
	(void)argc; (void)argv;
	struct stubid_utsname u;
	if (sys_uname(&u) < 0) {
		printf("uname: failed\n");
		return 1;
	}
	printf("%s %s %s %s %s\n", u.sysname, u.nodename, u.release, u.version, u.machine);
	return 0;
}
