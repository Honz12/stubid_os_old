#include <syscalls.h>
#include <stdio.h>
#include <string.h>

static int is_num(const char *s) {
    if (!s || !*s) return 0;
    while (*s) { if (*s < '0' || *s > '9') return 0; s++; }
    return 1;
}

static void copy_field(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = 0; return; }
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static void parse_stat(const char *buf, char *pid, size_t pidc, char *name, size_t namec, char *state, size_t statec, char *ticks, size_t ticksc) {
    copy_field(pid, pidc, "?");
    copy_field(name, namec, "?");
    copy_field(state, statec, "?");
    copy_field(ticks, ticksc, "0");

    const char *p = buf;
    while (*p) {
        char key[16];
        char val[64];
        size_t ki = 0, vi = 0;
        while (*p && *p != ' ' && *p != '\n' && ki + 1 < sizeof(key)) key[ki++] = *p++;
        key[ki] = 0;
        if (*p == ' ') p++;
        while (*p && *p != '\n' && vi + 1 < sizeof(val)) val[vi++] = *p++;
        val[vi] = 0;
        if (*p == '\n') p++;

        if (strcmp(key, "pid") == 0) copy_field(pid, pidc, val);
        else if (strcmp(key, "name") == 0) copy_field(name, namec, val);
        else if (strcmp(key, "state") == 0) copy_field(state, statec, val);
        else if (strcmp(key, "ticks") == 0) copy_field(ticks, ticksc, val);
    }
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int fd = sys_open("/proc", O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) fd = sys_open("/proc", O_RDONLY, 0);
    if (fd < 0) {
        printf("ps: cannot open /proc (%d)\n", fd);
        return 1;
    }

    printf("  PID NAME             STATE    TICKS\n");

    char buf[1024];
    for (;;) {
        long n = sys_getdents64(fd, buf, sizeof(buf));
        if (n < 0) {
            printf("ps: getdents64 failed (%ld)\n", n);
            sys_close(fd);
            return 1;
        }
        if (n == 0) break;

        long off = 0;
        while (off < n) {
            struct stubid_dirent64 *de = (struct stubid_dirent64 *)(buf + off);
            const char *dname = de->d_name;
            if (is_num(dname)) {
                char path[128];
                size_t i = 0;
                const char *prefix = "/proc/";
                while (*prefix && i + 1 < sizeof(path)) path[i++] = *prefix++;
                const char *q = dname;
                while (*q && i + 1 < sizeof(path)) path[i++] = *q++;
                const char *suffix = "/stat";
                while (*suffix && i + 1 < sizeof(path)) path[i++] = *suffix++;
                path[i] = 0;

                int sfd = sys_open(path, O_RDONLY, 0);
                if (sfd >= 0) {
                    char sbuf[256];
                    long r = sys_read(sfd, sbuf, sizeof(sbuf) - 1);
                    if (r < 0) r = 0;
                    sbuf[r] = 0;
                    sys_close(sfd);

                    char pid[16], name[32], state[16], ticks[24];
                    parse_stat(sbuf, pid, sizeof(pid), name, sizeof(name), state, sizeof(state), ticks, sizeof(ticks));
                    printf("%5s %-16s %-7s %8s\n", pid, name, state, ticks);
                }
            }
            off += de->d_reclen;
        }
    }

    sys_close(fd);
    return 0;
}
