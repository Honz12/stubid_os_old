	.section .text
	.extern ps2_keyboard_irq_handler

	.globl isr_default
	.type isr_default, %function
isr_default:
	iretq
	.size isr_default, . - isr_default

	.globl irq1_keyboard_stub
	.type irq1_keyboard_stub, %function
irq1_keyboard_stub:
	// Save the caller-saved registers the C handler may clobber.
	pushq %rax
	pushq %rcx
	pushq %rdx
	pushq %rsi
	pushq %rdi
	pushq %r8
	pushq %r9
	pushq %r10
	pushq %r11

	// IRQ entry leaves RSP at 8 mod 16; after 8 pushes it is still 8 mod 16.
	// Pull it down to 16-byte alignment so `call` sees the SysV ABI layout.
	subq $8, %rsp

	call ps2_keyboard_irq_handler

	addq $8, %rsp

	popq %r11
	popq %r10
	popq %r9
	popq %r8
	popq %rdi
	popq %rsi
	popq %rdx
	popq %rcx
	popq %rax
	iretq
	.size irq1_keyboard_stub, . - irq1_keyboard_stub

	.section .note.GNU-stack, "", %progbits
