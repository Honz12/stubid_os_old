#include "usb_kbd.h"
#include "pci.h"
#include "io.h"
#include "page_alloc.h"
#include "serial.h"
#include "../input/keyboard.h"
#include "../libs/stdio.h"
#include <stdint.h>
#include <stddef.h>

/*
 * Minimal UHCI (USB 1.1) boot-keyboard driver.
 * - Finds UHCI controller via PCI (class 0x0C/03/00)
 * - Resets controller, sets up frame list + QH/TDs
 * - Enumerates port, configures boot keyboard
 * - Polls interrupt IN endpoint and pushes translated keys
 */

#define UHCI_REG_USBCMD   0x00
#define UHCI_REG_USBSTS   0x02
#define UHCI_REG_USBINTR  0x04
#define UHCI_REG_FRNUM    0x06
#define UHCI_REG_FRBASEADD 0x08
#define UHCI_REG_SOFMOD   0x0C
#define UHCI_REG_PORTSC1  0x10
#define UHCI_REG_PORTSC2  0x12

#define USBCMD_RS    0x0001
#define USBCMD_HCRESET 0x0002
#define USBCMD_GRESET  0x0004
#define USBCMD_MAXP  0x0080

#define USBSTS_USBINT 0x0001
#define USBSTS_ERROR  0x0002
#define USBSTS_RD     0x0004
#define USBSTS_HSE    0x0008
#define USBSTS_HCPE   0x0010
#define USBSTS_HCHALTED 0x0020

#define PORTSC_CCS   0x0001
#define PORTSC_CSC   0x0002
#define PORTSC_PE    0x0004
#define PORTSC_PEC   0x0008
#define PORTSC_LSDA  0x0100
#define PORTSC_PR    0x0200
#define PORTSC_LS    0x0C00

/* TD/QH link pointer bits */
#define LINK_TERMINATE 0x1
#define LINK_QH        0x2

/* TD control/status */
#define TD_ACTLEN_MASK 0x7FF
#define TD_STATUS_ACTIVE (1u<<23)
#define TD_STATUS_IOC    (1u<<24)
#define TD_STATUS_IOS    (1u<<25)
#define TD_STATUS_LS     (1u<<26)
#define TD_STATUS_ERRCNT(n) ((uint32_t)(n) << 27)
#define TD_STATUS_SPD    (1u<<29)

/* TD token */
#define TD_PID_IN    0x69
#define TD_PID_OUT   0xE1
#define TD_PID_SETUP 0x2D
/* maxlen: actual byte count (0 = zero-length packet) */
#define TD_TOKEN(pid, addr, endp, toggle, maxlen) \
	((uint32_t)(pid) | ((uint32_t)(((maxlen) == 0 ? 0x7FFu : ((maxlen) - 1u)) & 0x7FFu) << 21) | \
	 ((uint32_t)(toggle) << 19) | ((uint32_t)(endp) << 15) | ((uint32_t)(addr) << 8))

typedef struct {
	uint32_t link;
	uint32_t ctrl_status;
	uint32_t token;
	uint32_t buffer;
} __attribute__((packed, aligned(16))) uhci_td_t;

typedef struct {
	uint32_t head;
	uint32_t element;
} __attribute__((packed, aligned(16))) uhci_qh_t;

static uint16_t uhci_iobase;
static int uhci_present;
static int uhci_kbd_addr;
static int uhci_kbd_ep;
static int uhci_kbd_maxpkt = 8;
static int uhci_kbd_lowspeed;
static int uhci_kbd_toggle;

static uint32_t *frame_list; /* 1024 entries */
static uint32_t frame_list_phys;
static uhci_qh_t *qh;
static uint32_t qh_phys;
static uhci_td_t *tds; /* pool */
static uint32_t tds_phys;
static uint8_t *dma_buf; /* general DMA buffer page */
static uint32_t dma_buf_phys;
static uint8_t *kbd_buf;
static uint32_t kbd_buf_phys;

static uint8_t prev_report[8];
static int has_prev_report;

static void udelay(int loops) {
	for (volatile int i = 0; i < loops * 1000; i++) __asm__ volatile("nop");
}
static void mdelay(int ms) { udelay(ms * 100); }

