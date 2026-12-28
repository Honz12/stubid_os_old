#include <syscalls.h>
#include <stdio.h>

#define LINUX_REBOOT_MAGIC1  0xfee1deadUL
#define LINUX_REBOOT_MAGIC2  0x28121969UL
#define LINUX_REBOOT_CMD_POWER_OFF 0x4321fedcUL

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    sys_reboot(LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_POWER_OFF, 0);
    printf("shutdown: failed\n");
    return 1;
}
