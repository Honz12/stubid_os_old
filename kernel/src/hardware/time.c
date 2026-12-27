#include "time.h"
#include "sched.h"
#include "../limine_req.h"

static int64_t boot_epoch = 0;

void time_init(void) {
    if (date_at_boot_req.response) {
        boot_epoch = date_at_boot_req.response->timestamp;
    } else {
        boot_epoch = 0;
    }
}

uint64_t time_uptime_ms(void) {
    int hz = sched_tick_hz();
    if (hz <= 0) hz = 100;
    uint64_t j = sched_jiffies();
    return (j * 1000ULL) / (uint64_t)hz;
}

int64_t time_now_seconds(void) {
    return boot_epoch + (int64_t)(time_uptime_ms() / 1000ULL);
}

void time_gettimeofday(struct k_timeval *tv) {
    if (!tv) return;
    uint64_t ms = time_uptime_ms();
    tv->tv_sec = boot_epoch + (int64_t)(ms / 1000ULL);
    tv->tv_usec = (int64_t)((ms % 1000ULL) * 1000ULL);
}

void time_clock_gettime_monotonic(struct k_timespec *ts) {
    if (!ts) return;
    uint64_t ms = time_uptime_ms();
    ts->tv_sec = (int64_t)(ms / 1000ULL);
    ts->tv_nsec = (int64_t)((ms % 1000ULL) * 1000000ULL);
}

void time_clock_gettime_realtime(struct k_timespec *ts) {
    if (!ts) return;
    uint64_t ms = time_uptime_ms();
    ts->tv_sec = boot_epoch + (int64_t)(ms / 1000ULL);
    ts->tv_nsec = (int64_t)((ms % 1000ULL) * 1000000ULL);
}
