#include <syscalls.h>

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    sys_sched_yield();
    return 0;
}
