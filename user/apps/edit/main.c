#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

#define LINES_ADDED_ON_BUFFER_INIT 32
#define LINES_ADDED_ON_BUFFER_EXTENSION 32
#define CHARS_ADDED_ON_BUFFER_INIT 32
#define CHARS_ADDED_ON_BUFFER_EXTENSION 32

enum mode {
	NORMAL_MODE, INSERT_MODE, REPLACE_MODE
};

typedef struct {
	char *buffer;
	size_t size;
	size_t length;
} Line;

typedef struct {
	Line *buffer;
	uint32_t ln_count;
	uint32_t buffer_size;

	uint32_t caret_col;
	uint32_t caret_row;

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

void clamp_caret(EditData *data) {
	if (data->caret_row >= data->ln_count) {
		data->caret_row = data->ln_count - 1;
	}

	Line *line = &data->buffer[data->caret_row];

	if (data->caret_col > line->length) {
		data->caret_col = line->length;
	}
}

int overwrite_char(EditData *data, char c) {
	clamp_caret(data);

	Line *line = &data->buffer[data->caret_row];
	if (data->caret_col == line->size) { // Not enough space in buffer
		char *new_buffer = realloc(line->buffer, line->size + CHARS_ADDED_ON_BUFFER_EXTENSION);
		if (new_buffer == NULL) return 1;
		line->buffer = new_buffer;
		line->size = line->size + CHARS_ADDED_ON_BUFFER_EXTENSION;
	}
	else { // Overwrite character
		line->buffer[data->caret_col] = c;
		data->caret_col++;
	}
}

void clear_cb(EditData *data) {
	for (size_t i = 0; i < sizeof(data->command_buffer) / sizeof(data->command_buffer[0]); i++) {
		data->command_buffer[i] = 0;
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
		.buffer = buffer,
		.buffer_size = file_size + 256,
		.file = file,
		.file_length = file_size,
		.caret = 0,
		.running = true
	};

	clear_cb(&data);

	while (data.running) {
		
	}

	fclose(file);

	return 0;
}
