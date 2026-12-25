#include <syscalls.h>

int main(int argc, char **argv);

__attribute__((naked, noreturn)) void _start(void) {
	__asm__ volatile(
		"xor %rbp, %rbp\n"
		"mov (%rsp), %rdi\n"      /* argc */
		"lea 8(%rsp), %rsi\n"     /* argv */
		"and $-16, %rsp\n"
		"call main\n"
		"mov %rax, %rdi\n"
		"mov $60, %rax\n"         /* SYS_exit */
		"syscall\n"
		"hlt\n"
	);
}
