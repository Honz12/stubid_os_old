#include <syscalls.h>
#include <stdio.h>

static long parse_int(const char *s) {
    long v = 0;
    if (!s || !*s) return -1;
    while (*s) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        s++;
    }
    return v;
}

struct timespec64 { long long tv_sec; long tv_nsec; };

int main(int argc, char **argv) {
    if (argc != 2) {
        printf("usage: sleep <seconds>\n");
        return 1;
    }
    long secs = parse_int(argv[1]);
    if (secs < 0) {
        printf("sleep: invalid seconds '%s'\n", argv[1]);
        return 1;
    }
    struct timespec64 req;
    req.tv_sec = secs;
    req.tv_nsec = 0;
    sys_nanosleep(&req, 0);
    return 0;
}
