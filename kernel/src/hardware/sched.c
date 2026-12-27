#include "sched.h"
#include "spinlock.h"
#include "pit.h"
#include "pic.h"
#include "kalloc.h"
#include "serial.h"
#include "../libs/stdio.h"
#include "../libs/string.h"
#include "../memory.h"

#include "gdt.h"
#include "page_alloc.h"
#include "fd.h"
extern uint64_t syscall_kernel_rsp;
static uint64_t kernel_cr3 = 0;


#define SCHED_TIMER_HZ 100

extern void proc_bootstrap(void);

static struct process procs[MAX_PROCESSES];
static struct process *current_proc = NULL;
static uint64_t next_pid = 1;
static uint64_t jiffies = 0;
static volatile int resched_requested = 0;
static volatile int force_switch = 0;
static spinlock_t sched_lock = 0;
static volatile uint64_t fg_pid = 0;
static uint8_t default_fpu_state[512] __attribute__((aligned(16)));

static void proc_name_copy(char *dst, const char *src) {
	size_t i = 0;
	if (src) {
		while (src[i] && i + 1 < PROC_NAME_LEN) {
			dst[i] = src[i];
			i++;
		}
	}
	dst[i] = '\0';
}

static struct process *find_slot(uint64_t pid) {
	for (int i = 0; i < MAX_PROCESSES; i++) {
		if (procs[i].state != PROC_UNUSED && procs[i].pid == pid) return &procs[i];
	}
	return NULL;
}

static struct process *pick_next(const struct process *prev) {
	int start = 0;
	if (prev) {
		for (int i = 0; i < MAX_PROCESSES; i++) {
			if (&procs[i] == prev) { start = i + 1; break; }
		}
	}
	for (int n = 0; n < MAX_PROCESSES; n++) {
		struct process *p = &procs[(start + n) % MAX_PROCESSES];
		if (p->state == PROC_RUNNABLE || p->state == PROC_RUNNING) return p;
	}
	return NULL;
}

// Free stacks/images of exited processes from a different process's kernel stack.
static void sched_reap_except(const struct process *a, const struct process *b) {
	uint64_t stacks[MAX_PROCESSES];
	uint64_t images[MAX_PROCESSES];
	struct process *exited[MAX_PROCESSES];
	int sc = 0, ic = 0, ec = 0;

	uint64_t flags = spin_lock_irq(&sched_lock);
	for (int i = 0; i < MAX_PROCESSES; i++) {
		struct process *p = &procs[i];
		if (p == a || p == b) continue;
		if (p->state == PROC_EXITED) {
			if (ec < MAX_PROCESSES) exited[ec++] = p;
			if (p->stack_base) { stacks[sc++] = p->stack_base; p->stack_base = 0; p->rsp = 0; }
			if (p->image_base) { images[ic++] = p->image_base; p->image_base = 0; p->image_size = 0; }
		}
	}
	spin_unlock_irq(&sched_lock, flags);

	for (int i = 0; i < ec; i++) fd_close_all(exited[i]);
	for (int i = 0; i < sc; i++) kfree((void *)stacks[i]);
	for (int i = 0; i < ic; i++) kfree((void *)images[i]);
}

void proc_trampoline(void) {
	struct process *p = sched_current();
	fprintf(&serial, "sched: started pid=%lu name=%s\n",
	        (unsigned long)(p ? p->pid : 0), p ? p->name : "?");
	if (p && p->entry) p->entry(p->arg);
	sched_exit();
}

void sched_init(void) {
	uint64_t flags = spin_lock_irq(&sched_lock);

	for (int i = 0; i < MAX_PROCESSES; i++) {
		procs[i].pid = 0;
		procs[i].name[0] = '\0';
		procs[i].state = PROC_UNUSED;
		procs[i].rsp = 0;
		procs[i].stack_base = 0;
		procs[i].stack_size = 0;
		procs[i].ticks = 0;
		procs[i].entry = NULL;
		procs[i].arg = NULL;
		procs[i].is_user = 0;
		procs[i].cr3 = 0;
		procs[i].user_rsp = 0;
		procs[i].user_rip = 0;
		procs[i].kernel_stack_top = 0;
		procs[i].image_base = 0;
		procs[i].image_size = 0;
		procs[i].exit_code = 0;
		procs[i].waited = 0;
		for (int j=0;j<512;j++) procs[i].fpu_state[j]=0;
	}

	__asm__ volatile("fninit" ::: "memory");
	__asm__ volatile("fxsave64 %0" : "=m"(default_fpu_state));

	procs[0].pid = next_pid++;
	proc_name_copy(procs[0].name, "shell");
	procs[0].state = PROC_RUNNING;
	memcpy(procs[0].fpu_state, default_fpu_state, sizeof(default_fpu_state));
	procs[0].rsp = 0; // running on the initial boot stack
	current_proc = &procs[0];
	kernel_cr3 = vmm_current_pml4();
	fd_init_std(&procs[0]);

	pit_init(SCHED_TIMER_HZ);
	spin_unlock_irq(&sched_lock, flags);

	fprintf(&serial, "sched: init pid=%lu timer=%dHz\n",
	        (unsigned long)procs[0].pid, SCHED_TIMER_HZ);
}

