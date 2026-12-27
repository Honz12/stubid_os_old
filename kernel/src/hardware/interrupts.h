#pragma once

// Defined in irq_stubs.S.
extern void isr_default(void);
extern void irq0_timer_stub(void);
extern void irq1_keyboard_stub(void);
extern void irq12_mouse_stub(void);
