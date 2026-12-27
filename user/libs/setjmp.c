#include "setjmp.h"

__attribute__((naked)) int setjmp(jmp_buf env __attribute__((unused))) {
    __asm__ volatile(
        "mov %rbx, (%rdi)\n"
        "mov %rbp, 8(%rdi)\n"
        "mov %r12, 16(%rdi)\n"
        "mov %r13, 24(%rdi)\n"
        "mov %r14, 32(%rdi)\n"
        "mov %r15, 40(%rdi)\n"
        "lea 8(%rsp), %rax\n"
        "mov %rax, 48(%rdi)\n"
        "mov (%rsp), %rax\n"
        "mov %rax, 56(%rdi)\n"
        "xor %eax, %eax\n"
        "ret\n"
    );
}

__attribute__((naked, noreturn)) void longjmp(jmp_buf env __attribute__((unused)), int val __attribute__((unused))) {
    __asm__ volatile(
        "mov %esi, %eax\n"
        "test %eax, %eax\n"
        "jnz 1f\n"
        "mov $1, %eax\n"
        "1:\n"
        "mov (%rdi), %rbx\n"
        "mov 8(%rdi), %rbp\n"
        "mov 16(%rdi), %r12\n"
        "mov 24(%rdi), %r13\n"
        "mov 32(%rdi), %r14\n"
        "mov 40(%rdi), %r15\n"
        "mov 48(%rdi), %rsp\n"
        "jmp *56(%rdi)\n"
    );
}
