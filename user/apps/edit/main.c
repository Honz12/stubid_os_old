#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

#define LINES_ADDED_ON_BUFFER_INIT 32
#define LINES_ADDED_ON_BUFFER_EXTENSION 32
#define CHARS_ADDED_ON_BUFFER_INIT 64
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

	uint32_t scroll;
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
	return 0;
}

void clear_cb(EditData *data) {
	for (size_t i = 0; i < sizeof(data->command_buffer) / sizeof(data->command_buffer[0]); i++) {
		data->command_buffer[i] = 0;
	}
}

void render(EditData *data) {
	puts("\x1b[2J\x1b[H");
	for (uint32_t ln = 0; ln < data->ln_count; ln++) {
		printf("\x1b[%d;0H%4d : ", ln, ln);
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

	long file_size = get_file_size(file);
	if (file_size < 0) {
		fprintf(stderr, "edit: Failed to measure file \"%s\".\n", argv[1]);
		return 1;
	}

	// Measure '\n' count in file
	
	char *cont = malloc(file_size);
	if (cont == NULL) { fputs("edit: Failed to allocate buffer for file contents.\n", stderr); return 1; }
	fread(cont, 1, file_size, file);
	uint32_t lines = LINES_ADDED_ON_BUFFER_INIT;
	for (long i = 0; i < file_size; i++) {
		char c = cont[i];
		if (c == '\n') {
			lines++;
		}
	}

	Line *buffer = malloc(sizeof(Line) * lines);
	if (buffer == NULL) {
		fprintf(stderr, "edit: Failed to allocate line buffer for %u lines.\n", lines);
	}

	// null out the Line structs
	for (size_t i = 0; i < lines; i++) {
		(&buffer[i])->buffer = malloc(CHARS_ADDED_ON_BUFFER_INIT);
		if ((&buffer[i])->buffer == NULL) {
			fprintf(stderr, "edit: Failed to allocate character buffer for line %d.\n", i);
		}
		for (int j = 0; j < CHARS_ADDED_ON_BUFFER_INIT; j++) {
			(&buffer[i])->buffer[j] = 0;
		}
		(&buffer[i])->length = 0;
		(&buffer[i])->size = CHARS_ADDED_ON_BUFFER_INIT;
	}

	// copy over the characters
	uint32_t ln = 0;
	uint32_t col = 0;
	for (long i = 0; i < file_size; i++) {
		char c = cont[i];
		if (c == '\n') {
			ln++;
			col = 0;
			continue;
		}
		if (col < (&buffer[ln])->size) {
			(&buffer[ln])->buffer[col] = c;
			col++;
		}
	}

	free(cont);

	EditData data = {
		.buffer = buffer,
		.buffer_size = lines,
		.ln_count = ln,
		.file = file,
		.caret_col = 0,
		.caret_row = 0,
		.running = true
	};

	clear_cb(&data);

	enum mode edit_mode = NORMAL_MODE;

	while (data.running) {
		render(&data);
		int c = getchar();
		switch (edit_mode) {
			case NORMAL_MODE:
				if (c == 'i' || c == 'I') {
					//edit_mode = INSERT_MODE;
				}
				if (c == 'r' || c == 'R') {
					edit_mode = REPLACE_MODE;
				}
				if (c == 'q' || c == 'Q') {
					data.running = false;
				}
				break;
			case INSERT_MODE:
				edit_mode = NORMAL_MODE;
				break;
			case REPLACE_MODE:
				overwrite_char(&data, c);
				break;
		}
	}

	free(buffer);
	fclose(file);

	return 0;
}
