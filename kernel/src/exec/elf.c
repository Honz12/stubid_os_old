#include "elf.h"
#include "../drivers/fs/fat32.h"
#include "../hardware/page_alloc.h"
#include "../hardware/kalloc.h"
#include "../libs/stdio.h"
#include "../libs/string.h"
#include "../hardware/serial.h"

#define EI_NIDENT 16
#define ELFCLASS64 2
#define ELFDATA2LSB 1
#define ET_EXEC 2
#define ET_DYN  3
#define EM_X86_64 62
#define PT_LOAD 1
#define PT_DYNAMIC 2

#define PF_X 1
#define PF_W 2
#define PF_R 4

#define DT_NULL    0
#define DT_RELA    7
#define DT_RELASZ  8
#define DT_RELAENT 9
#define DT_REL     17
#define DT_RELSZ   18
#define DT_RELENT  19
#define DT_JMPREL  23
#define DT_PLTRELSZ 2
#define DT_PLTREL  20
#define DT_SYMTAB  6
#define DT_SYMENT  11

#define R_X86_64_NONE      0
#define R_X86_64_64        1
#define R_X86_64_PC32      2
#define R_X86_64_GLOB_DAT  6
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_RELATIVE  8
#define R_X86_64_32        10
#define R_X86_64_32S       11
#define R_X86_64_16        12
#define R_X86_64_PC16      13
#define R_X86_64_8         14
#define R_X86_64_PC8       15
#define R_X86_64_PC64      24
#define R_X86_64_GOTOFF64  25
#define R_X86_64_GOTPC32   26
#define R_X86_64_PLT32     4
#define R_X86_64_SIZE32    32
#define R_X86_64_SIZE64    33
#define R_X86_64_IRELATIVE 37

typedef struct {
	unsigned char e_ident[EI_NIDENT];
	uint16_t e_type;
	uint16_t e_machine;
	uint32_t e_version;
	uint64_t e_entry;
	uint64_t e_phoff;
	uint64_t e_shoff;
	uint32_t e_flags;
	uint16_t e_ehsize;
	uint16_t e_phentsize;
	uint16_t e_phnum;
	uint16_t e_shentsize;
	uint16_t e_shnum;
	uint16_t e_shstrndx;
} __attribute__((packed)) Elf64_Ehdr;

typedef struct {
	uint32_t p_type;
	uint32_t p_flags;
	uint64_t p_offset;
	uint64_t p_vaddr;
	uint64_t p_paddr;
	uint64_t p_filesz;
	uint64_t p_memsz;
	uint64_t p_align;
} __attribute__((packed)) Elf64_Phdr;

typedef struct {
	int64_t d_tag;
	union { uint64_t d_val; uint64_t d_ptr; } d_un;
} __attribute__((packed)) Elf64_Dyn;

typedef struct {
	uint64_t r_offset;
	uint64_t r_info;
	int64_t  r_addend;
} __attribute__((packed)) Elf64_Rela;

typedef struct {
	uint64_t r_offset;
	uint64_t r_info;
} __attribute__((packed)) Elf64_Rel;

typedef struct {
	uint32_t st_name;
	unsigned char st_info;
	unsigned char st_other;
	uint16_t st_shndx;
	uint64_t st_value;
	uint64_t st_size;
} __attribute__((packed)) Elf64_Sym;

#define ELF64_R_TYPE(i) ((uint32_t)((i) & 0xffffffff))
#define ELF64_R_SYM(i)  ((uint32_t)((i) >> 32))

#define USER_STACK_TOP  0x00007FFFFFFFE000ULL
#define USER_STACK_PAGES 16

static int map_user_pages(uint64_t pml4, uint64_t virt, uint64_t size, uint64_t flags) {
	uint64_t start = virt & ~(4095ULL);
	uint64_t end = (virt + size + 4095ULL) & ~(4095ULL);
	for (uint64_t va = start; va < end; va += 4096) {
		uint64_t phys = pmm_alloc_page();
		if (!phys) return -1;
		uint8_t *p = (uint8_t *)phys_to_virt(phys);
		for (int i = 0; i < 4096; i++) p[i] = 0;
		if (vmm_map_page(pml4, va, phys, flags) != 0) return -1;
	}
	return 0;
}