static inline void uhci_write16(uint16_t reg, uint16_t val) { outw(uhci_iobase + reg, val); }
static inline uint16_t uhci_read16(uint16_t reg) { return inw(uhci_iobase + reg); }
static inline void uhci_write32(uint16_t reg, uint32_t val) { outl(uhci_iobase + reg, val); }
static inline uint32_t uhci_read32(uint16_t reg) { return inl(uhci_iobase + reg); }
static int hid_to_ascii(uint8_t usage, int shift) {
	static const char base[128] = {
		[4]='a',[5]='b',[6]='c',[7]='d',[8]='e',[9]='f',[10]='g',[11]='h',[12]='i',[13]='j',
		[14]='k',[15]='l',[16]='m',[17]='n',[18]='o',[19]='p',[20]='q',[21]='r',[22]='s',[23]='t',
		[24]='u',[25]='v',[26]='w',[27]='x',[28]='y',[29]='z',
		[30]='1',[31]='2',[32]='3',[33]='4',[34]='5',[35]='6',[36]='7',[37]='8',[38]='9',[39]='0',
		[40]='\n',[42]='\b',[43]='\t',[44]=' ',[45]='-',[46]='=',[47]='[',[48]=']',[49]='\\',
		[51]=';',[52]='\'',[53]='`',[54]=',',[55]='.',[56]='/'
	};
	static const char sh[128] = {
		[4]='A',[5]='B',[6]='C',[7]='D',[8]='E',[9]='F',[10]='G',[11]='H',[12]='I',[13]='J',
		[14]='K',[15]='L',[16]='M',[17]='N',[18]='O',[19]='P',[20]='Q',[21]='R',[22]='S',[23]='T',
		[24]='U',[25]='V',[26]='W',[27]='X',[28]='Y',[29]='Z',
		[30]='!',[31]='@',[32]='#',[33]='$',[34]='%',[35]='^',[36]='&',[37]='*',[38]='(',[39]=')',
		[40]='\n',[42]='\b',[43]='\t',[44]=' ',[45]='_',[46]='+',[47]='{',[48]='}',[49]='|',
		[51]=':',[52]='"',[53]='~',[54]='<',[55]='>',[56]='?'
	};
	if (usage >= 128) return 0;
	char c = shift ? sh[usage] : base[usage];
	return c ? (unsigned char)c : 0;
}

static int hid_to_special(uint8_t usage) {
	switch (usage) {
		case 41: return KEY_ESCAPE;
		case 74: return KEY_HOME;
		case 75: return KEY_PAGE_UP;
		case 76: return KEY_DELETE;
		case 77: return KEY_END;
		case 78: return KEY_PAGE_DOWN;
		case 79: return KEY_RIGHT;
		case 80: return KEY_LEFT;
		case 81: return KEY_DOWN;
		case 82: return KEY_UP;
		default: return 0;
	}
}

static void handle_report(const uint8_t *rep) {
	int shift = (rep[0] & 0x22) != 0; /* LShift or RShift */
	int ctrl = (rep[0] & 0x11) != 0;
	for (int i = 2; i < 8; i++) {
		uint8_t k = rep[i];
		if (k == 0 || k == 1) continue; /* none / error rollover */
		int was_down = 0;
		if (has_prev_report) {
			for (int j = 2; j < 8; j++) if (prev_report[j] == k) { was_down = 1; break; }
		}
		if (was_down) continue; /* already pressed */

		int special = hid_to_special(k);
		if (special) { keyboard_push(special); continue; }
		int ascii = hid_to_ascii(k, shift);
		if (!ascii) continue;
		if (ctrl && ascii >= 'a' && ascii <= 'z') ascii = ascii - 'a' + 1;
		if (ctrl && ascii >= 'A' && ascii <= 'Z') ascii = ascii - 'A' + 1;
		keyboard_push(ascii);
	}
	for (int i = 0; i < 8; i++) prev_report[i] = rep[i];
	has_prev_report = 1;
}
static void td_zero(uhci_td_t *td) {
	td->link = LINK_TERMINATE;
	td->ctrl_status = 0;
	td->token = 0;
	td->buffer = 0;
}

static uint32_t td_phys(uhci_td_t *td) {
	return tds_phys + (uint32_t)((uint8_t *)td - (uint8_t *)tds);
}