int sched_tick_hz(void) {
	return SCHED_TIMER_HZ;
}

uint64_t sched_jiffies(void) {
	return jiffies;
}

uint64_t sched_create(const char *name, proc_entry_t entry, void *arg) {
	if (!entry) return 0;

	void *stack = kalloc(PROC_STACK_SIZE);
	if (!stack) return 0;

	uint64_t flags = spin_lock_irq(&sched_lock);
	struct process *slot = NULL;
	for (int i = 0; i < MAX_PROCESSES; i++) {
		if (procs[i].state == PROC_UNUSED || procs[i].state == PROC_EXITED) {
			slot = &procs[i];
			break;
		}
	}
	if (!slot) {
		spin_unlock_irq(&sched_lock, flags);
		kfree(stack);
		return 0;
	}

	// Build the callee-saved frame expected by sched_context_switch:
	//   [rsp+0]  alignment pad (discarded via addq $8)
	//   [rsp+8]  r15
	//   [rsp+16] r14
	//   [rsp+24] r13
	//   [rsp+32] r12
	//   [rsp+40] rbx
	//   [rsp+48] rbp
	//   [rsp+56] return address -> proc_bootstrap
	uint64_t top = ((uint64_t)stack + PROC_STACK_SIZE) & ~15ULL;
	uint64_t *sp = (uint64_t *)top;
	*--sp = 0;                             // extra stack slot / fake caller ret
	*--sp = (uint64_t)&proc_bootstrap;     // ret target
	for (int i = 0; i < 6; i++) *--sp = 0; // rbp, rbx, r12, r13, r14, r15
	*--sp = 0;                             // alignment pad

	slot->pid = next_pid++;
	proc_name_copy(slot->name, name);
	memcpy(slot->fpu_state, default_fpu_state, sizeof(default_fpu_state));
	memcpy(slot->fpu_state, default_fpu_state, sizeof(default_fpu_state));
	slot->state = PROC_RUNNABLE;
	slot->rsp = (uint64_t)sp;
	slot->stack_base = (uint64_t)stack;
	slot->stack_size = PROC_STACK_SIZE;
	slot->ticks = 0;
	slot->entry = entry;
	slot->arg = arg;
	slot->is_user = 0;
	slot->cr3 = 0;
	slot->user_rsp = 0;
	slot->user_rip = 0;
	slot->kernel_stack_top = top;
	slot->image_base = 0;
	slot->image_size = 0;
	slot->exit_code = 0;
	slot->waited = 0;
	fd_clone_std(slot, current_proc);

	uint64_t pid = slot->pid;
	spin_unlock_irq(&sched_lock, flags);
	return pid;
}

static void sched_do_switch(void) {
	uint64_t dummy = 0;
	uint64_t flags = spin_lock_irq(&sched_lock);
	resched_requested = 0;
	force_switch = 0;

	struct process *prev = current_proc;
	struct process *next = pick_next(prev);
	if (!next || next == prev) {
		spin_unlock_irq(&sched_lock, flags);
		return;
	}

	if (prev && prev->state == PROC_RUNNING) prev->state = PROC_RUNNABLE;
	next->state = PROC_RUNNING;
	current_proc = next;

	if (next->kernel_stack_top) {
		tss_set_rsp0(next->kernel_stack_top);
		syscall_kernel_rsp = next->kernel_stack_top;
	}
	{
		uint64_t target_cr3 = next->is_user && next->cr3 ? next->cr3 : kernel_cr3;
		if (target_cr3) vmm_switch(target_cr3);
	}

	uint64_t *prev_rsp = prev ? &prev->rsp : &dummy;
	uint64_t *next_rsp = &next->rsp;
	spin_unlock_irq(&sched_lock, flags);

	sched_reap_except(prev, next);
	if (prev) __asm__ volatile("fxsave64 %0" : "=m"(prev->fpu_state));
	__asm__ volatile("fxrstor64 %0" :: "m"(next->fpu_state));
	sched_context_switch(prev_rsp, next_rsp);
}

