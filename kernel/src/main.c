#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdnoreturn.h>
#include <limine.h>
#include "display/term.h"
#include "libs/stdio.h"
#include "input/keyboard.h"
#include "hardware/usb_kbd.h"
#include "hardware/mouse.h"
#include "hardware/apic.h"
#include "hardware/gdt.h"
#include "hardware/idt.h"
#include "hardware/interrupts.h"
#include "hardware/pic.h"
#include "hardware/serial.h"
#include "hardware/page_alloc.h"
#include "hardware/sched.h"
#include "hardware/time.h"
#include "hardware/syscall.h"
#include "hardware/block.h"
#include "fonts/jbr_12_font.h"
#include "shell.h"

#define MAIN_DISK_ID "disk0"
#define COMMAND_BUFFER_SIZE 64
#define TERM_PADDING 4

// Set the base revision to 6, this is recommended as this is the latest base
// revision described by the Limine boot protocol specification. See
// specification for further info.
__attribute__((used, section(".limine_requests")))
volatile uint64_t limine_base_revision[] = LIMINE_BASE_REVISION(6);

// The Limine requests can be placed anywhere, but it is important that the
// compiler does not optimise them away, so, usually, they should be made
// volatile or equivalent, _and_ they should be accessed at least once or
// marked as used with the "used" attribute as done here.
__attribute__((used, section(".limine_requests")))
volatile struct limine_framebuffer_request framebuffer_request = {
	.id = LIMINE_FRAMEBUFFER_REQUEST_ID,
	.revision = 0
};

// Halt and catch fire function.
static noreturn void hcf(void) {
	for (;;) {
		asm volatile ("hlt" ::: "memory");
	}
}

static void cpu_enable_sse(void) {
	uint64_t cr0;
	__asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
	cr0 &= ~(1ULL << 2); /* EM = 0 */
	cr0 |=  (1ULL << 1); /* MP = 1 */
	cr0 &= ~(1ULL << 3); /* TS = 0 */
	__asm__ volatile("mov %0, %%cr0" :: "r"(cr0) : "memory");

	uint64_t cr4;
	__asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
	cr4 |= (1ULL << 9);  /* OSFXSR */
	cr4 |= (1ULL << 10); /* OSXMMEXCPT */
	__asm__ volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
}

void shell_like_readln(char *buffer, char *last_buffer, size_t size) {
	if (!buffer || size == 0) return;

	buffer[0] = 0;
	uint32_t p = 0;

	puts("_\b");

	while (1) {
		int c = getc();

		if (c == KEY_UP) {
			//fputs(&serial, "Recovering last_buffer...\n");
			memcpy(buffer, last_buffer, size);
			puts(" \b");
			while (p) {
				puts("\b \b");
				p--;
			}
			p = 0;
			char *str = buffer;
			while (*str) {
				putc(*str);
				str++;
				p++;
			}
			puts("_\b");
		}

		if (c == '\n' || c == '\r') {
			puts(" \n");
			buffer[p] = 0;
			return;
		}

		if (c == KEY_BACKSPACE || c == '\b') {
			if (p > 0) {
				p--;
				buffer[p] = 0;
				puts("\b_ \b\b");
			}
			continue;
		}

		if (c < 0x20 || c > 0x7E) continue;

		if (p < size - 1) {
			putc((char)c);
			puts("_\b");

			buffer[p] = (char)c;
			p++;
			buffer[p] = 0;
		}
	}
}

void print_ascii_image(char *img, size_t width, size_t height, uint8_t x, uint8_t y, FILE *term) {
	for (int dy = 0; dy < height; dy++) {
		//fprintf(&serial, "X: %d, Y: %d\n", x, y + dy);
		term_goto(term, x, y + dy);
		for (int dx = 0; dx < width; dx++) {
			char c = img[dx + dy * width];
			fputc(term, c);
		}
	}
}

