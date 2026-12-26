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
	for (int i = 1; i < argc; i++) {
		FILE *file = fopen(argv[i], "r");
		long size = file_size(file);
		if (size >= 0) {
			char *buffer = malloc(size);
			fread(buffer, size, 1, file);
			fwrite(buffer, size, 1, stdout);
			free(buffer);
		}
		else {
			fclose(file);
			printf("Failed to open file \"%s\".\n", argv[i]);
			return 1;
		}
		fclose(file);
	}

	return 0;
}