static uint64_t walk_phys(uint64_t pml4, uint64_t va) {
	uint64_t *pml4t = (uint64_t *)phys_to_virt(pml4);
	uint64_t e = pml4t[(va>>39)&0x1FF]; if (!(e&1)) return 0;
	uint64_t *pdpt = (uint64_t *)phys_to_virt(e & ~(4095ULL));
	e = pdpt[(va>>30)&0x1FF]; if (!(e&1)) return 0;
	uint64_t *pd = (uint64_t *)phys_to_virt(e & ~(4095ULL));
	e = pd[(va>>21)&0x1FF]; if (!(e&1)) return 0;
	uint64_t *pt = (uint64_t *)phys_to_virt(e & ~(4095ULL));
	e = pt[(va>>12)&0x1FF]; if (!(e&1)) return 0;
	return (e & ~(4095ULL)) | (va & 4095ULL);
}

static int copy_to_user(uint64_t pml4, uint64_t dst_va, const void *src, uint64_t len) {
	const uint8_t *s = (const uint8_t *)src;
	for (uint64_t i = 0; i < len; i++) {
		uint64_t phys = walk_phys(pml4, dst_va + i);
		if (!phys) return -1;
		*(uint8_t *)phys_to_virt(phys) = s[i];
	}
	return 0;
}

static int read_user(uint64_t pml4, uint64_t va, void *out, uint64_t len) {
	uint8_t *d = (uint8_t *)out;
	for (uint64_t i = 0; i < len; i++) {
		uint64_t phys = walk_phys(pml4, va + i);
		if (!phys) return -1;
		d[i] = *(uint8_t *)phys_to_virt(phys);
	}
	return 0;
}

static int write_user(uint64_t pml4, uint64_t va, const void *in, uint64_t len) {
	const uint8_t *s = (const uint8_t *)in;
	for (uint64_t i = 0; i < len; i++) {
		uint64_t phys = walk_phys(pml4, va + i);
		if (!phys) return -1;
		*(uint8_t *)phys_to_virt(phys) = s[i];
	}
	return 0;
}

static int apply_relocation(uint64_t pml4, uint64_t base, uint32_t type, uint64_t where, uint64_t symval, int64_t addend) {
	uint64_t val = 0;
	uint64_t size = 0;
	switch (type) {
		case R_X86_64_NONE: return 0;
		case R_X86_64_RELATIVE:
			val = base + (uint64_t)addend;
			size = 8;
			break;
		case R_X86_64_64:
			val = symval + (uint64_t)addend;
			size = 8;
			break;
		case R_X86_64_GLOB_DAT:
		case R_X86_64_JUMP_SLOT:
			val = symval;
			size = 8;
			break;
		case R_X86_64_32:
		case R_X86_64_32S: {
			uint64_t full = symval + (uint64_t)addend;
			uint32_t v32 = (uint32_t)full;
			val = v32;
			size = 4;
			break;
		}
		case R_X86_64_PC32:
		case R_X86_64_PLT32: {
			int32_t v32 = (int32_t)((int64_t)(symval + (uint64_t)addend) - (int64_t)where);
			val = (uint32_t)v32;
			size = 4;
			break;
		}
		case R_X86_64_PC64:
			val = (uint64_t)((int64_t)(symval + (uint64_t)addend) - (int64_t)where);
			size = 8;
			break;
		case R_X86_64_16:
		case R_X86_64_PC16: {
			uint16_t v16;
			if (type == R_X86_64_PC16)
				v16 = (uint16_t)((int64_t)(symval + (uint64_t)addend) - (int64_t)where);
			else
				v16 = (uint16_t)(symval + (uint64_t)addend);
			val = v16;
			size = 2;
			break;
		}
		case R_X86_64_8:
		case R_X86_64_PC8: {
			uint8_t v8;
			if (type == R_X86_64_PC8)
				v8 = (uint8_t)((int64_t)(symval + (uint64_t)addend) - (int64_t)where);
			else
				v8 = (uint8_t)(symval + (uint64_t)addend);
			val = v8;
			size = 1;
			break;
		}
		case R_X86_64_IRELATIVE:
			// For static binaries without runtime resolver, treat as relative if addend is absolute.
			val = base + (uint64_t)addend;
			size = 8;
			break;
		default:
			fprintf(&serial, "elf: unsupported reloc type %u at 0x%lx\n", type, (unsigned long)where);
			return -1;
	}
	return write_user(pml4, where, &val, size);
}

