#include "procfs.h"
#include "fs.h"
#include "../../hardware/sched.h"
#include "../../hardware/kalloc.h"
#include "../../libs/string.h"
#include "../../libs/stdio.h"

#define PROCFS_MAX_FILE 256

struct procfs_file {
    char *buf;
    size_t size;
    size_t pos;
};

/* kstat layout must match fd.c */
struct kstat_p {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t __pad0;
    uint64_t st_rdev;
    int64_t  st_size;
    int64_t  st_blksize;
    int64_t  st_blocks;
    uint64_t st_atime;
    uint64_t st_atime_nsec;
    uint64_t st_mtime;
    uint64_t st_mtime_nsec;
    uint64_t st_ctime;
    uint64_t st_ctime_nsec;
    int64_t  __unused[3];
};

static size_t p_strlen(const char *s){ size_t n=0; if(!s) return 0; while(s[n]) n++; return n; }
static void p_memcpy(void *dst,const void*src,size_t n){ uint8_t*d=dst; const uint8_t*s=src; for(size_t i=0;i<n;i++) d[i]=s[i]; }
static void p_memset(void *dst,int v,size_t n){ uint8_t*d=dst; for(size_t i=0;i<n;i++) d[i]=(uint8_t)v; }
static int p_streq(const char *a, const char *b){ if(!a||!b) return 0; while(*a&&*b){ if(*a!=*b) return 0; a++; b++; } return *a==*b; }

static void p_strcpy_cap(char *dst, size_t cap, const char *src){
    if(!dst||cap==0) return; size_t i=0; if(src){ while(src[i] && i+1<cap){ dst[i]=src[i]; i++; } } dst[i]=0;
}

static char *p_append(char *p, char *end, const char *s){
    while(p < end-1 && *s) *p++ = *s++;
    *p = 0; return p;
}

static char *p_append_u64(char *p, char *end, uint64_t v){
    char tmp[24]; int n=0;
    if(v==0) tmp[n++]='0';
    else { while(v>0 && n<23){ tmp[n++] = (char)('0' + (v%10)); v/=10; } }
    while(n-- > 0 && p < end-1) *p++ = tmp[n];
    *p=0; return p;
}

static const char *p_state_name(proc_state_t st){
    switch(st){
        case PROC_RUNNABLE: return "ready";
        case PROC_RUNNING: return "run";
        case PROC_BLOCKED: return "block";
        case PROC_EXITED: return "exit";
        default: return "?";
    }
}

static int p_is_digit(char c){ return c>='0' && c<='9'; }

static int p_parse_u64(const char *s, uint64_t *out){
    if(!s||!*s) return 0;
    uint64_t v=0;
    while(*s){
        if(!p_is_digit(*s)) return 0;
        v = v*10 + (uint64_t)(*s - '0');
        s++;
    }
    *out = v; return 1;
}

static int procfs_is_self_name(const char *name){
    return p_streq(name, "self");
}

static uint64_t procfs_resolve_pid_name(const char *name){
    if(procfs_is_self_name(name)){
        struct process *cur = sched_current();
        return cur ? cur->pid : 0;
    }
    uint64_t pid=0;
    if(!p_parse_u64(name, &pid)) return 0;
    return pid;
}

int procfs_is_path(const char *path){
    if(!path) return 0;
    if(p_streq(path, "/proc")) return 1;
    return (path[0]=='/' && path[1]=='p' && path[2]=='r' && path[3]=='o' && path[4]=='c' && (path[5]=='/' || path[5]==0));
}

static void normalize_proc_path(const char *path, char *out, size_t cap){
    /* fd_resolve_path already normalizes; just copy and trim trailing slash (except /proc) */
    p_strcpy_cap(out, cap, path ? path : "");
    size_t n = p_strlen(out);
    while(n > 5 && out[n-1] == '/') { out[n-1] = 0; n--; }
}

enum { PROC_ROOT = 1, PROC_PID_DIR = 2, PROC_PID_STAT = 3 };

static int procfs_classify(const char *path, uint64_t *pid_out, const char **leaf_out){
    static char tmp[256];
    normalize_proc_path(path, tmp, sizeof(tmp));
    if(p_streq(tmp, "/proc")) { if(pid_out)*pid_out=0; if(leaf_out)*leaf_out=NULL; return PROC_ROOT; }
    if(!(tmp[0]=='/'&&tmp[1]=='p'&&tmp[2]=='r'&&tmp[3]=='o'&&tmp[4]=='c'&&tmp[5]=='/')) return 0;
    const char *rest = tmp + 6; /* after /proc/ */
    if(!*rest) { if(pid_out)*pid_out=0; if(leaf_out)*leaf_out=NULL; return PROC_ROOT; }

    /* split first component */
    char comp[32];
    size_t i=0; while(rest[i] && rest[i] != '/' && i+1 < sizeof(comp)) { comp[i]=rest[i]; i++; }
    comp[i]=0;
    const char *after = rest[i] ? (rest + i + 1) : NULL;

    uint64_t pid = procfs_resolve_pid_name(comp);
    if(pid == 0) return 0;
    struct process *p = sched_by_pid(pid);
    if(!p) return 0;

    if(!after || !*after){
        if(pid_out) *pid_out = pid;
        if(leaf_out) *leaf_out = comp;
        return PROC_PID_DIR;
    }
    /* only "stat" or "status" supported */
    char leaf[32]; size_t j=0; while(after[j] && after[j] != '/' && j+1<sizeof(leaf)){ leaf[j]=after[j]; j++; }
    leaf[j]=0;
    if(after[j] == '/') return 0;
    if(p_streq(leaf, "stat") || p_streq(leaf, "status")){
        if(pid_out) *pid_out = pid;
        if(leaf_out) *leaf_out = leaf;
        return PROC_PID_STAT;
    }
    return 0;
}