static int uhci_run_qh(uhci_td_t *first, int timeout_ms) {
	qh->element = td_phys(first);
	/* wait */
	for (int i = 0; i < timeout_ms * 1000; i++) {
		/* check if all TDs inactive */
		uhci_td_t *t = first;
		int done = 1;
		int err = 0;
		while (1) {
			uint32_t st = t->ctrl_status;
			if (st & TD_STATUS_ACTIVE) { done = 0; break; }
			/* real errors (ignore NAK bit 18) */
			if (st & 0x007B0000) { err = 1; break; }
			if (t->link & LINK_TERMINATE) break;
			uint32_t next = t->link & ~0xFu;
			if (next < tds_phys || next >= tds_phys + 4096) break;
			t = &tds[(next - tds_phys) / sizeof(uhci_td_t)];
		}
		if (err) { qh->element = LINK_TERMINATE; return -1; }
		if (done) { qh->element = LINK_TERMINATE; return 0; }
		for (volatile int d = 0; d < 100; d++) __asm__ volatile("nop");
	}
	qh->element = LINK_TERMINATE;
	return -1;
}

static int ctrl_transfer(int addr, int lowspeed, const uint8_t *setup, void *data, int len, int dir_in) {
	/* setup TD */
	for (int i = 0; i < 16; i++) td_zero(&tds[i]);
	for (int i = 0; i < 8; i++) dma_buf[i] = setup[i];
	tds[0].link = td_phys(&tds[1]);
	tds[0].ctrl_status = TD_STATUS_ACTIVE | TD_STATUS_ERRCNT(3) | (lowspeed ? TD_STATUS_LS : 0);
	tds[0].token = TD_TOKEN(TD_PID_SETUP, addr, 0, 0, 8);
	tds[0].buffer = dma_buf_phys;

	int toggle = 1;
	int idx = 1;
	int remaining = len;
	uint8_t *p = (uint8_t *)data;
	uint32_t buf_off = 16;
	while (remaining > 0) {
		int chunk = remaining > 8 ? 8 : remaining;
		if (!dir_in) {
			for (int i = 0; i < chunk; i++) dma_buf[buf_off + i] = p[i];
		}
		td_zero(&tds[idx]);
		tds[idx - 1].link = td_phys(&tds[idx]);
		tds[idx].ctrl_status = TD_STATUS_ACTIVE | TD_STATUS_ERRCNT(3) | (lowspeed ? TD_STATUS_LS : 0);
		tds[idx].token = TD_TOKEN(dir_in ? TD_PID_IN : TD_PID_OUT, addr, 0, toggle, chunk);
		tds[idx].buffer = dma_buf_phys + buf_off;
		toggle ^= 1;
		p += chunk;
		remaining -= chunk;
		buf_off += 16;
		idx++;
		if (idx >= 12) break; /* max data TDs (leave 14/15 for kbd) */
	}
	/* status TD */
	td_zero(&tds[idx]);
	tds[idx - 1].link = td_phys(&tds[idx]);
	tds[idx].link = LINK_TERMINATE;
	tds[idx].ctrl_status = TD_STATUS_ACTIVE | TD_STATUS_ERRCNT(3) | TD_STATUS_IOC | (lowspeed ? TD_STATUS_LS : 0);
	tds[idx].token = TD_TOKEN(dir_in ? TD_PID_OUT : TD_PID_IN, addr, 0, 1, 0); /* zero-length, opposite dir */
	tds[idx].buffer = 0;

	if (uhci_run_qh(&tds[0], 500) != 0) return -1;

	/* copy IN data */
	if (dir_in) {
		int copied = 0;
		uint32_t off = 16;
		int rem = len;
		for (int i = 1; i < idx; i++) {
			int chunk = rem > 8 ? 8 : rem;
			if (chunk <= 0) break;
			for (int j = 0; j < chunk; j++) ((uint8_t *)data)[copied + j] = dma_buf[off + j];
			copied += chunk;
			rem -= chunk;
			off += 16;
		}
	}
	return 0;
}
static int usb_set_address(int lowspeed, int new_addr) {
	uint8_t setup[8] = { 0x00, 0x05, (uint8_t)new_addr, 0, 0, 0, 0, 0 };
	int r = ctrl_transfer(0, lowspeed, setup, NULL, 0, 0);
	return r;
}
static int usb_set_configuration(int addr, int lowspeed, uint8_t cfg) {
	uint8_t setup[8] = { 0x00, 0x09, cfg, 0, 0, 0, 0, 0 };
	return ctrl_transfer(addr, lowspeed, setup, NULL, 0, 0);
}
static int usb_set_protocol_boot(int addr, int lowspeed) {
	uint8_t setup[8] = { 0x21, 0x0B, 0, 0, 0, 0, 0, 0 }; /* SET_PROTOCOL boot */
	return ctrl_transfer(addr, lowspeed, setup, NULL, 0, 0);
}
static int usb_get_descriptor(int addr, int lowspeed, uint8_t type, uint8_t idx, void *buf, int len) {
	uint8_t setup[8] = { 0x80, 0x06, idx, type, 0, 0, (uint8_t)len, 0 };
	return ctrl_transfer(addr, lowspeed, setup, buf, len, 1);
}

