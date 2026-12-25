#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct {
	uint64_t entry;
	uint64_t pml4_phys;
	uint64_t user_stack_top;
	uint64_t image_base;
	uint64_t image_size;
} elf_image_t;

// Loads an ELF64 (ET_EXEC or ET_DYN) from a FAT32 path into a new user address space.
// argv strings (argc count) are copied onto the user stack (Linux x86_64 ABI).
// Returns 0 on success.
int elf_load_path(const char *path, int argc, char *const argv[], elf_image_t *out);