static void procfs_file_get(void *dest, size_t size, FILE *stream){
    struct procfs_file *f = (struct procfs_file *)stream->data;
    uint8_t *out = (uint8_t *)dest;
    if(!f){ p_memset(out,0,size); return; }
    for(size_t i=0;i<size;i++){
        if(f->pos >= f->size) { p_memset(out+i,0,size-i); return; }
        out[i] = ((uint8_t*)f->buf)[f->pos++];
    }
}

static void procfs_file_send(void *src, size_t size, FILE *stream){
    (void)src; (void)size; (void)stream; /* read-only */
}

static void procfs_file_seek(uint64_t value, FILE *stream){
    struct procfs_file *f = (struct procfs_file *)stream->data;
    if(!f) return;
    if(value > f->size) value = f->size;
    f->pos = (size_t)value;
}

static uint64_t procfs_file_tell(FILE *stream){
    struct procfs_file *f = (struct procfs_file *)stream->data;
    return f ? (uint64_t)f->pos : 0;
}

static void procfs_file_flush(FILE *stream){ (void)stream; }

static void procfs_file_close(FILE *stream){
    struct procfs_file *f = (struct procfs_file *)stream->data;
    if(f){
        if(f->buf) kfree(f->buf);
        kfree(f);
    }
    kfree(stream);
}

static FILE *procfs_make_file(const char *content, size_t len){
    struct procfs_file *f = (struct procfs_file *)kalloc(sizeof(*f));
    if(!f) return NULL;
    p_memset(f,0,sizeof(*f));
    f->buf = (char *)kalloc(len ? len : 1);
    if(!f->buf){ kfree(f); return NULL; }
    if(len) p_memcpy(f->buf, content, len);
    f->size = len;
    f->pos = 0;

    FILE *s = (FILE *)kalloc(sizeof(*s));
    if(!s){ kfree(f->buf); kfree(f); return NULL; }
    p_memset(s,0,sizeof(*s));
    s->type = ST_FILE;
    s->data = f;
    s->data_size = len;
    s->get = &procfs_file_get;
    s->send = &procfs_file_send;
    s->seek = &procfs_file_seek;
    s->tell = &procfs_file_tell;
    s->flush = &procfs_file_flush;
    s->reset = &procfs_file_close;
    return s;
}

static int procfs_build_stat(uint64_t pid, char *buf, size_t cap){
    struct process *p = sched_by_pid(pid);
    if(!p) return -1;
    char *cur = buf;
    char *end = buf + cap;
    cur = p_append(cur, end, "pid ");
    cur = p_append_u64(cur, end, p->pid);
    cur = p_append(cur, end, "\nname ");
    cur = p_append(cur, end, p->name[0] ? p->name : "?");
    cur = p_append(cur, end, "\nstate ");
    cur = p_append(cur, end, p_state_name(p->state));
    cur = p_append(cur, end, "\nticks ");
    cur = p_append_u64(cur, end, p->ticks);
    cur = p_append(cur, end, "\nrip ");
    cur = p_append_u64(cur, end, p->is_user ? p->user_rip : 0);
    cur = p_append(cur, end, "\nrsp ");
    cur = p_append_u64(cur, end, p->is_user ? p->user_rsp : p->rsp);
    cur = p_append(cur, end, "\n");
    return (int)(cur - buf);
}

FILE *procfs_fopen(const char *path){
    uint64_t pid=0;
    int kind = procfs_classify(path, &pid, NULL);
    if(kind == PROC_PID_STAT){
        char buf[PROCFS_MAX_FILE];
        int n = procfs_build_stat(pid, buf, sizeof(buf));
        if(n < 0) return NULL;
        return procfs_make_file(buf, (size_t)n);
    }
    return NULL; /* dirs not opened as files */
}

#define PROCFS_MAX_ENTRIES 40
#define PROCFS_NAME_MAX 32

struct procfs_dir_entry {
    char name[PROCFS_NAME_MAX];
    uint8_t attr;
    uint32_t size;
};

struct procfs_dir_real {
    struct procfs_dir_entry entries[PROCFS_MAX_ENTRIES];
    int count;
    int pos;
    int has_unget;
    struct procfs_dir_entry unget;
};

/* keep opaque name matching header */
struct procfs_dir { struct procfs_dir_real real; };