void sched_exit(void) {
	uint64_t dummy = 0;
	struct process *prev0 = current_proc;
	if (prev0) fd_close_all(prev0);
	uint64_t flags = spin_lock_irq(&sched_lock);
	struct process *prev = current_proc;
	if (prev) prev->state = PROC_EXITED;

	struct process *next = pick_next(prev);
	if (!next) {
		current_proc = NULL;
		spin_unlock_irq(&sched_lock, flags);
		for (;;) __asm__ volatile("sti\n\thlt" ::: "memory");
	}

	next->state = PROC_RUNNING;
	current_proc = next;
	if (next->kernel_stack_top) {
		tss_set_rsp0(next->kernel_stack_top);
		syscall_kernel_rsp = next->kernel_stack_top;
	}
	{
		uint64_t target_cr3 = next->is_user && next->cr3 ? next->cr3 : kernel_cr3;
		if (target_cr3) vmm_switch(target_cr3);
	}
	uint64_t *prev_rsp = prev ? &prev->rsp : &dummy;
	uint64_t *next_rsp = &next->rsp;
	spin_unlock_irq(&sched_lock, flags);

	sched_reap_except(prev, next);
	if (prev) __asm__ volatile("fxsave64 %0" : "=m"(prev->fpu_state));
	__asm__ volatile("fxrstor64 %0" :: "m"(next->fpu_state));
	sched_context_switch(prev_rsp, next_rsp);
	for (;;) {} // never reached
}

void sched_yield(void) {
	force_switch = 1;
	sched_maybe_yield();
}

void sched_maybe_yield(void) {
	if (resched_requested || force_switch) sched_do_switch();
}

void sched_block(void) {
	uint64_t flags = spin_lock_irq(&sched_lock);
	if (current_proc && current_proc->pid != 1) {
		current_proc->state = PROC_BLOCKED;
	}
	spin_unlock_irq(&sched_lock, flags);
	sched_yield();
}

int sched_unblock(uint64_t pid) {
	uint64_t flags = spin_lock_irq(&sched_lock);
	struct process *p = find_slot(pid);
	if (!p || p->state != PROC_BLOCKED) {
		spin_unlock_irq(&sched_lock, flags);
		return 1;
	}
	p->state = PROC_RUNNABLE;
	spin_unlock_irq(&sched_lock, flags);
	return 0;
}

int sched_kill(uint64_t pid) {
	if (pid == 1 || (current_proc && pid == current_proc->pid)) return 1;

	uint64_t flags = spin_lock_irq(&sched_lock);
	struct process *p = find_slot(pid);
	if (!p || p->state == PROC_UNUSED || p->state == PROC_EXITED) {
		spin_unlock_irq(&sched_lock, flags);
		return 1;
	}
	p->state = PROC_EXITED;
	spin_unlock_irq(&sched_lock, flags);
	return 0;
}

struct process *sched_current(void) {
	return current_proc;
}

struct process *sched_by_pid(uint64_t pid) {
	return find_slot(pid);
}

int sched_list(void (*cb)(const struct process *, void *), void *ctx) {
	if (!cb) return 0;
	int count = 0;
	uint64_t flags = spin_lock_irq(&sched_lock);
	for (int i = 0; i < MAX_PROCESSES; i++) {
		if (procs[i].state != PROC_UNUSED && procs[i].state != PROC_EXITED) {
			cb(&procs[i], ctx);
			count++;
		}
	}
	spin_unlock_irq(&sched_lock, flags);
	return count;
}

// Called from the IRQ0 stub. Interrupts are disabled on entry; only set the
// reschedule flag and return. The actual context switch happens in
// sched_maybe_yield() from normal process context with interrupts enabled.

extern void user_entry_iretq(uint64_t rip, uint64_t rsp);

static void user_trampoline(void *unused) {
	(void)unused;
	struct process *p = sched_current();
	if (!p) sched_exit();
	// Set TSS/kernel rsp for syscalls/interrupts coming from ring3.
	tss_set_rsp0(p->kernel_stack_top);
	syscall_kernel_rsp = p->kernel_stack_top;
	fprintf(&serial, "sched: enter ring3 pid=%lu rip=0x%lx rsp=0x%lx\n",
	        (unsigned long)p->pid, (unsigned long)p->user_rip, (unsigned long)p->user_rsp);
	user_entry_iretq(p->user_rip, p->user_rsp);
	// never returns
	sched_exit();
}

uint64_t sched_create_user(const char *name, uint64_t cr3, uint64_t entry_rip,
                           uint64_t user_rsp, uint64_t image_base, uint64_t image_size) {
	(void)cr3; // single address-space MVP (identity-mapped higher-half kernel) - ring3 runs in same CR3 for now
	void *stack = kalloc(PROC_STACK_SIZE);
	if (!stack) return 0;

	uint64_t flags = spin_lock_irq(&sched_lock);
	struct process *slot = NULL;
	for (int i = 0; i < MAX_PROCESSES; i++) {
		if (procs[i].state == PROC_UNUSED || procs[i].state == PROC_EXITED) {
			slot = &procs[i];
			break;
		}
	}
	if (!slot) {
		spin_unlock_irq(&sched_lock, flags);
		kfree(stack);
		return 0;
	}

	uint64_t top = ((uint64_t)stack + PROC_STACK_SIZE) & ~15ULL;
	uint64_t *sp = (uint64_t *)top;
	*--sp = 0;                              // fake caller ret
	*--sp = (uint64_t)&proc_bootstrap;      // ret -> proc_bootstrap
	for (int i = 0; i < 6; i++) *--sp = 0;  // rbp,rbx,r12-r15
	*--sp = 0;                              // align pad

	slot->pid = next_pid++;
	proc_name_copy(slot->name, name);
	slot->state = PROC_RUNNABLE;
	slot->rsp = (uint64_t)sp;
	slot->stack_base = (uint64_t)stack;
	slot->stack_size = PROC_STACK_SIZE;
	slot->ticks = 0;
	slot->entry = &user_trampoline;
	slot->arg = NULL;
	slot->is_user = 1;
	slot->cr3 = cr3;
	slot->user_rsp = user_rsp;
	slot->user_rip = entry_rip;
	slot->kernel_stack_top = top;
	slot->image_base = image_base;
	slot->image_size = image_size;
	slot->exit_code = 0;
	slot->waited = 0;
	fd_clone_std(slot, current_proc);

	uint64_t pid = slot->pid;
	spin_unlock_irq(&sched_lock, flags);
	return pid;
}

int sched_wait(uint64_t pid, int *exit_code) {
	for (;;) {
		uint64_t flags = spin_lock_irq(&sched_lock);
		struct process *p = find_slot(pid);
		if (!p) { spin_unlock_irq(&sched_lock, flags); return -1; }
		if (p->state == PROC_EXITED) {
			if (exit_code) *exit_code = p->exit_code;
			p->waited = 1;
			// allow reap now
			spin_unlock_irq(&sched_lock, flags);
			return 0;
		}
		spin_unlock_irq(&sched_lock, flags);
		sched_maybe_yield();
		__asm__ volatile("hlt" ::: "memory");
	}
}

void sched_set_exit_code(int code) {
	struct process *p = sched_current();
	if (p) p->exit_code = code;
}

void sched_set_fg_pid(uint64_t pid) {
	fg_pid = pid;
}

uint64_t sched_get_fg_pid(void) {
	return fg_pid;
}

void sched_request_kill_fg(void) {
	uint64_t pid = fg_pid;
	if (pid == 0 || pid == 1) return;
	// Mark foreground process as exited.
	uint64_t flags = spin_lock_irq(&sched_lock);
	struct process *p = find_slot(pid);
	if (p && p->state != PROC_UNUSED && p->state != PROC_EXITED) {
		p->exit_code = 130; // SIGINT-like
		p->state = PROC_EXITED;
	}
	spin_unlock_irq(&sched_lock, flags);
}

void sched_timer_tick(void) {
	jiffies++;
	struct process *p = current_proc;
	if (p && p->state == PROC_RUNNING) p->ticks++;
	resched_requested = 1;
	pic_send_eoi(0);
}
