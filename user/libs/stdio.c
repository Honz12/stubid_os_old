#include "stdio.h"

static unsigned char stdin_buf[STUBID_BUFSIZ];
static unsigned char stdout_buf[STUBID_BUFSIZ];
static unsigned char stderr_buf[STUBID_BUFSIZ];

static FILE static_stdin  = {0, 0, 1, 0, 0, 0, 0, _IOLBF, 0, stdin_buf,  STUBID_BUFSIZ, 0, 0};
static FILE static_stdout = {1, 0, 0, 1, 0, 0, 0, _IOLBF, 0, stdout_buf, STUBID_BUFSIZ, 0, 0};
static FILE static_stderr = {2, 0, 0, 1, 0, 0, 0, _IONBF, 0, stderr_buf, 0, 0, 0};

FILE *stdin  = &static_stdin;
FILE *stdout = &static_stdout;
FILE *stderr = &static_stderr;

#define FILE_POOL_MAX 8
static FILE file_pool[FILE_POOL_MAX];
static unsigned char file_buf_pool[FILE_POOL_MAX][STUBID_BUFSIZ];
static int file_pool_used[FILE_POOL_MAX];

static void *memzero(void *p, size_t n) {
    unsigned char *c = (unsigned char *)p;
    for (size_t i = 0; i < n; i++) c[i] = 0;
    return p;
}

static FILE *file_alloc(void) {
    for (int i = 0; i < FILE_POOL_MAX; i++) {
        if (!file_pool_used[i]) {
            file_pool_used[i] = 1;
            memzero(&file_pool[i], sizeof(file_pool[i]));
            file_pool[i].buf = file_buf_pool[i];
            file_pool[i].buf_size = STUBID_BUFSIZ;
            file_pool[i].buf_mode = _IOFBF;
            file_pool[i].own_fd = 1;
            return &file_pool[i];
        }
    }
    return NULL;
}

static void file_free(FILE *f) {
    for (int i = 0; i < FILE_POOL_MAX; i++) {
        if (f == &file_pool[i]) {
            file_pool_used[i] = 0;
            return;
        }
    }
}

static int parse_mode(const char *mode, int *flags, int *readable, int *writable) {
    if (!mode || !mode[0]) return -1;
    *flags = 0; *readable = 0; *writable = 0;
    int plus = 0;
    for (const char *p = mode + 1; *p; p++) {
        if (*p == '+') plus = 1;
        /* 'b', 'x', etc. ignored for now */
    }
    switch (mode[0]) {
        case 'r':
            *readable = 1; *writable = plus;
            *flags = plus ? O_RDWR : O_RDONLY;
            break;
        case 'w':
            *readable = plus; *writable = 1;
            *flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
            break;
        case 'a':
            *readable = plus; *writable = 1;
            *flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
            break;
        default:
            return -1;
    }
    return 0;
}

static int flush_write(FILE *stream) {
    if (!stream || !stream->writable || !stream->buf_dirty) return 0;
    size_t off = 0;
    while (off < stream->buf_pos) {
        stubid_ssize_t r = sys_write(stream->fd, stream->buf + off, stream->buf_pos - off);
        if (r < 0) { stream->error = 1; return EOF; }
        if (r == 0) { stream->error = 1; return EOF; }
        off += (size_t)r;
    }
    stream->buf_pos = 0;
    stream->buf_dirty = 0;
    return 0;
}

static int refill_read(FILE *stream) {
    if (!stream || !stream->readable) return EOF;
    stream->buf_pos = 0;
    stream->buf_end = 0;
    stubid_ssize_t r = sys_read(stream->fd, stream->buf, stream->buf_size);
    if (r < 0) { stream->error = 1; return EOF; }
    if (r == 0) { stream->eof = 1; return EOF; }
    stream->buf_end = (size_t)r;
    return 0;
}

FILE *fopen(const char *path, const char *mode) {
    int flags, readable, writable;
    if (parse_mode(mode, &flags, &readable, &writable) < 0) return NULL;
    int fd = sys_open(path, flags, 0644);
    if (fd < 0) return NULL;

    FILE *f = file_alloc();
    if (!f) { sys_close(fd); return NULL; }
    f->fd = fd;
    f->flags = flags;
    f->readable = readable;
    f->writable = writable;
    f->buf_mode = _IOFBF;
    f->buf = f->buf; /* keep assigned */
    f->buf_size = STUBID_BUFSIZ;
    return f;
}

int fflush(FILE *stream) {
    if (!stream) return 0;
    if (stream->writable) return flush_write(stream);
    if (stream->readable) {
        /* discard unread buffered input and sync position */
        if (stream->buf_pos < stream->buf_end) {
            long delta = (long)(stream->buf_end - stream->buf_pos);
            sys_lseek(stream->fd, -delta, SEEK_CUR);
        }
        stream->buf_pos = 0;
        stream->buf_end = 0;
    }
    return 0;
}