struct pid_collect_ctx { struct procfs_dir_real *d; };

static void collect_pid_cb(const struct process *p, void *v){
    struct pid_collect_ctx *ctx = (struct pid_collect_ctx *)v;
    struct procfs_dir_real *d = ctx->d;
    if(d->count >= PROCFS_MAX_ENTRIES) return;
    char tmp[24];
    char *cur = tmp; char *end = tmp + sizeof(tmp);
    cur = p_append_u64(cur, end, p->pid);
    (void)cur;
    struct procfs_dir_entry *e = &d->entries[d->count++];
    p_strcpy_cap(e->name, sizeof(e->name), tmp);
    e->attr = FS_ATTR_DIR;
    e->size = 0;
}

static void add_entry(struct procfs_dir_real *d, const char *name, uint8_t attr, uint32_t size){
    if(d->count >= PROCFS_MAX_ENTRIES) return;
    struct procfs_dir_entry *e = &d->entries[d->count++];
    p_strcpy_cap(e->name, sizeof(e->name), name);
    e->attr = attr;
    e->size = size;
}

procfs_dir_t *procfs_opendir(const char *path){
    uint64_t pid=0;
    int kind = procfs_classify(path, &pid, NULL);
    struct procfs_dir *wrap = (struct procfs_dir *)kalloc(sizeof(*wrap));
    if(!wrap) return NULL;
    p_memset(wrap, 0, sizeof(*wrap));
    struct procfs_dir_real *d = &wrap->real;

    if(kind == PROC_ROOT){
        add_entry(d, ".", FS_ATTR_DIR, 0);
        add_entry(d, "..", FS_ATTR_DIR, 0);
        add_entry(d, "self", FS_ATTR_DIR, 0);
        struct pid_collect_ctx ctx = { d };
        sched_list(&collect_pid_cb, &ctx);
        return wrap;
    }
    if(kind == PROC_PID_DIR){
        /* verify pid exists */
        if(!sched_by_pid(pid)) { kfree(wrap); return NULL; }
        add_entry(d, ".", FS_ATTR_DIR, 0);
        add_entry(d, "..", FS_ATTR_DIR, 0);
        add_entry(d, "stat", FS_ATTR_REG, 0);
        add_entry(d, "status", FS_ATTR_REG, 0);
        return wrap;
    }
    kfree(wrap);
    return NULL;
}

int procfs_readdir(procfs_dir_t *dir, char *name, size_t name_cap,
                   uint8_t *attr, uint32_t *size){
    if(!dir) return -1;
    struct procfs_dir_real *d = &dir->real;
    struct procfs_dir_entry *e = NULL;
    if(d->has_unget){
        e = &d->unget;
        d->has_unget = 0;
    } else {
        if(d->pos >= d->count) return 0;
        e = &d->entries[d->pos++];
    }
    if(name && name_cap){
        p_strcpy_cap(name, name_cap, e->name);
    }
    if(attr) *attr = e->attr;
    if(size) *size = e->size;
    return 1;
}

void procfs_readdir_unget(procfs_dir_t *dir, const char *name,
                          uint8_t attr, uint32_t size){
    if(!dir) return;
    struct procfs_dir_real *d = &dir->real;
    p_strcpy_cap(d->unget.name, sizeof(d->unget.name), name ? name : "");
    d->unget.attr = attr;
    d->unget.size = size;
    d->has_unget = 1;
}

void procfs_closedir(procfs_dir_t *dir){
    if(dir) kfree(dir);
}

int procfs_stat_path(const char *path, struct kstat *st){
    struct kstat_p *pst = (struct kstat_p *)st;
    if(!st) return 1;
    p_memset(pst, 0, sizeof(*pst));
    uint64_t pid=0;
    int kind = procfs_classify(path, &pid, NULL);
    if(kind == PROC_ROOT){
        pst->st_mode = 0040555; /* dir */
        pst->st_nlink = 2;
        pst->st_size = 0;
        return 0;
    }
    if(kind == PROC_PID_DIR){
        pst->st_mode = 0040555;
        pst->st_nlink = 2;
        pst->st_size = 0;
        pst->st_ino = pid;
        return 0;
    }
    if(kind == PROC_PID_STAT){
        char buf[PROCFS_MAX_FILE];
        int n = procfs_build_stat(pid, buf, sizeof(buf));
        if(n < 0) return 1;
        pst->st_mode = 0100444; /* regular file */
        pst->st_nlink = 1;
        pst->st_size = n;
        pst->st_ino = pid;
        return 0;
    }
    return 1;
}

int procfs_list_dir(const char *path, FILE *out){
    procfs_dir_t *d = procfs_opendir(path);
    if(!d) return 1;
    char name[PROCFS_NAME_MAX]; uint8_t attr; uint32_t size;
    while(procfs_readdir(d, name, sizeof(name), &attr, &size) == 1){
        if(attr & FS_ATTR_DIR) fprintf(out, "%s/\n", name);
        else fprintf(out, "%s\n", name);
    }
    procfs_closedir(d);
    return 0;
}
