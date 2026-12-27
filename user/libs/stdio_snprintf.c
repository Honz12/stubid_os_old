#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "stdio.h"

static void sn_putc(char *buf, size_t size, size_t *pos, char c) {
    if (buf && size > 0 && *pos + 1 < size) buf[*pos] = c;
    (*pos)++;
}
static void sn_puts(char *buf, size_t size, size_t *pos, const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) sn_putc(buf, size, pos, s[i]);
}
static size_t sn_uint(char *tmp, uint64_t v, unsigned base, int upper) {
    const char *d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    size_t n = 0;
    if (v == 0) { tmp[n++] = '0'; return n; }
    char rev[32]; size_t r = 0;
    while (v && r < sizeof(rev)) { rev[r++] = d[v % base]; v /= base; }
    while (r > 0) tmp[n++] = rev[--r];
    return n;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list args) {
    size_t pos = 0;
    if (!fmt) { if (buf && size) buf[0] = 0; return 0; }
    while (*fmt) {
        if (*fmt != '%') { sn_putc(buf, size, &pos, *fmt++); continue; }
        fmt++;
        /* flags */
        int left = 0, zero = 0;
        for (;;) {
            if (*fmt == '-') { left = 1; fmt++; }
            else if (*fmt == '0') { zero = 1; fmt++; }
            else if (*fmt == '+') { fmt++; }
            else if (*fmt == ' ') { fmt++; }
            else if (*fmt == '#') { fmt++; }
            else break;
        }
        int width = 0;
        if (*fmt == '*') { width = va_arg(args, int); fmt++; if (width < 0) { left = 1; width = -width; } }
        else while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt++ - '0'); }
        int prec = -1;
        if (*fmt == '.') { fmt++; prec = 0; if (*fmt == '*') { prec = va_arg(args, int); fmt++; } else while (*fmt >= '0' && *fmt <= '9') { prec = prec * 10 + (*fmt++ - '0'); } }
        int len = 0; /* 0=def,1=l,2=ll,3=z */
        if (*fmt == 'l') { len = 1; fmt++; if (*fmt == 'l') { len = 2; fmt++; } }
        else if (*fmt == 'z') { len = 3; fmt++; }
        else if (*fmt == 'h') { fmt++; if (*fmt == 'h') fmt++; }

        char spec = *fmt ? *fmt++ : 0;
        if (!spec) break;
        char tmp[64]; size_t tlen = 0; const char *prefix = "";
        if (spec == 'c') { tmp[tlen++] = (char)va_arg(args, int); }
        else if (spec == 's') {
            const char *s = va_arg(args, const char *); if (!s) s = "(null)";
            size_t sl = 0; while (s[sl]) sl++;
            if (prec >= 0 && (size_t)prec < sl) sl = (size_t)prec;
            size_t pad = (width > (int)sl) ? (size_t)width - sl : 0;
            if (!left) for (size_t i=0;i<pad;i++) sn_putc(buf,size,&pos,' ');
            sn_puts(buf,size,&pos,s,sl);
            if (left) for (size_t i=0;i<pad;i++) sn_putc(buf,size,&pos,' ');
            continue;
        } else if (spec == 'd' || spec == 'i') {
            long long v;
            if (len == 2) v = va_arg(args, long long);
            else if (len == 1) v = va_arg(args, long);
            else v = va_arg(args, int);
            unsigned long long uv = v < 0 ? (unsigned long long)(-v) : (unsigned long long)v;
            if (v < 0) prefix = "-";
            tlen = sn_uint(tmp, uv, 10, 0);
        } else if (spec == 'u' || spec == 'x' || spec == 'X' || spec == 'o' || spec == 'p') {
            unsigned long long v;
            if (spec == 'p') v = (unsigned long long)(uintptr_t)va_arg(args, void*);
            else if (len == 2) v = va_arg(args, unsigned long long);
            else if (len == 1) v = va_arg(args, unsigned long);
            else if (len == 3) v = va_arg(args, size_t);
            else v = va_arg(args, unsigned int);
            unsigned base = 10; int upper = 0;
            if (spec == 'x' || spec == 'p') base = 16;
            if (spec == 'X') { base = 16; upper = 1; }
            if (spec == 'o') base = 8;
            if (spec == 'p') { prefix = "0x"; }
            tlen = sn_uint(tmp, v, base, upper);
        } else if (spec == '%') { tmp[tlen++] = '%'; }
        else { tmp[tlen++] = '%'; tmp[tlen++] = spec; }

        size_t plen = 0; while (prefix[plen]) plen++;
        size_t total = plen + tlen;
        size_t pad = (width > (int)total) ? (size_t)width - total : 0;
        char padch = (zero && !left) ? '0' : ' ';
        if (!left) for (size_t i=0;i<pad;i++) sn_putc(buf,size,&pos,padch);
        sn_puts(buf,size,&pos,prefix,plen);
        sn_puts(buf,size,&pos,tmp,tlen);
        if (left) for (size_t i=0;i<pad;i++) sn_putc(buf,size,&pos,' ');
    }
    if (buf && size > 0) buf[(pos < size) ? pos : (size - 1)] = 0;
    return (int)pos;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list args; va_start(args, fmt);
    int r = vsnprintf(buf, size, fmt, args);
    va_end(args); return r;
}
int sprintf(char *buf, const char *fmt, ...) {
    va_list args; va_start(args, fmt);
    int r = vsnprintf(buf, (size_t)-1, fmt, args);
    va_end(args); return r;
}
int vsprintf(char *buf, const char *fmt, va_list args) {
    return vsnprintf(buf, (size_t)-1, fmt, args);
}
