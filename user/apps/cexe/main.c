#include <syscalls.h>

static size_t cexe_strlen(const char *s) {
	size_t n = 0;
	while (s[n]) {
		n++;
	}
	return n;
}

static void cexe_puts(const char *s) {
	sys_write(1, s, cexe_strlen(s));
}

void _start(void) {
	cexe_puts("Hello from ring3 /cexe!\n");
	sys_exit(0);
}
