#include <syscalls.h>
#include <stdio.h>

int main(int argc, char **argv) {
	const char msg[] = "Hello from ring3 /cexe!\n";
	sys_write(1, msg, sizeof(msg) - 1);

	for (int i = 0; i < argc; i++) {
		sys_write(1, "arg: ", 5);
		const char *s = argv[i];
		size_t n = 0;
		while (s && s[n]) n++;
		sys_write(1, s, n);
		sys_write(1, "\n", 1);
	}

	return 0;
}
