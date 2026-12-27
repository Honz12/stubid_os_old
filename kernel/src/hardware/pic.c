#include "pic.h"
#include "io.h"

#define PIC1_CMD       0x20
#define PIC1_DATA      0x21
#define PIC2_CMD       0xA0
#define PIC2_DATA      0xA1

#define PIC_INIT       0x11
#define PIC1_OFFSET    0x20
#define PIC2_OFFSET    0x28
#define PIC1_CASCADE   0x04  // Slave is connected to master IRQ 2.
#define PIC2_CASCADE   0x02  // Slave's cascade identity is 2.
#define PIC_8086_MODE  0x01
#define PIC1_MASK      0xF8  // Unmask IRQ 0 (timer), IRQ 1 (keyboard), IRQ 2 (cascade).
#define PIC2_MASK      0xEF  // Unmask IRQ 12 (mouse) on slave; mask others.
#define PIC_EOI        0x20

void pic_remap(void) {
	// ICW1: start initialization, 4 ICWs, cascade mode.
	outb(PIC1_CMD, PIC_INIT);
	io_wait();
	outb(PIC2_CMD, PIC_INIT);
	io_wait();

	// ICW2: vector offsets. IRQ 0-7 -> 0x20-0x27, IRQ 8-15 -> 0x28-0x2F.
	outb(PIC1_DATA, PIC1_OFFSET);
	io_wait();
	outb(PIC2_DATA, PIC2_OFFSET);
	io_wait();

	// ICW3: describe the master/slave cascade wiring.
	outb(PIC1_DATA, PIC1_CASCADE);
	io_wait();
	outb(PIC2_DATA, PIC2_CASCADE);
	io_wait();

	// ICW4: 8086 mode.
	outb(PIC1_DATA, PIC_8086_MODE);
	io_wait();
	outb(PIC2_DATA, PIC_8086_MODE);
	io_wait();

	// Mask all IRQs except keyboard IRQ 1 on the master.
	outb(PIC1_DATA, PIC1_MASK);
	io_wait();
	outb(PIC2_DATA, PIC2_MASK);
	io_wait();
}

void pic_send_eoi(uint8_t irq) {
	// Slave IRQs also need an EOI sent to the master cascade line.
	if (irq >= 8) {
		outb(PIC2_CMD, PIC_EOI);
	}
	outb(PIC1_CMD, PIC_EOI);
}
