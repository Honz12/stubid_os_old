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

struct io_stream {
	uint64_t id;

	void (*send)(void *data, size_t size, struct io_stream *stream);
	void (*get)(void *dest, size_t size, struct io_stream *stream);
	void (*flush)(struct io_stream *stream);
	void (*reset)(struct io_stream *stream);

	void *data;
	size_t data_size;
};

