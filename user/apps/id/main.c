#include <syscalls.h>
#include <stdio.h>

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int uid = sys_getuid();
    int gid = sys_getgid();
    int euid = sys_geteuid();
    int egid = sys_getegid();
    printf("uid=%d gid=%d euid=%d egid=%d\n", uid, gid, euid, egid);
    return 0;
}
