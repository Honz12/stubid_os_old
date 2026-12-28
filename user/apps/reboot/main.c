#include <syscalls.h>
#include <stdio.h>

#define LINUX_REBOOT_MAGIC1  0xfee1deadUL
#define LINUX_REBOOT_MAGIC2  0x28121969UL
#define LINUX_REBOOT_CMD_RESTART 0x01234567UL
#define LINUX_REBOOT_CMD_POWER_OFF 0x4321fedcUL

int main(int argc, char **argv) {
	unsigned long cmd = LINUX_REBOOT_CMD_RESTART;
	if (argc > 1 && argv[1][0] == '-' && argv[1][1] == 'p') {
		cmd = LINUX_REBOOT_CMD_POWER_OFF;
	}
	sys_reboot(LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, cmd, 0);
	printf("reboot: failed\n");
	return 1;
}