static uint64_t resolve_sym(uint64_t base, uint64_t pml4, uint64_t symtab, uint64_t syment, uint32_t sym_index, uint64_t load_bias) {
	(void)pml4;
	(void)load_bias;
	if (!symtab || !syment) return 0;
	Elf64_Sym sym;
	uint64_t addr = symtab + (uint64_t)sym_index * syment;
	// symtab is a virtual address in the loaded image
	if (read_user(pml4, addr, &sym, sizeof(sym)) != 0) return 0;
	if (sym.st_shndx == 0) return 0; // undefined
	return base + sym.st_value;
}

static int apply_rela_table(uint64_t pml4, uint64_t base, uint64_t rela_addr, uint64_t rela_sz, uint64_t rela_ent,
                            uint64_t symtab, uint64_t syment) {
	if (!rela_addr || !rela_sz) return 0;
	if (rela_ent == 0) rela_ent = sizeof(Elf64_Rela);
	uint64_t count = rela_sz / rela_ent;
	for (uint64_t i = 0; i < count; i++) {
		Elf64_Rela r;
		if (read_user(pml4, rela_addr + i * rela_ent, &r, sizeof(r)) != 0) return -1;
		uint32_t type = ELF64_R_TYPE(r.r_info);
		uint32_t symi = ELF64_R_SYM(r.r_info);
		uint64_t where = base + r.r_offset;
		uint64_t symval = 0;
		if (symi != 0) symval = resolve_sym(base, pml4, symtab, syment, symi, 0);
		if (apply_relocation(pml4, base, type, where, symval, r.r_addend) != 0) return -1;
	}
	return 0;
}

static int apply_rel_table(uint64_t pml4, uint64_t base, uint64_t rel_addr, uint64_t rel_sz, uint64_t rel_ent,
                           uint64_t symtab, uint64_t syment) {
	if (!rel_addr || !rel_sz) return 0;
	if (rel_ent == 0) rel_ent = sizeof(Elf64_Rel);
	uint64_t count = rel_sz / rel_ent;
	for (uint64_t i = 0; i < count; i++) {
		Elf64_Rel r;
		if (read_user(pml4, rel_addr + i * rel_ent, &r, sizeof(r)) != 0) return -1;
		uint32_t type = ELF64_R_TYPE(r.r_info);
		uint32_t symi = ELF64_R_SYM(r.r_info);
		uint64_t where = base + r.r_offset;
		int64_t addend = 0;
		// REL has no addend; read it from place
		uint64_t addend_size = 8;
		if (type == R_X86_64_32 || type == R_X86_64_32S || type == R_X86_64_PC32) addend_size = 4;
		else if (type == R_X86_64_16 || type == R_X86_64_PC16) addend_size = 2;
		else if (type == R_X86_64_8 || type == R_X86_64_PC8) addend_size = 1;
		read_user(pml4, where, &addend, addend_size);
		uint64_t symval = 0;
		if (symi != 0) symval = resolve_sym(base, pml4, symtab, syment, symi, 0);
		if (apply_relocation(pml4, base, type, where, symval, addend) != 0) return -1;
	}
	return 0;
}