struct usb_dev_desc {
	uint8_t bLength;
	uint8_t bDescriptorType;
	uint16_t bcdUSB;
	uint8_t bDeviceClass;
	uint8_t bDeviceSubClass;
	uint8_t bDeviceProtocol;
	uint8_t bMaxPacketSize0;
	uint16_t idVendor;
	uint16_t idProduct;
	uint16_t bcdDevice;
	uint8_t iManufacturer;
	uint8_t iProduct;
	uint8_t iSerialNumber;
	uint8_t bNumConfigurations;
} __attribute__((packed));

static int parse_config_for_kbd(const uint8_t *buf, int len, uint8_t *cfg_value, uint8_t *ep_addr, uint8_t *ep_maxpkt) {
	if (len < 9) return -1;
	*cfg_value = buf[5];
	int pos = 0;
	int found_iface = 0;
	while (pos + 2 <= len) {
		uint8_t dlen = buf[pos];
		uint8_t dtype = buf[pos + 1];
		if (dlen < 2) break;
		if (dtype == 4 && dlen >= 9) { /* interface */
			uint8_t cls = buf[pos + 5];
			uint8_t sub = buf[pos + 6];
			uint8_t proto = buf[pos + 7];
			found_iface = (cls == 3 && sub == 1 && proto == 1);
		}
		if (dtype == 5 && dlen >= 7 && found_iface) { /* endpoint */
			uint8_t addr = buf[pos + 2];
			uint8_t attr = buf[pos + 3];
			uint16_t maxp = (uint16_t)buf[pos + 4] | ((uint16_t)buf[pos + 5] << 8);
			if ((addr & 0x80) && (attr & 3) == 3) { /* IN interrupt */
				*ep_addr = addr & 0x0F;
				*ep_maxpkt = (uint8_t)maxp;
				return 0;
			}
		}
		pos += dlen;
	}
	return -1;
}
static uhci_td_t *kbd_td;
static int kbd_armed;

static void kbd_arm(void) {
	if (!uhci_present || uhci_kbd_addr == 0) return;
	td_zero(kbd_td);
	kbd_td->link = LINK_TERMINATE;
	kbd_td->ctrl_status = TD_STATUS_ACTIVE | TD_STATUS_ERRCNT(3) | TD_STATUS_IOC | (uhci_kbd_lowspeed ? TD_STATUS_LS : 0);
	kbd_td->token = TD_TOKEN(TD_PID_IN, uhci_kbd_addr, uhci_kbd_ep, uhci_kbd_toggle, uhci_kbd_maxpkt);
	kbd_td->buffer = kbd_buf_phys;
	qh->element = td_phys(kbd_td);
	kbd_armed = 1;
}

void usb_keyboard_poll(void) {
	if (!uhci_present || !kbd_armed) return;

	uint16_t usbsts = uhci_read16(UHCI_REG_USBSTS);
	if (usbsts & (USBSTS_HCPE | USBSTS_HSE | USBSTS_ERROR)) {
		/* clear error bits and keep going */
		uhci_write16(UHCI_REG_USBSTS, usbsts);
	}

	uint32_t st = kbd_td->ctrl_status;
	if (st & TD_STATUS_ACTIVE) return; /* still pending */

	/* completed or error */
	qh->element = LINK_TERMINATE;
	int actlen_field = (int)(st & TD_ACTLEN_MASK);
	int actlen = (actlen_field == 0x7FF) ? 0 : (actlen_field + 1);
	uint32_t errbits = st & 0x007F0000; /* status error bits */
	int nak = (st & (1 << 19)) != 0;
	int stalled = (st & (1 << 22)) != 0;
	int babble = (st & (1 << 20)) != 0;
	int crcto = (st & (1 << 18)) != 0;

	if (!errbits && actlen >= 8) {
		handle_report(kbd_buf);
		uhci_kbd_toggle ^= 1;
	} else if (nak && !stalled && !babble && !crcto) {
		/* NAK: no new data, keep toggle */
	} else if (errbits) {
		/* real error (timeout/crc/stall/babble): flip toggle to resync, retry */
		uhci_kbd_toggle ^= 1;
		/* clear any halt condition by rearming; for stall we'd need CLEAR_FEATURE,
		 * but boot keyboards rarely stall and rearm recovers in practice. */
	} else {
		/* zero-length/unknown completion: rearm */
	}
	kbd_arm();
}

