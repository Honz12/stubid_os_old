	.section .text
	.extern ps2_keyboard_irq_handler
	.extern sched_timer_tick
	.extern proc_trampoline
	.extern sched_exit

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

	.globl irq0_timer_stub
	.type irq0_timer_stub, %function
irq0_timer_stub:
	// Save caller-saved registers; 8 pushes + subq $8 aligns RSP to 16.
	pushq %rax
	pushq %rcx
	pushq %rdx
	pushq %rsi
	pushq %rdi
	pushq %r8
	pushq %r9
	pushq %r10
	pushq %r11

	call sched_timer_tick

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
	.size irq0_timer_stub, . - irq0_timer_stub

	.globl irq12_mouse_stub
	.type irq12_mouse_stub, %function
irq12_mouse_stub:
	pushq %rax
	pushq %rcx
	pushq %rdx
	pushq %rsi
	pushq %rdi
	pushq %r8
	pushq %r9
	pushq %r10
	pushq %r11

	call mouse_irq_handler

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
	.size irq12_mouse_stub, . - irq12_mouse_stub

	.globl sched_context_switch
	.type sched_context_switch, %function
sched_context_switch:
	// RDI = &prev->rsp, RSI = &next->rsp.
	// Called with RSP = 8 mod 16; 7 pushes (56 bytes) leave RSP 16-aligned.
	pushq %rbp
	pushq %rbx
	pushq %r12
	pushq %r13
	pushq %r14
	pushq %r15
	pushq $0                 // alignment pad (discarded on restore)

	movq %rsp, (%rdi)        // save current stack pointer
	movq (%rsi), %rsp        // load next stack pointer

	addq $8, %rsp            // discard alignment pad
	popq %r15
	popq %r14
	popq %r13
	popq %r12
	popq %rbx
	popq %rbp
	ret
	.size sched_context_switch, . - sched_context_switch

	.globl proc_bootstrap
	.type proc_bootstrap, %function
proc_bootstrap:
	// Entered via `ret` from sched_context_switch with RSP 16-aligned;
	// `call` pushes 8 so proc_trampoline sees the standard SysV entry alignment.
	call proc_trampoline
	call sched_exit
	ud2
	.size proc_bootstrap, . - proc_bootstrap

	.section .note.GNU-stack, "", %progbits
