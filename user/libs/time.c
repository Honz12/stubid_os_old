#include "time.h"
#include "syscalls.h"
#include "string.h"

static struct tm g_tm;

time_t time(time_t *tloc) {
    time_t t = (time_t)sys_time((long *)0);
    /* syscall returns value; also store if pointer given */
    if (tloc) {
        long v = 0;
        t = (time_t)sys_time(&v);
        *tloc = (time_t)v;
        return (time_t)v;
    }
    return t;
}

clock_t clock(void) {
    struct timespec ts;
    if (sys_clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (clock_t)(ts.tv_sec * CLOCKS_PER_SEC + ts.tv_nsec / (1000000000L / CLOCKS_PER_SEC));
    }
    return 0;
}

double difftime(time_t time1, time_t time0) {
    return (double)(time1 - time0);
}

static int is_leap(int y) {
    if (y % 4 != 0) return 0;
    if (y % 100 != 0) return 1;
    return (y % 400 == 0);
}

static const int ydays[2][13] = {
    {0,0,31,59,90,120,151,181,212,243,273,304,334},
    {0,0,31,60,91,121,152,182,213,244,274,305,335}
};

static int days_before_year(int year) {
    int y = year - 1;
    return y*365 + y/4 - y/100 + y/400 - (1970-1)*365 - (1970-1)/4 + (1970-1)/100 - (1970-1)/400;
}

static void tm_from_seconds(time_t t, struct tm *out) {
    /* UTC */
    long days = (long)(t / 86400);
    long rem = (long)(t % 86400);
    if (rem < 0) { rem += 86400; days--; }

    out->tm_sec = (int)(rem % 60);
    out->tm_min = (int)((rem / 60) % 60);
    out->tm_hour = (int)(rem / 3600);

    /* civil date from days since 1970-01-01 */
    long z = days + 719468; /* days since 0000-03-01 */
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
    int y = (int)yoe + (int)era * 400;
    unsigned doy = doe - (365*yoe + yoe/4 - yoe/100);
    unsigned mp = (doy + 31*5/12); /* 0=Mar */
    unsigned d = doy - (153*mp+2)/5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    out->tm_year = y - 1900;
    out->tm_mon = (int)m - 1;
    out->tm_mday = (int)d;
    out->tm_wday = (int)((days + 4) % 7); if (out->tm_wday < 0) out->tm_wday += 7;
    int leap = is_leap(y);
    out->tm_yday = ydays[leap][m] + (int)d - 1;
    out->tm_isdst = 0;
}

time_t mktime(struct tm *tm) {
    if (!tm) return (time_t)-1;
    int year = tm->tm_year + 1900;
    int mon = tm->tm_mon + 1;
    int day = tm->tm_mday;
    /* normalize month/year */
    while (mon <= 0) { mon += 12; year--; }
    while (mon > 12) { mon -= 12; year++; }
    long days = (long)days_before_year(year);
    days += ydays[is_leap(year)][mon];
    days += day - 1;
    time_t t = (time_t)days * 86400 + (time_t)tm->tm_hour * 3600 + (time_t)tm->tm_min * 60 + (time_t)tm->tm_sec;
    /* normalize tm */
    tm_from_seconds(t, tm);
    return t;
}

struct tm *gmtime(const time_t *timer) {
    if (!timer) { static time_t z=0; timer=&z; }
    tm_from_seconds(*timer, &g_tm);
    return &g_tm;
}

struct tm *localtime(const time_t *timer) {
    /* no timezone support; same as UTC */
    return gmtime(timer);
}

