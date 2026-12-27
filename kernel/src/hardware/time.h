#pragma once
#include <stdint.h>

struct k_timeval {
    int64_t tv_sec;
    int64_t tv_usec;
};

struct k_timespec {
    int64_t tv_sec;
    int64_t tv_nsec;
};

void time_init(void);
int64_t time_now_seconds(void);
void time_gettimeofday(struct k_timeval *tv);
void time_clock_gettime_monotonic(struct k_timespec *ts);
void time_clock_gettime_realtime(struct k_timespec *ts);
uint64_t time_uptime_ms(void);
