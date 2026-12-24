#include "types.h"
#include "hardware/kalloc.h"

struct merged_stream_data {
	FILE *a;
	FILE *b;
};

void ms_send(void *data, size_t size, FILE *stream) {
	if (stream->type != ST_MERGED) return;

	struct merged_stream_data *forks = stream->data;

	forks->a->send(data, size, forks->a);
	forks->b->send(data, size, forks->b);
}

void ms_flush(FILE *stream) {
	if (stream->type != ST_MERGED) return;

	struct merged_stream_data *forks = stream->data;

	forks->a->flush(forks->a);
	forks->b->flush(forks->b);
}

void ms_reset(FILE *stream) {
	if (stream->type != ST_MERGED) return;

	struct merged_stream_data *forks = stream->data;

	forks->a->reset(forks->a);
	forks->b->reset(forks->b);
}

void merge_streams(
	FILE *dest,
	FILE *a,
	FILE *b
) {
	dest->type = ST_MERGED;
	struct merged_stream_data *data = kalloc(sizeof(struct merged_stream_data));

	data->a = a;
	data->b = b;

	dest->data_size = sizeof(struct merged_stream_data);
	dest->data = data;

	dest->send = &ms_send;
	dest->get = NULL;
	dest->flush = &ms_flush;
	dest->reset = &ms_reset;
}

FILE *get_fork_a(FILE *stream) {
	if (stream->type != ST_MERGED) return NULL;

	struct merged_stream_data *forks = stream->data;

	return forks->a;
}

FILE *get_fork_b(FILE *stream) {
	if (stream->type != ST_MERGED) return NULL;

	struct merged_stream_data *forks = stream->data;

	return forks->b;
}

