#include "limine.h"

// Finally, define the start and end markers for the Limine requests. These can
// also be moved anywhere, to any .c file, as seen fit.

__attribute__((used, section(".limine_requests_start")))
volatile uint64_t limine_requests_start_marker[4] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end")))
volatile uint64_t limine_requests_end_marker[2] = LIMINE_REQUESTS_END_MARKER;

__attribute__((used, section(".limine_requests")))
volatile struct limine_memmap_request memmap_req = {
	.id = LIMINE_MEMMAP_REQUEST_ID,
	.revision = 0
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_hhdm_request hhdm_req = {
	.id = LIMINE_HHDM_REQUEST_ID,
	.revision = 0
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_date_at_boot_request date_at_boot_req = {
	.id = LIMINE_DATE_AT_BOOT_REQUEST_ID,
	.revision = 0
};