void usb_keyboard_init(void) {
	uint8_t bus[4], slot[4], func[4];
	int n = pci_scan_usb_uhci(bus, slot, func, 4);
	if (n <= 0) {
		fprintf(&serial, "usb: no UHCI controller\n");
		return;
	}
	uint8_t b = bus[0], s = slot[0], f = func[0];
	uint32_t bar4 = pci_config_read32(b, s, f, 0x20);
	uhci_iobase = (uint16_t)(bar4 & ~0x1Fu);
	if (uhci_iobase == 0) { fprintf(&serial, "usb: UHCI BAR4 missing\n"); return; }

	/* enable bus mastering + IO space */
	uint32_t cmd = pci_config_read32(b, s, f, 0x04);
	cmd |= 0x5; /* IO space + bus master */
	pci_config_write32(b, s, f, 0x04, cmd);

	/* allocate DMA memory */
	uint64_t fl_phys = pmm_alloc_page();
	uint64_t td_phys_page = pmm_alloc_page();
	uint64_t buf_phys_page = pmm_alloc_page();
	if (!fl_phys || !td_phys_page || !buf_phys_page) { fprintf(&serial, "usb: alloc failed\n"); return; }
	frame_list = (uint32_t *)phys_to_virt(fl_phys);
	tds = (uhci_td_t *)phys_to_virt(td_phys_page);
	dma_buf = (uint8_t *)phys_to_virt(buf_phys_page);
	frame_list_phys = (uint32_t)fl_phys;
	tds_phys = (uint32_t)td_phys_page;
	dma_buf_phys = (uint32_t)buf_phys_page;

	/* qh in td page after tds (use offset 512) */
	qh = (uhci_qh_t *)((uint8_t *)tds + 512);
	qh_phys = tds_phys + 512;
	kbd_buf = dma_buf + 256;
	kbd_buf_phys = dma_buf_phys + 256;

	for (int i = 0; i < 1024; i++) frame_list[i] = LINK_TERMINATE;
	for (int i = 0; i < 16; i++) td_zero(&tds[i]);
	qh->head = LINK_TERMINATE;
	qh->element = LINK_TERMINATE;
	/* point all frames to our QH */
	for (int i = 0; i < 1024; i++) frame_list[i] = qh_phys | LINK_QH;

	/* reset controller */
	uhci_write16(UHCI_REG_USBCMD, USBCMD_GRESET);
	mdelay(50);
	uhci_write16(UHCI_REG_USBCMD, 0);
	mdelay(10);
	uhci_write16(UHCI_REG_USBCMD, USBCMD_HCRESET);
	for (int i = 0; i < 100; i++) {
		if (!(uhci_read16(UHCI_REG_USBCMD) & USBCMD_HCRESET)) break;
		mdelay(1);
	}

	uhci_write16(UHCI_REG_USBINTR, 0);
	uhci_write16(UHCI_REG_FRNUM, 0);
	uhci_write32(UHCI_REG_FRBASEADD, frame_list_phys);
	uhci_write16(UHCI_REG_SOFMOD, 64);
	uhci_write16(UHCI_REG_USBSTS, 0xFFFF);
	uhci_write16(UHCI_REG_USBCMD, USBCMD_RS | USBCMD_MAXP);
	mdelay(10);

	fprintf(&serial, "usb: UHCI %02x:%02x.%x iobase=%x\n", b, s, f, uhci_iobase);

	/* find a device on port 1 or 2 */
	uint16_t ports[2] = { UHCI_REG_PORTSC1, UHCI_REG_PORTSC2 };
	int found = 0;
	for (int pi = 0; pi < 2 && !found; pi++) {
		uint16_t port = ports[pi];
		uint16_t st = uhci_read16(port);
		if (!(st & PORTSC_CCS)) continue;

		/* clear status change bits */
		uhci_write16(port, (uint16_t)(st & (PORTSC_CSC | PORTSC_PEC)));
		mdelay(2);

		/* reset port */
		uhci_write16(port, PORTSC_PR);
		mdelay(60);
		uhci_write16(port, uhci_read16(port) & ~PORTSC_PR);
		/* wait for reset to complete */
		for (int w = 0; w < 100; w++) {
			mdelay(1);
			if (!(uhci_read16(port) & PORTSC_PR)) break;
		}
		mdelay(10);
		/* clear status change after reset and enable */
		uhci_write16(port, PORTSC_PE | PORTSC_CSC | PORTSC_PEC);
		mdelay(50);
		st = uhci_read16(port);
		if (!(st & PORTSC_CCS)) continue;
		if (!(st & PORTSC_PE)) {
			/* try enabling again */
			uhci_write16(port, PORTSC_PE);
			mdelay(50);
			st = uhci_read16(port);
		}
		if (!(st & PORTSC_PE)) {
			fprintf(&serial, "usb: port%d not enabled (sts=%x)\n", pi+1, st);
			continue;
		}
		int lowspeed = (st & PORTSC_LSDA) ? 1 : 0;

		int ok = 0;
		for (int attempt = 0; attempt < 3 && !ok; attempt++) {
			struct usb_dev_desc dd;
			for (int i = 0; i < (int)sizeof(dd); i++) ((uint8_t *)&dd)[i] = 0;
			/* first GET_DESCRIPTOR(8) to addr 0 */
			if (usb_get_descriptor(0, lowspeed, 1, 0, &dd, 8) != 0) {
				mdelay(20);
				continue;
			}
			if (usb_set_address(lowspeed, 1) != 0) { mdelay(20); continue; }
			mdelay(10);
			uhci_kbd_addr = 1;
			uhci_kbd_lowspeed = lowspeed;

			uint8_t cfgbuf[128];
			for (int i = 0; i < 128; i++) cfgbuf[i] = 0;
			if (usb_get_descriptor(uhci_kbd_addr, lowspeed, 2, 0, cfgbuf, 9) != 0) {
				mdelay(20); continue;
			}
			uint16_t total = (uint16_t)cfgbuf[2] | ((uint16_t)cfgbuf[3] << 8);
			if (total > 128) total = 128;
			if (total < 9) total = 9;
			if (usb_get_descriptor(uhci_kbd_addr, lowspeed, 2, 0, cfgbuf, total) != 0) {
				mdelay(20); continue;
			}
			uint8_t cfgv = 1, ep = 1, maxpkt = 8;
			if (parse_config_for_kbd(cfgbuf, total, &cfgv, &ep, &maxpkt) != 0) {
				fprintf(&serial, "usb: no boot keyboard interface\n"); break;
			}
			if (usb_set_configuration(uhci_kbd_addr, lowspeed, cfgv) != 0) {
				mdelay(20); continue;
			}
			mdelay(5);
			usb_set_protocol_boot(uhci_kbd_addr, lowspeed); /* best effort */
			/* SET_IDLE indefinite to reduce NAK noise (optional) */
			{
				uint8_t setup[8] = { 0x21, 0x0A, 0, 0, 0, 0, 0, 0 };
				ctrl_transfer(uhci_kbd_addr, lowspeed, setup, NULL, 0, 0);
			}
			uhci_kbd_ep = ep;
			uhci_kbd_maxpkt = maxpkt ? maxpkt : 8;
			if (uhci_kbd_maxpkt > 8) uhci_kbd_maxpkt = 8; /* boot protocol report */
			uhci_kbd_toggle = 0;
			has_prev_report = 0;
			uhci_present = 1;
			kbd_td = &tds[14];
			kbd_arm();
			fprintf(&serial, "usb: keyboard ready (port=%d ls=%d ep=%d max=%d)\n", pi+1, lowspeed, ep, uhci_kbd_maxpkt);
			found = 1;
			ok = 1;
		}
		if (!ok && !found) fprintf(&serial, "usb: port%d enum failed\n", pi+1);
	}
	if (!found) fprintf(&serial, "usb: no USB keyboard found\n");
}
