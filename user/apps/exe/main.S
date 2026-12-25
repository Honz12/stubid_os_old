	.global _start
	.section .text
_start:
	# write(1, msg, len)
	mov $1, %rax
	mov $1, %rdi
	lea msg(%rip), %rsi
	mov $msg_end-msg, %rdx
	syscall

	# exit(0)
	mov $60, %rax
	xor %rdi, %rdi
	syscall
1:	hlt
	jmp 1b

	.section .rodata
msg:
	.ascii "Hello from ring3 /exe!\n"
msg_end:
