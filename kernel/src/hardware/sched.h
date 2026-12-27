#pragma once

#include <stdint.h>
#include <stddef.h>

#define MAX_PROCESSES 32
#define PROC_NAME_LEN 16
#define PROC_STACK_SIZE (32 * 1024)
#define PROC_MAX_FDS 16
#define PROC_CWD_LEN 256

typedef enum {
	PROC_UNUSED = 0,
	PROC_RUNNABLE,
	PROC_RUNNING,
	PROC_BLOCKED,
	PROC_EXITED
} proc_state_t;

typedef void (*proc_entry_t)(void *);

typedef enum {
	FD_NONE = 0,
	FD_CONSOLE_IN,
	FD_CONSOLE_OUT,
	FD_FAT32,
	FD_FAT32_DIR
} fd_kind_t;

typedef struct {
	fd_kind_t kind;
	int flags;
	uint32_t refcount;
	void *obj; /* kernel FILE* for FAT32, fat32_dir_t* for dir, NULL for console */
} fd_entry_t;

struct process {
	uint64_t pid;
	char name[PROC_NAME_LEN];
	proc_state_t state;
	uint64_t rsp;          // saved kernel RSP (callee-saved context)
	uint64_t stack_base;   // kernel stack allocation (0 for the initial boot stack)
	uint64_t stack_size;
	uint64_t ticks;        // scheduled slices/timeslices executed
	proc_entry_t entry;
	void *arg;

	// Ring-3 / executable support
	int is_user;
	uint64_t cr3;          // process page table root (physical)
	uint64_t user_rsp;     // initial/last user RSP
	uint64_t user_rip;     // initial user RIP
	uint64_t kernel_stack_top; // TSS.RSP0 / syscall kernel stack top
	uint64_t image_base;   // loaded ELF image (kernel-mapped) for cleanup
	uint64_t image_size;
	int exit_code;
	int waited;

	char cwd[PROC_CWD_LEN];
	fd_entry_t fds[PROC_MAX_FDS];
	uint8_t fpu_state[512] __attribute__((aligned(16)));
};

// Initialize the scheduler with the current execution context as pid 1
// ("shell"), and start the PIT timer (100 Hz). Call after GDT/IDT/PIC setup.
void sched_init(void);
int sched_tick_hz(void);
uint64_t sched_jiffies(void);

// Create a new runnable kernel process with its own 32 KiB stack.
// Returns the new pid, or 0 on failure.
uint64_t sched_create(const char *name, proc_entry_t entry, void *arg);

// Create a ring-3 user process from an already-loaded ELF image.
// entry_rip/rsp are user virtual addresses; cr3 is physical PML4 address.
// The kernel takes ownership of image_base..+image_size (kalloc'd) for cleanup.
uint64_t sched_create_user(const char *name, uint64_t cr3, uint64_t entry_rip,
                           uint64_t user_rsp, uint64_t image_base, uint64_t image_size);

// Terminate the calling process (never returns).
void sched_exit(void);
void sched_set_exit_code(int code);
int sched_wait(uint64_t pid, int *exit_code);

// Voluntarily give up the CPU to the next runnable process.
void sched_yield(void);

// Yield only if the timer has requested a reschedule.
void sched_maybe_yield(void);

// Block/unblock a process.
void sched_block(void);
int sched_unblock(uint64_t pid);

// Terminate another process (cannot kill pid 1 or self). Returns 0 on success.
int sched_kill(uint64_t pid);

struct process *sched_current(void);
struct process *sched_by_pid(uint64_t pid);
int sched_list(void (*cb)(const struct process *, void *), void *ctx);

void sched_set_fg_pid(uint64_t pid);
uint64_t sched_get_fg_pid(void);
void sched_request_kill_fg(void);

// Called from the IRQ0 stub on every PIT tick.
void sched_timer_tick(void);

// Assembly callee-saved context switch: saves into *prev_rsp, loads *next_rsp.
void sched_context_switch(uint64_t *prev_rsp, uint64_t *next_rsp);
