#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

enum mode {
	NORMAL_MODE, INSERT_MODE, REPLACE_MODE
};

typedef struct {
	char *buffer;
	size_t file_length;
	size_t buffer_size;
	uint32_t caret;
	char command_buffer[32];
	bool running;
	FILE *file;
} EditData;

long get_file_size(FILE *fp) {
	if (!fp) {
		return -1;
	}

	long current = ftell(fp);
	if (current < 0) {
		return -1;
	}

	if (fseek(fp, 0L, SEEK_END) != 0) {
		return -1;
	}

	long size = ftell(fp);
	fseek(fp, current, SEEK_SET);
	return size;
}

int type_char(EditData *data, char c) {
	if (data->file_length < data->buffer_size) {
		
	}
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fputs("edit: Expected at least one argument.\n", stderr);
		return 1;
	}
	FILE *file = fopen(argv[1], "rw");

	if (file == NULL) {
		fprintf(stderr, "edit: Failed to open file \"%s\".\n", argv[1]);
		return 1;
	}

	size_t file_size = get_file_size(file);
	if (file_size < 0) {
		fprintf(stderr, "edit: Failed to measure file \"%s\".\n", argv[1]);
		return 1;
	}

	char *buffer = malloc(
			file_size + 256
	);

	if (buffer == NULL) {
		fprintf(
				stderr,
				"edit: Failed to allocate buffer of size %d.\n",
				file_size + 256
		);
		return 1;
	}

	EditData data = {
		.buffer = buffer
	};

	while (data.running) {
		
	}

	fclose(file);

	return 0;
}
