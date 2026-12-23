#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdnoreturn.h>
#include <limine.h>
#include "display/term.h"
#include "libs/stdio.h"
#include "hardware/apic.h"
#include "hardware/gdt.h"
#include "hardware/idt.h"
#include "hardware/interrupts.h"
#include "hardware/pic.h"
#include "hardware/serial.h"
#include "hardware/page_alloc.h"
#include "hardware/block.h"
#ifdef SMALL_FONT
#include "fonts/consolefont.h"
#else
#include "fonts/jb_regular_font_data.h"
#endif
#include "shell.h"

#define MAIN_DISK_ID "disk"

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

FILE serial;

// The following will be our kernel's entry point. If renaming kmain() to
// something else, make sure to change the linker script accordingly.
void kmain(void) {
	// Keep interrupts off until our own IDT and remapped PIC are installed.
	__asm__ volatile("cli" ::: "memory");

	serial_init();
	serial_get_stream(&serial);
	fputs(&serial, "kmain entered\n");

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
#ifdef SMALL_FONT
	init_console_font(&term_font);
#else
	init_jb_font_font(&term_font);
#endif
	fputs(&serial, "calling init_term\n");

	uint32_t term_width = (screen->width - 32) / term_font.char_width;
	uint32_t term_height = (screen->height - 32) / term_font.char_height;

	init_term(&term, screen, &term_font, term_width, term_height);
	fputs(&serial, "init_term done\n");
	term_move(&term, (UVec){ 16, 16 });

	stdio_bind_stream(&term);

	printf("Welcome to StubidOS\n");

	// Minimal interrupt setup: install our own GDT/IDT, remap the PIC so
	// IRQ 1 lands at vector 0x21 instead of colliding with exception 0x08,
	// then unmask only the keyboard IRQ.
	fputs(&serial, "loading GDT\n");
	gdt_load_and_reload_segments();
	fputs(&serial, "GDT loaded\n");

	for (uint16_t vector = 0; vector < 256; vector++) {
		idt_set_gate((uint8_t)vector, (uint64_t)isr_default, 0x08, 0x8E);
	}
	idt_set_gate(0x21, (uint64_t)irq1_keyboard_stub, 0x08, 0x8E);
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

	// Initializing disk
	struct block_dev *main_disk = block_get_disk(MAIN_DISK_ID);

	if (!main_disk) {
		printf("Failed to find disk '" MAIN_DISK_ID "'. this should be the main disk");
		hcf();
	}

	if (block_init_dev(main_disk)) {
		printf("Failed to init main disk.");
		hcf();
	}

	init_shell(64);

	while (1) {
		puts("Stubid > ");
		char command_buffer[64];
		readln(command_buffer, sizeof(command_buffer) / sizeof(char));
		run_command(command_buffer, &term, &term);
	}
}
