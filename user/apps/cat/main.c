#include <syscalls.h>
#include <stdio.h>
#include <stdlib.h>

long file_size(FILE *f) {
	long cur = ftell(f);
	if (cur < 0) return -1;

	if (fseek(f, 0, SEEK_END) != 0) return -1;
	long size = ftell(f);

	if (fseek(f, cur, SEEK_SET) != 0) return -1;
	return size;
}

int main(int argc, char **argv) {
	printf("CAT: argc=%d, argv=%p\n", argc, argv);
	for (int i = 0; i < argc; i++) {
		printf("arg n. %d: \"%s\" at %p\n", i, argv[i], argv[i]);
	}

	return 0;
}