int elf_load_path(const char *path, int argc, char *const argv[], elf_image_t *out) {
	if (!path || !out) return -1;
	FILE *f = fat32_fopen(path);
	if (!f) {
		fprintf(&serial, "elf: cannot open %s\n", path);
		return -2;
	}

	Elf64_Ehdr eh;
	if (fread(&eh, 1, sizeof(eh), f) != sizeof(eh)) { fclose(f); return -3; }
	if (!(eh.e_ident[0]==0x7f && eh.e_ident[1]=='E' && eh.e_ident[2]=='L' && eh.e_ident[3]=='F')) {
		fclose(f); return -4;
	}
	if (eh.e_ident[4] != ELFCLASS64 || eh.e_ident[5] != ELFDATA2LSB) { fclose(f); return -5; }
	if (eh.e_machine != EM_X86_64 || (eh.e_type != ET_EXEC && eh.e_type != ET_DYN)) { fclose(f); return -6; }
	if (eh.e_phentsize != sizeof(Elf64_Phdr) || eh.e_phnum == 0) { fclose(f); return -7; }

	uint64_t pml4 = vmm_new_user_pml4();
	if (!pml4) { fclose(f); return -8; }

	Elf64_Phdr ph;
	uint64_t min_vaddr = (uint64_t)-1;
	uint64_t max_vaddr = 0;
	uint64_t dyn_vaddr = 0, dyn_filesz = 0;

	// First pass: find load range and dynamic segment.
	for (uint16_t i = 0; i < eh.e_phnum; i++) {
		if (fseek(f, (int64_t)(eh.e_phoff + (uint64_t)i * eh.e_phentsize), SEEK_SET) != 0) { fclose(f); return -9; }
		if (fread(&ph, 1, sizeof(ph), f) != sizeof(ph)) { fclose(f); return -10; }
		if (ph.p_type == PT_DYNAMIC) { dyn_vaddr = ph.p_vaddr; dyn_filesz = ph.p_filesz; }
		if (ph.p_type != PT_LOAD) continue;
		if (ph.p_memsz == 0) continue;
		if (ph.p_vaddr < min_vaddr) min_vaddr = ph.p_vaddr;
		if (ph.p_vaddr + ph.p_memsz > max_vaddr) max_vaddr = ph.p_vaddr + ph.p_memsz;
	}
	if (max_vaddr <= min_vaddr) { fclose(f); return -11; }

	// For ET_DYN use load base 0 (vaddrs are offsets) unless already high.
	// This keeps addresses valid user-space addresses. Caller can choose base later.
	uint64_t base = 0;
	if (eh.e_type == ET_DYN) {
		// Place at 0x400000 base if vaddrs are small.
		if (min_vaddr < 0x400000ULL) base = 0x400000ULL;
	} else {
		base = 0;
	}

	// Second pass: map and load segments.
	for (uint16_t i = 0; i < eh.e_phnum; i++) {
		if (fseek(f, (int64_t)(eh.e_phoff + (uint64_t)i * eh.e_phentsize), SEEK_SET) != 0) { fclose(f); return -9; }
		if (fread(&ph, 1, sizeof(ph), f) != sizeof(ph)) { fclose(f); return -10; }
		if (ph.p_type != PT_LOAD) continue;
		if (ph.p_memsz == 0) continue;

		uint64_t va = base + ph.p_vaddr;
		uint64_t flags = VMM_FLAG_USER | VMM_FLAG_PRESENT;
		if (ph.p_flags & PF_W) flags |= VMM_FLAG_WRITE;
		if (map_user_pages(pml4, va, ph.p_memsz, flags) != 0) { fclose(f); return -11; }

		if (ph.p_filesz > 0) {
			if (fseek(f, (int64_t)ph.p_offset, SEEK_SET) != 0) { fclose(f); return -12; }
			uint8_t *buf = (uint8_t *)kalloc(ph.p_filesz);
			if (!buf) { fclose(f); return -13; }
			if (fread(buf, 1, ph.p_filesz, f) != ph.p_filesz) { kfree(buf); fclose(f); return -14; }
			if (copy_to_user(pml4, va, buf, ph.p_filesz) != 0) { kfree(buf); fclose(f); return -15; }
			kfree(buf);
		}
	}
	fclose(f);

	// Apply relocations from PT_DYNAMIC if present.
	if (dyn_vaddr) {
		uint64_t dyn_addr = base + dyn_vaddr;
		uint64_t rela = 0, relasz = 0, relaent = sizeof(Elf64_Rela);
		uint64_t rel = 0, relsz = 0, relent = sizeof(Elf64_Rel);
		uint64_t jmprel = 0, pltrelsz = 0, pltrel = DT_RELA;
		uint64_t symtab = 0, syment = sizeof(Elf64_Sym);
		for (uint64_t off = 0; off + sizeof(Elf64_Dyn) <= dyn_filesz; off += sizeof(Elf64_Dyn)) {
			Elf64_Dyn d;
			if (read_user(pml4, dyn_addr + off, &d, sizeof(d)) != 0) break;
			if (d.d_tag == DT_NULL) break;
			switch (d.d_tag) {
				case DT_RELA: rela = d.d_un.d_ptr; break;
				case DT_RELASZ: relasz = d.d_un.d_val; break;
				case DT_RELAENT: relaent = d.d_un.d_val; break;
				case DT_REL: rel = d.d_un.d_ptr; break;
				case DT_RELSZ: relsz = d.d_un.d_val; break;
				case DT_RELENT: relent = d.d_un.d_val; break;
				case DT_JMPREL: jmprel = d.d_un.d_ptr; break;
				case DT_PLTRELSZ: pltrelsz = d.d_un.d_val; break;
				case DT_PLTREL: pltrel = d.d_un.d_val; break;
				case DT_SYMTAB: symtab = d.d_un.d_ptr; break;
				case DT_SYMENT: syment = d.d_un.d_val; break;
				default: break;
			}
		}
		// Addresses in dynamic may be vaddrs; if below base and ET_DYN, add base.
		if (eh.e_type == ET_DYN) {
			if (rela && rela < base) rela += base;
			if (rel && rel < base) rel += base;
			if (jmprel && jmprel < base) jmprel += base;
			if (symtab && symtab < base) symtab += base;
		}
		if (apply_rela_table(pml4, base, rela, relasz, relaent, symtab, syment) != 0) return -17;
		if (apply_rel_table(pml4, base, rel, relsz, relent, symtab, syment) != 0) return -18;
		if (jmprel && pltrelsz) {
			if (pltrel == DT_REL)
				{ if (apply_rel_table(pml4, base, jmprel, pltrelsz, relent, symtab, syment) != 0) return -19; }
			else
				{ if (apply_rela_table(pml4, base, jmprel, pltrelsz, relaent, symtab, syment) != 0) return -20; }
		}
	}

	// Map user stack
	uint64_t stack_base = USER_STACK_TOP - (USER_STACK_PAGES * 4096ULL);
	if (map_user_pages(pml4, stack_base, USER_STACK_PAGES * 4096ULL, VMM_FLAG_USER | VMM_FLAG_WRITE | VMM_FLAG_PRESENT) != 0) {
		return -16;
	}

	/* Build Linux x86_64 initial stack:
	 *   argc
	 *   argv[0]..argv[argc-1], NULL
	 *   envp[0] = NULL
	 *   (strings stored above, referenced by argv pointers)
	 */
	if (argc < 0) argc = 0;
	uint64_t sp = USER_STACK_TOP;

	/* Copy argument strings onto stack (top area) and record user pointers. */
	uint64_t argv_user[64];
	int argc_clamped = argc > 64 ? 64 : argc;
	for (int i = argc_clamped - 1; i >= 0; i--) {
		const char *s = (argv && argv[i]) ? argv[i] : "";
		uint64_t len = 0;
		while (s[len]) len++;
		len++; /* NUL */
		sp -= len;
		copy_to_user(pml4, sp, s, len);
		argv_user[i] = sp;
	}

	/* Align down to 16 bytes, then ensure SysV ABI: (%rsp+8) is 16-aligned on entry.
	 * We want final rsp % 16 == 0 here; iretq will land with that rsp. */
	sp &= ~15ULL;

	/* envp NULL */
	uint64_t zero = 0;
	sp -= 8; copy_to_user(pml4, sp, &zero, 8);
	/* argv NULL terminator */
	sp -= 8; copy_to_user(pml4, sp, &zero, 8);
	/* argv pointers in reverse */
	for (int i = argc_clamped - 1; i >= 0; i--) {
		sp -= 8; copy_to_user(pml4, sp, &argv_user[i], 8);
	}
	/* argc */
	uint64_t argc64 = (uint64_t)argc_clamped;
	sp -= 8; copy_to_user(pml4, sp, &argc64, 8);

	uint64_t entry = eh.e_entry + (eh.e_type == ET_DYN ? base : 0);
	out->entry = entry;
	out->pml4_phys = pml4;
	out->user_stack_top = sp;
	out->image_base = 0;
	out->image_size = 0;
	fprintf(&serial, "elf: loaded %s entry=0x%lx pml4=0x%lx base=0x%lx\n", path, (unsigned long)out->entry, (unsigned long)out->pml4_phys, (unsigned long)base);
	return 0;
}