static const char *wday_names[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
static const char *mon_names[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};

char *asctime(const struct tm *tm) {
    if (!tm) return NULL;
    /* "Wed Jun 30 21:49:08 1993\n" */
    static char buf[26];
    char *p = buf;
    const char *w = (tm->tm_wday>=0 && tm->tm_wday<7)?wday_names[tm->tm_wday]:"???";
    const char *m = (tm->tm_mon>=0 && tm->tm_mon<12)?mon_names[tm->tm_mon]:"???";
    p[0]=w[0];p[1]=w[1];p[2]=w[2];p[3]=' ';
    p[4]=m[0];p[5]=m[1];p[6]=m[2];p[7]=' ';
    p[8] = (char)('0' + ((tm->tm_mday/10)%10));
    p[9] = (char)('0' + (tm->tm_mday%10));
    p[10]=' ';
    p[11]=(char)('0'+((tm->tm_hour/10)%10)); p[12]=(char)('0'+(tm->tm_hour%10)); p[13]=':';
    p[14]=(char)('0'+((tm->tm_min/10)%10));  p[15]=(char)('0'+(tm->tm_min%10));  p[16]=':';
    p[17]=(char)('0'+((tm->tm_sec/10)%10));  p[18]=(char)('0'+(tm->tm_sec%10));  p[19]=' ';
    int year = tm->tm_year + 1900;
    p[20]=(char)('0'+((year/1000)%10)); p[21]=(char)('0'+((year/100)%10));
    p[22]=(char)('0'+((year/10)%10)); p[23]=(char)('0'+(year%10));
    p[24]='\n'; p[25]=0;
    return buf;
}

char *ctime(const time_t *timer) {
    return asctime(localtime(timer));
}

static void fmt_num(char *out, size_t *i, size_t max, int val, int width, char pad) {
    char tmp[16]; int n=0;
    unsigned int v = (val < 0) ? (unsigned int)(-val) : (unsigned int)val;
    if (val < 0) { if (*i + 1 < max) out[(*i)++]='-'; }
    if (v==0) tmp[n++]='0'; else { char r[16]; int rn=0; while(v && rn<16){ r[rn++]=(char)('0'+(v%10)); v/=10;} while(rn>0) tmp[n++]=r[--rn]; }
    for (int k=n; k<width; k++) if (*i + 1 < max) out[(*i)++]=pad;
    for (int k=0; k<n; k++) if (*i + 1 < max) out[(*i)++]=tmp[k];
}

size_t strftime(char *s, size_t max, const char *format, const struct tm *tm) {
    if (!s || !format || !tm || max==0) return 0;
    size_t i=0;
    for (const char *f=format; *f && i+1<max; f++) {
        if (*f != '%') { s[i++]=*f; continue; }
        f++; if (!*f) break;
        switch (*f) {
            case '%': s[i++]='%'; break;
            case 'n': s[i++]='\n'; break;
            case 't': s[i++]='\t'; break;
            case 'Y': fmt_num(s,&i,max,tm->tm_year+1900,4,'0'); break;
            case 'm': fmt_num(s,&i,max,tm->tm_mon+1,2,'0'); break;
            case 'd': fmt_num(s,&i,max,tm->tm_mday,2,'0'); break;
            case 'H': fmt_num(s,&i,max,tm->tm_hour,2,'0'); break;
            case 'M': fmt_num(s,&i,max,tm->tm_min,2,'0'); break;
            case 'S': fmt_num(s,&i,max,tm->tm_sec,2,'0'); break;
            case 'e': fmt_num(s,&i,max,tm->tm_mday,2,' '); break;
            case 'j': fmt_num(s,&i,max,tm->tm_yday+1,3,'0'); break;
            case 'w': fmt_num(s,&i,max,tm->tm_wday,1,'0'); break;
            case 'a': { const char *w=(tm->tm_wday>=0&&tm->tm_wday<7)?wday_names[tm->tm_wday]:"???"; for(int k=0;k<3&&i+1<max;k++) s[i++]=w[k]; } break;
            case 'b': case 'h': { const char *m=(tm->tm_mon>=0&&tm->tm_mon<12)?mon_names[tm->tm_mon]:"???"; for(int k=0;k<3&&i+1<max;k++) s[i++]=m[k]; } break;
            case 'F': { /* %Y-%m-%d */ char sub[16]; size_t n=strftime(sub,sizeof(sub),"%Y-%m-%d",tm); for(size_t k=0;k<n&&i+1<max;k++) s[i++]=sub[k]; } break;
            case 'T': { char sub[16]; size_t n=strftime(sub,sizeof(sub),"%H:%M:%S",tm); for(size_t k=0;k<n&&i+1<max;k++) s[i++]=sub[k]; } break;
            case 'c': { char *a=asctime(tm); for(size_t k=0;a[k]&&a[k]!='\n'&&i+1<max;k++) s[i++]=a[k]; } break;
            default: if(i+1<max) s[i++]='%'; if(i+1<max) s[i++]=*f; break;
        }
    }
    s[i]=0;
    return i;
}

int nanosleep(const struct timespec *req, struct timespec *rem) {
    (void)rem;
    if (!req) return -1;
    return sys_nanosleep(req, 0);
}
