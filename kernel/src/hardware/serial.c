#include "serial.h"
#include "io.h"
#include "spinlock.h"
#include "../libs/types.h"

#define COM1_BASE 0x3F8

static spinlock_t serial_lock = 0;

#define COM1_DATA     (COM1_BASE + 0)
#define COM1_IER      (COM1_BASE + 1)
#define COM1_FCR      (COM1_BASE + 2)
#define COM1_LCR      (COM1_BASE + 3)
#define COM1_MCR      (COM1_BASE + 4)
#define COM1_LSR      (COM1_BASE + 5)

#define LSR_THRE      (1u << 5)

FILE serial;

void serial_init(void) {
	outb(COM1_IER, 0x00);       // Disable serial interrupts.
	outb(COM1_LCR, 0x80);       // Enable divisor latch.
	outb(COM1_DATA, 0x01);      // Divisor low: 115200 baud.
	outb(COM1_IER, 0x00);       // Divisor high.
	outb(COM1_LCR, 0x03);       // 8 bits, 1 stop, no parity.
	outb(COM1_FCR, 0xC7);       // Enable FIFO, clear it.
	outb(COM1_MCR, 0x0B);       // DTR + RTS, OUT2.
}

void serial_putc(char c) {
	while ((inb(COM1_LSR) & LSR_THRE) == 0) {
		__asm__ volatile("pause");
	}
	outb(COM1_DATA, (uint8_t)c);
}

void serial_puts(const char *s) {
	if (!s) return;
	while (*s) serial_putc(*s++);
}

void serial_put_hex64(uint64_t value) {
	static const char digits[] = "0123456789abcdef";
	serial_puts("0x");
	for (int shift = 60; shift >= 0; shift -= 4) {
		serial_putc(digits[(value >> shift) & 0xFu]);
	}
}

static void serial_stream_send(void *data, size_t size, struct io_stream *stream) {
	(void)stream;
	if (!data) return;

	uint64_t flags = spin_lock_irq(&serial_lock);
	const char *bytes = (const char *)data;
	for (size_t i = 0; i < size; i++) {
		serial_putc(bytes[i]);
	}
	spin_unlock_irq(&serial_lock, flags);
}

static void serial_stream_flush(struct io_stream *stream) {
	(void)stream; // COM1 is unbuffered; each byte is written immediately.
}

static void serial_stream_reset(struct io_stream *stream) {
	(void)stream;
}

void serial_get_stream(struct io_stream *stream) {
	if (!stream) return;

	stream->id = 0x3F8;
	stream->send = &serial_stream_send;
	stream->get = NULL; // COM1 debug output is write-only.
	stream->flush = &serial_stream_flush;
	stream->reset = &serial_stream_reset;
	stream->data = NULL;
	stream->data_size = 0;
}

