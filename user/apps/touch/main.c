#include <syscalls.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: touch <path>...\n");
        return 1;
    }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        int fd = sys_open(argv[i], O_WRONLY | O_CREAT, 0644);
        if (fd < 0) {
            printf("touch: cannot touch '%s' (%d)\n", argv[i], fd);
            rc = 1;
        } else {
            sys_close(fd);
        }
    }
    return rc;
}
