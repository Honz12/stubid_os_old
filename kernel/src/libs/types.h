#pragma once
#include <stdint.h>
#include <stddef.h>

struct rastor_mono_ascii_font {
	uint16_t char_width;
	uint16_t char_height;

	uint8_t *characters[256];
};

typedef struct {
	uint8_t r;
	uint8_t g;
	uint8_t b;
} Color;

typedef struct {
	uint32_t x;
	uint32_t y;
} UVec;

typedef struct {
	int32_t x;
	int32_t y;
} IVec;

#define CDB 200
#define CLB 255

// Dark / normal colors (0..7)
#define DBLACK   ((Color){   0,   0,   0 })
#define DRED     ((Color){ CDB,   0,   0 })
#define DGREEN   ((Color){   0, CDB,   0 })
#define DYELLOW  ((Color){ CDB, CDB,   0 })
#define DBLUE    ((Color){   0,   0, CDB })
#define DMAGENTA ((Color){ CDB,   0, CDB })
#define DCYAN    ((Color){   0, CDB, CDB })
#define DWHITE   ((Color){ CDB, CDB, CDB })

// Light / bright colors (8..15)
#define LBLACK   ((Color){  64,  64,  64 })
#define LRED     ((Color){ CLB,   0,   0 })
#define LGREEN   ((Color){   0, CLB,   0 })
#define LYELLOW  ((Color){ CLB, CLB,   0 })
#define LBLUE    ((Color){   0,   0, CLB })
#define LMAGENTA ((Color){ CLB,   0, CLB })
#define LCYAN    ((Color){   0, CLB, CLB })
#define LWHITE   ((Color){ CLB, CLB, CLB })

enum stream_type {
	ST_NONE, ST_TERM, ST_MERGED, ST_FILE
};

/*
 * The IO stream, in the standard library FILE*
 */
struct io_stream {
	uint64_t id;
	enum stream_type type;

	void (*send)(void *data, size_t size, struct io_stream *stream);
	void (*get)(void *dest, size_t size, struct io_stream *stream);
	void (*flush)(struct io_stream *stream);
	void (*reset)(struct io_stream *stream);
	void (*seek)(uint64_t value, struct io_stream *stream);
	uint64_t (*tell)(struct io_stream *stream);

	void *data;
	size_t data_size;
};

typedef struct io_stream FILE;

/*
 * Creates a new stream that sends everything it gets to both stream A and stream B (forks).
 * A merged stream does not support the `get` function.
 * A flush/reset call gets called on both forks
 */
void merge_streams(
	FILE *dest,
	FILE *a,
	FILE *b
);

FILE *get_fork_a(FILE *stream);
FILE *get_fork_b(FILE *stream);

