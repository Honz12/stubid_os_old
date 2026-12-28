#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdnoreturn.h>
#include <limine.h>

#include "display/term.h"
#include "libs/stdio.h"
#include "input/keyboard.h"
#include "hardware/usb_kbd.h"
#include "hardware/apic.h"
#include "hardware/gdt.h"
#include "hardware/idt.h"
#include "hardware/interrupts.h"
#include "hardware/pic.h"
#include "hardware/serial.h"
#include "hardware/page_alloc.h"
#include "hardware/block.h"
#include "fonts/jbr_12_font.h"
#include "install.h"

#define TERM_PADDING 4

__attribute__((used, section(".limine_requests")))
volatile uint64_t limine_base_revision[] = LIMINE_BASE_REVISION(6);

__attribute__((used, section(".limine_requests")))
volatile struct limine_framebuffer_request framebuffer_request = {
	.id = LIMINE_FRAMEBUFFER_REQUEST_ID,
	.revision = 0
};

static noreturn void hcf(void) {
	for (;;) {
		asm volatile("hlt" ::: "memory");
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

/*
 * Installer entry point (ISO boot).
 *
 * This is intentionally small/customizable: it boots into a minimal
 * environment and runs the OS installer. Edit this file to change the
 * installer UI/flow.
 */
void installer_main(void) {
	__asm__ volatile("cli" ::: "memory");

	serial_init();
	serial_get_stream(&serial);
	fputs(&serial, "installer_main entered\n");
	cpu_enable_sse();

	if (LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision) == false) {
		hcf();
	}

	if (framebuffer_request.response == NULL ||
	    framebuffer_request.response->framebuffer_count < 1) {
		hcf();
	}

	struct limine_framebuffer *screen = NULL;
	for (size_t i = 0; i < framebuffer_request.response->framebuffer_count; i++) {
		struct limine_framebuffer *fb = framebuffer_request.response->framebuffers[i];
		if (fb->memory_model != LIMINE_FRAMEBUFFER_RGB || fb->bpp != 32) {
			hcf();
		}
		screen = fb;
		break;
	}

	pmm_init();

	FILE term;
	term.id = 0xdeadbeef;
	struct rastor_mono_ascii_font term_font;
	init_jbr12_font(&term_font);

	uint32_t term_width = (screen->width - TERM_PADDING * 2) / term_font.char_width;
	uint32_t term_height = (screen->height - TERM_PADDING * 2) / term_font.char_height;
	init_term(&term, screen, &term_font, term_width, term_height);
	term_move(&term, (UVec){ TERM_PADDING, TERM_PADDING });

	FILE console_out;
	merge_streams(&console_out, &term, &serial);
	console_out.get = term.get;
	stdio_bind_stream(&console_out);

	gdt_load_and_reload_segments();
	for (uint16_t vector = 0; vector < 256; vector++) {
		idt_set_gate((uint8_t)vector, (uint64_t)isr_default, 0x08, 0x8E);
	}
	idt_set_gate(0x20, (uint64_t)irq0_timer_stub, 0x08, 0x8E);
	idt_set_gate(0x21, (uint64_t)irq1_keyboard_stub, 0x08, 0x8E);
	idt_load();
	apic_disable();
	pic_remap();
	__asm__ volatile("sti" ::: "memory");

	if (block_scan_devices() <= 0) {
		printf("No disk devices found.\n");
		hcf();
	}

	usb_keyboard_init();

	printf("Stubid OS Installer\n");
	printf("===================\n\n");

	/* Default: install to first writable ATA/AHCI ATA disk (usually disk0). */
	struct block_dev *target = block_get_disk("disk0");
	if (!target) {
		target = block_get_primary_ata();
	}
	if (!target) {
		printf("No writable target disk found (expected disk0).\n");
		hcf();
	}

	printf("Target disk: %s\n", target->name);

	char volume_label[9];
	while (1) {
		puts("Enter volume label, max 8 characters: ");
		readln(volume_label, sizeof(volume_label));

		// Pad with spaces
		int i = 0;
		while (volume_label[i]) { i++; } // get to '\0'
		while (i < sizeof(volume_label) - 1) { volume_label[i] = ' '; i++; }
		volume_label[i] = 0;

		printf("Confirm label '%s' [Y/n]: \n", volume_label);
		char c = getc();
		if (c == 'Y' || c == 'y') break;
	}

	int rc = install_os(stdio_stream, stdio_stream, target, volume_label);
	if (rc == 0) {
		printf("\nInstallation finished. You can reboot now.\n");
	} else {
		printf("\nInstallation failed (code %d).\n", rc);
	}

	printf("System halted.\n");
	hcf();
}
