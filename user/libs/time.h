#ifndef STUBID_TIME_H
#define STUBID_TIME_H

#include <stddef.h>
#include <stdint.h>

typedef long time_t;
typedef long clock_t;

struct tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
};

static inline time_t time(time_t *t){ if(t) *t = 0; return 0; }
static inline clock_t clock(void){ return 0; }

#endif
