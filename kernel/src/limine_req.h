#pragma once
#include <stdint.h>
#include <limine.h>

extern volatile uint64_t limine_requests_start_marker[4];
extern volatile uint64_t limine_requests_end_marker[2];
extern volatile struct limine_memmap_request memmap_req;
extern volatile struct limine_hhdm_request hhdm_req;
extern volatile struct limine_date_at_boot_request date_at_boot_req;