int fclose(FILE *stream) {
    if (!stream) return EOF;
    int rc = 0;
    if (fflush(stream) == EOF) rc = EOF;
    if (stream->own_fd) {
        if (sys_close(stream->fd) < 0) rc = EOF;
    }
    if (stream == stdin || stream == stdout || stream == stderr) return rc;
    file_free(stream);
    return rc;
}

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (!ptr || !stream || !stream->readable || size == 0 || nmemb == 0) return 0;
    if (stream->writable && stream->buf_dirty) fflush(stream);

    size_t total = size * nmemb;
    size_t done = 0;
    unsigned char *out = (unsigned char *)ptr;
    while (done < total) {
        if (stream->buf_pos >= stream->buf_end) {
            if (stream->eof) break;
            if (refill_read(stream) != 0) break;
        }
        size_t avail = stream->buf_end - stream->buf_pos;
        size_t want = total - done;
        size_t take = avail < want ? avail : want;
        for (size_t i = 0; i < take; i++) out[done + i] = stream->buf[stream->buf_pos + i];
        stream->buf_pos += take;
        done += take;
        if (stream->buf_mode == _IONBF) break;
    }
    return done / size;
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (!ptr || !stream || !stream->writable || size == 0 || nmemb == 0) return 0;
    const unsigned char *in = (const unsigned char *)ptr;
    size_t total = size * nmemb;
    size_t done = 0;

    while (done < total) {
        if (stream->buf_mode == _IONBF || stream->buf_size == 0) {
            stubid_ssize_t r = sys_write(stream->fd, in + done, total - done);
            if (r <= 0) { stream->error = 1; break; }
            done += (size_t)r;
            continue;
        }

        size_t space = stream->buf_size - stream->buf_pos;
        size_t want = total - done;
        size_t take = space < want ? space : want;
        for (size_t i = 0; i < take; i++) stream->buf[stream->buf_pos + i] = in[done + i];
        stream->buf_pos += take;
        stream->buf_dirty = 1;
        done += take;

        if (stream->buf_mode == _IOLBF) {
            /* flush if newline present in buffered range */
            int has_nl = 0;
            for (size_t i = 0; i < stream->buf_pos; i++) {
                if (stream->buf[i] == '\n') { has_nl = 1; break; }
            }
            if (has_nl) {
                if (flush_write(stream) == EOF) break;
            }
        }

        if (stream->buf_pos >= stream->buf_size) {
            if (flush_write(stream) == EOF) break;
        }
    }
    return done / size;
}

int fseek(FILE *stream, long offset, int whence) {
    if (!stream) return -1;
    if (fflush(stream) == EOF) return -1;
    stream->buf_pos = 0;
    stream->buf_end = 0;
    stream->eof = 0;
    long r = sys_lseek(stream->fd, offset, whence);
    if (r < 0) { stream->error = 1; return -1; }
    return 0;
}

long ftell(FILE *stream) {
    if (!stream) return -1L;
    long pos = sys_lseek(stream->fd, 0, SEEK_CUR);
    if (pos < 0) return -1L;
    if (stream->readable) {
        pos -= (long)(stream->buf_end - stream->buf_pos);
    } else if (stream->writable && stream->buf_dirty) {
        pos += (long)stream->buf_pos;
    }
    return pos;
}

int fileno(FILE *stream) { return stream ? stream->fd : -1; }
int feof(FILE *stream) { return stream ? stream->eof : 0; }
int ferror(FILE *stream) { return stream ? stream->error : 0; }
void clearerr(FILE *stream) { if (stream) { stream->eof = 0; stream->error = 0; } }

int setvbuf(FILE *stream, char *buf, int mode, size_t size) {
    if (!stream) return -1;
    fflush(stream);
    stream->buf_mode = mode;
    if (mode == _IONBF) {
        stream->buf = NULL;
        stream->buf_size = 0;
    } else if (buf && size > 0) {
        stream->buf = (unsigned char *)buf;
        stream->buf_size = size;
    }
    stream->buf_pos = 0;
    stream->buf_end = 0;
    stream->buf_dirty = 0;
    return 0;
}

int fputc(int c, FILE *stream) {
    unsigned char ch = (unsigned char)c;
    if (fwrite(&ch, 1, 1, stream) != 1) return EOF;
    return (unsigned char)c;
}

int fputs(const char *s, FILE *stream) {
    if (!s) return EOF;
    size_t n = 0; while (s[n]) n++;
    if (n && fwrite(s, 1, n, stream) != n) return EOF;
    return 0;
}

int putchar(int c) { return fputc(c, stdout); }
int puts(const char *s) {
    if (fputs(s, stdout) == EOF) return EOF;
    return fputc('\n', stdout);
}
