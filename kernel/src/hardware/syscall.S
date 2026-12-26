	.section .text
	.extern syscall_dispatch
	.extern syscall_kernel_rsp
	.extern syscall_user_rsp

	.globl syscall_entry
	.type syscall_entry, %function
syscall_entry:
	// On entry: user RSP, RCX=user RIP, R11=user RFLAGS, RAX=syscall nr
	// Save user RSP, switch to kernel syscall stack.
	movq %rsp, syscall_user_rsp(%rip)
	movq syscall_kernel_rsp(%rip), %rsp

	// Build a frame (matches struct syscall_regs layout partially / pushed order)
	pushq syscall_user_rsp(%rip) // user rsp
	pushq %r11                   // rflags
	pushq %rcx                   // rip
	pushq %rax
	pushq %rdi
	pushq %rsi
	pushq %rdx
	pushq %r10
	pushq %r8
	pushq %r9
	pushq %rbx
	pushq %rbp
	pushq %r12
	pushq %r13
	pushq %r14
	pushq %r15

	movq %rsp, %rdi              // arg0 = pointer to saved regs
	call syscall_dispatch

	// syscall_dispatch stores the return value in the saved rax slot.
	popq %r15
	popq %r14
	popq %r13
	popq %r12
	popq %rbp
	popq %rbx
	popq %r9
	popq %r8
	popq %r10
	popq %rdx
	popq %rsi
	popq %rdi
	popq %rax                    // return value for userspace
	popq %rcx                    // rip
	popq %r11                    // rflags
	popq %rsp                    // user rsp
	sysretq
	.size syscall_entry, . - syscall_entry

	.globl user_entry_iretq
	.type user_entry_iretq, %function
user_entry_iretq:
	// RDI = user_rip, RSI = user_rsp
	mov $0x1B, %ax
	mov %ax, %ds
	mov %ax, %es
	mov %ax, %fs
	// keep GS as kernel data for now

	pushq $0x1B          // SS
	pushq %rsi           // RSP
	pushq $0x202         // RFLAGS (IF=1)
	pushq $0x23          // CS
	pushq %rdi           // RIP
	iretq
	.size user_entry_iretq, . - user_entry_iretq

	.section .note.GNU-stack, "", %progbits