void print_block_image(
	struct limine_framebuffer *fb, char *img, size_t width, size_t height,
	uint32_t x, uint32_t y,
	uint32_t bw, uint32_t bh,
	char fill_char, Color fg, Color bg
) {
	for (int dy = 0; dy < height; dy++) {
		for (int dx = 0; dx < width; dx++) {
			char c = img[dx + dy * width];
			if (c == fill_char) {
				fb_draw_rect(fb, x + dx * bw, y + dy * bh, bw, bh, fg);
			}
			else {
				fb_draw_rect(fb, x + dx * bw, y + dy * bh, bw, bh, bg);
			}
		}
	}
}

// The following will be our kernel's entry point. If renaming kmain() to
// something else, make sure to change the linker script accordingly.
void kmain(void) {
	// Keep interrupts off until our own IDT and remapped PIC are installed.
	__asm__ volatile("cli" ::: "memory");

	serial_init();
	serial_get_stream(&serial);
	fputs(&serial, "kmain entered\n");
	cpu_enable_sse();

	// Ensure the bootloader actually understands our base revision (see spec).
	if (LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision) == false) {
		hcf();
	}
	fputs(&serial, "base revision ok\n");

	// Ensure we got a framebuffer.
	if (
		framebuffer_request.response == NULL ||
		framebuffer_request.response->framebuffer_count < 1
	) {
		hcf();
	}

	struct limine_framebuffer *screen = NULL;

	// Print the pattern to every framebuffer.
	for (size_t i = 0; i < framebuffer_request.response->framebuffer_count; i++) {
		struct limine_framebuffer *framebuffer = framebuffer_request.response->framebuffers[i];

		// Ensure the framebuffer has 32-bit RGB pixels, the only kind we
		// handle.
		if (framebuffer->memory_model != LIMINE_FRAMEBUFFER_RGB || framebuffer->bpp != 32) {
			hcf();
		}

		// Found suitable framebuffer!
		screen = framebuffer;
		break;
	}
	fputs(&serial, "framebuffer ok\n");

	fputs(&serial, "calling pmm_init\n");
	pmm_init();
	fputs(&serial, "pmm_init done\n");

	// Minimal block-device smoke test: read ISO9660 Primary Volume Descriptor (LBA 16).
	/*{
		static uint8_t sector[2048];
		fputs(&serial, "block: probing iso\n");
		if (block_init_dev(&iso_dev) == 0) {
			fprintf(&serial, "block: iso ready (backend=%u)\n", (uint32_t)iso_dev.type);
			if (read_sector(&iso_dev, 16, sector) == 0) {
				fprintf(&serial, "block: iso LBA16 type=%u sig=%c%c%c%c%c\n",
					(uint32_t)sector[0], sector[1], sector[2], sector[3], sector[4], sector[5]);
			} else {
				fprintf(&serial, "block: iso read_sector failed\n");
			}
		} else {
			fprintf(&serial, "block: iso init failed\n");
		}
	}*/

	FILE term;
	term.id = 0xdeadbeef;

	struct rastor_mono_ascii_font term_font;
	init_jbr12_font(&term_font);
	fputs(&serial, "calling init_term\n");

	uint32_t term_width = (screen->width - TERM_PADDING * 2) / term_font.char_width;
	uint32_t term_height = (screen->height - TERM_PADDING * 2) / term_font.char_height;

	init_term(&term, screen, &term_font, term_width, term_height);
	fputs(&serial, "init_term done\n");
	term_move(&term, (UVec){ TERM_PADDING, TERM_PADDING });

	/* Mirror console output (including userspace stdout/stderr via fd_write)
	 * to COM1 so command output is visible over serial as well as on screen. */
	FILE console_out;
	merge_streams(&console_out, &term, &serial);
	console_out.get = term.get; // merged streams have no get callback; read keys via terminal
	stdio_bind_stream(&console_out);

	// Minimal interrupt setup: install our own GDT/IDT, remap the PIC so
	// IRQ 1 lands at vector 0x21 instead of colliding with exception 0x08,
	// then unmask only the keyboard IRQ.
	fputs(&serial, "loading GDT\n");
	gdt_load_and_reload_segments();
	fputs(&serial, "GDT loaded\n");

	for (uint16_t vector = 0; vector < 256; vector++) {
		idt_set_gate((uint8_t)vector, (uint64_t)isr_default, 0x08, 0x8E);
	}
	idt_set_gate(0x20, (uint64_t)irq0_timer_stub, 0x08, 0x8E);
	idt_set_gate(0x21, (uint64_t)irq1_keyboard_stub, 0x08, 0x8E);
	idt_set_gate(0x2C, (uint64_t)irq12_mouse_stub, 0x08, 0x8E);
	fputs(&serial, "loading IDT\n");
	idt_load();
	fputs(&serial, "IDT loaded\n");

	// Limine leaves the local APIC enabled with the IOAPIC masked, which
	// swallows 8259 PIC interrupts. Disable it so IRQ 1 reaches the CPU.
	fputs(&serial, "disabling APIC\n");
	apic_disable();
	fputs(&serial, "APIC disabled\n");

	fputs(&serial, "remapping PIC\n");
	pic_remap();
	fputs(&serial, "PIC remapped\n");

	fputs(&serial, "enabling interrupts\n");
	__asm__ volatile("sti" ::: "memory");

	// Scan for disk devices (ATA primary, ATAPI secondary, AHCI via PCI).
	if (block_scan_devices() <= 0) {
		printf("No disk devices found.");
		hcf();
	}

	// Initializing disk
	struct block_dev *main_disk = block_get_disk(MAIN_DISK_ID);

	if (!main_disk) {
		printf("Failed to find disk '" MAIN_DISK_ID "'. this should be the main disk");
		hcf();
	}

	init_shell(64);

	// Start the preemptive scheduler: current execution becomes pid 1
	// ("shell") and two background processes run alongside it.
	syscall_init();
	sched_init();
	time_init();
	usb_keyboard_init();
	mouse_init(screen);

	char last_command_buffer[COMMAND_BUFFER_SIZE];

	run_command("dsel " MAIN_DISK_ID, &serial, &serial);
	//run_command("dformat", &serial, &serial);

	//Display logo screen
	
	char logo[25 * 10] = {
		"                         "
		"  ########     ###       "
		" #        #   #   #      "
		" #   #####   #    #      "
		" #           #   #  ###  "
		"  ########    ###  #   # "
		"          #         ##   "
		" #        #       #   #  "
		"  ########         ###   "
		"                         "
	};

	printf("SCREEN %dx%d\n", screen->width, screen->height);

	const char any_to_continue_msg[] = "Press any key to continue...";
	fb_draw_string(
		screen, &term_font,
		(UVec){
			(screen->width - term_font.char_width * sizeof(any_to_continue_msg)) / 2,
			screen->height - term_font.char_height - TERM_PADDING
		},
		(char *)any_to_continue_msg,
		LYELLOW, DBLACK
	);

	print_block_image(
		screen, logo, 25, 10,
		screen->width / 2 - 27 * 16 / 2,
		screen->height / 2 - 10 * 24 / 2,
		16, 24, '#', LYELLOW, DBLACK
	);

	getc();

	term_set_color(&term, TERM_COLOR_DWHITE, TERM_COLOR_DBLACK);
	term_clear(&term);
	term.flush(&term);

	while (1) {
		struct process *p = sched_current();
		const char *cwd = (p && p->cwd[0]) ? p->cwd : "/";
		fprintf(stdio_stream, "Stubid:%s > ", cwd);
		char command_buffer[COMMAND_BUFFER_SIZE];
		shell_like_readln(command_buffer, last_command_buffer, sizeof(command_buffer) / sizeof(char));
		fputs(&serial, command_buffer);
		fputc(&serial, '\n');
		run_command(command_buffer, stdio_stream, stdio_stream);
		if (command_buffer[0] != 0) {
			//fputs(&serial, "Saving command_buffer...\n");
			memcpy(last_command_buffer, command_buffer, COMMAND_BUFFER_SIZE);
		}
	}
}
