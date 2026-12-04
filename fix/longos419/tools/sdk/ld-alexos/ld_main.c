/* ld-alexos load core + runtime services (design D3c/D3d, D4).
 *
 * Runs only after phase-0 self-relocation/self-resolution (ld0.c), so
 * ordinary C, globals and PLT calls are all live here.
 *
 * Model: the kernel has already mapped the main executable (bias from
 * auxv AT_PHDR) and this interpreter. ld_start() registers the exe as
 * object 0, breadth-first loads every DT_NEEDED via load_object()
 * (open/read/lseek + case 46 mmap + case 48 mprotect, no kernel help),
 * relocates everything eagerly, runs DT_INIT/DT_INIT_ARRAY in reverse
 * load order (dependencies first), and returns AT_ENTRY. Failures
 * print "ld-alexos: <object>: <reason>" to fd 1 and exit(127).
 *
 * v1 limits (frozen, documented): relocations 0/1/6/7/8 only (COPY,
 * IRELATIVE and TLS forms are refused loudly); PT_TLS refused; eager
 * binding only; dlclose never unmaps; ~24 objects per process.
 */
typedef unsigned long u64;
typedef long i64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

struct auxinfo {
    u64 phdr, phent, phnum, base, entry;
    const char *execfn;
};

/* ---- syscalls (native ABI: rax=nr, args rcx, rdx, rsi, r8) ---- */
static i64 sys1(u64 n, u64 a) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory"); return r;
}
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory"); return r;
}
/* open takes (path, flags) in (rdx, rsi) with a dummy rcx slot. */
static i64 xopen(const char *path) { return sys3(4, 0, (u64)path, 0); }
static i64 xread(i64 fd, void *buf, u64 len) { return sys3(5, (u64)fd, (u64)buf, len); }
static i64 xclose(i64 fd) { return sys1(6, (u64)fd); }
static i64 xlseek(i64 fd, u64 off) { return sys3(24, (u64)fd, off, 0); }
static i64 xmmap(u64 len, u64 prot) { return sys3(46, 0, len, prot); }
static i64 xmprotect(u64 addr, u64 len, u64 prot) { return sys3(48, addr, len, prot); }
static void xexit(i64 code) { sys1(0, (u64)code); __builtin_unreachable(); }
static void xwrite1(const char *s, u64 n) { sys3(1, 1, (u64)s, n); }

/* ---- freestanding string/mem (clang may still call these) ---- */
void *memcpy(void *d, const void *s, u64 n) {
    u8 *dd = (u8 *)d; const u8 *ss = (const u8 *)s;
    for (u64 i = 0; i < n; i++) dd[i] = ss[i];
    return d;
}
void *memset(void *d, int c, u64 n) {
    u8 *dd = (u8 *)d;
    for (u64 i = 0; i < n; i++) dd[i] = (u8)c;
    return d;
}
static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static int seq(const char *a, const char *b) {
    u64 i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i];
}
static void scat(char *dst, const char *src) {
    u64 i = slen(dst), j = 0; while (src[j]) dst[i++] = src[j++]; dst[i] = 0;
}
static void scopy(char *dst, const char *src) { dst[0] = 0; scat(dst, src); }
static void puts1(const char *s) { xwrite1(s, slen(s)); }
static void putdec(u64 v) {
    char buf[24]; int i = 23; buf[23] = 0;
    if (!v) buf[--i] = '0';
    while (v) { buf[--i] = (char)('0' + v % 10); v /= 10; }
    puts1(buf + i);
}

/* ---- ELF views ---- */
struct ehdr { u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff; u32 flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct phdr { u32 type, flags; u64 off, vaddr, paddr, filesz, memsz, align; };
struct dyn  { i64 tag; u64 val; };
struct rela { u64 off; u64 info; i64 add; };
struct sym  { u32 name; u8 info, other; u16 shndx; u64 value, size; };

/* ---- object table ---- */
#define MAXOBJ 24
#define MAXDEP 16
#define MAXSEG 8
typedef struct {
    u64 bias;                 /* runtime addr = bias + ELF vaddr */
    u64 symtab, strtab, hash;
    u64 rela, relasz, jmprel, pltrelsz, pltrel;
    u64 init, initarr, initarrsz;
    const char *soname;       /* runtime strtab ptr or 0 */
    char name[96];            /* soname if any, else path (for messages/dedup) */
    char path[160];           /* path it was loaded from ("" for the exe) */
    char runpath[128];
    int refcount, initialized, ndeps, nneeded;
    int deps[MAXDEP];
    u32 needed_off[MAXDEP];
    int nsegs;
    u64 segv[MAXSEG], segm[MAXSEG];
    u32 segf[MAXSEG];
} obj_t;

static obj_t g_objs[MAXOBJ];
static int g_nobj;
static char g_appdir[128];    /* dirname of AT_EXECFN, trailing '/' kept */
static char g_err[160];
static int g_err_set;

static void set_err(const char *a, const char *b) {
    g_err[0] = 0; scat(g_err, "ld-alexos: "); scat(g_err, a);
    if (b) { scat(g_err, ": "); scat(g_err, b); }
    g_err_set = 1;
}
static void fail(const char *obj, const char *reason, const char *detail) {
    puts1("ld-alexos: "); puts1(obj); puts1(": "); puts1(reason);
    if (detail) { puts1(": "); puts1(detail); }
    puts1("\n");
    xexit(127);
}

/* ---- symbol lookup over the global scope (load order) ---- */
static u64 sym_lookup(const char *name) {
    for (int o = 0; o < g_nobj; o++) {
        obj_t *ob = &g_objs[o];
        if (!ob->hash || !ob->symtab) continue;
        u32 nchain = ((u32 *)ob->hash)[1];
        struct sym *syms = (struct sym *)ob->symtab;
        const char *strs = (const char *)ob->strtab;
        for (u32 i = 1; i < nchain; i++) {
            if (!syms[i].shndx || !syms[i].name) continue;
            if (seq(strs + syms[i].name, name))
                return ob->bias + syms[i].value;
        }
    }
    return 0;
}

/* ---- relocation ---- */
static void relocate_one(obj_t *ob, struct rela *r, u64 n) {
    struct sym *syms = (struct sym *)ob->symtab;
    const char *strs = (const char *)ob->strtab;
    for (u64 i = 0; i < n; i++) {
        u32 type = (u32)(r[i].info & 0xffffffffULL);
        u32 sym = (u32)(r[i].info >> 32);
        u64 *loc = (u64 *)(ob->bias + r[i].off);
        switch (type) {
        case 0: break;                                   /* NONE */
        case 8: *loc = ob->bias + (u64)r[i].add; break;  /* RELATIVE */
        case 1: case 6: case 7: {                        /* 64/GLOB_DAT/JUMP_SLOT */
            u64 S = 0;
            if (sym) {
                const char *nm = strs + syms[sym].name;
                S = sym_lookup(nm);
                if (!S) {
                    if ((syms[sym].info >> 4) == 2) S = 0;   /* STB_WEAK undef */
                    else fail(ob->name, "undefined symbol", nm);
                }
            }
            *loc = S + (u64)r[i].add;
            break; }
        case 5:  fail(ob->name, "COPY relocation not supported in v1 (recipe violation)", 0); break;
        case 37: fail(ob->name, "IRELATIVE relocation not supported in v1", 0); break;
        default:
            if (type >= 16 && type <= 23)
                fail(ob->name, "TLS relocation not supported in v1", 0);
            puts1("ld-alexos: "); puts1(ob->name); puts1(": unknown relocation type ");
            putdec(type); puts1("\n");
            xexit(127);
        }
    }
}
static void relocate_obj(obj_t *ob) {
    if (ob->rela) relocate_one(ob, (struct rela *)ob->rela, ob->relasz / 24);
    if (ob->jmprel && ob->pltrel == 7)
        relocate_one(ob, (struct rela *)ob->jmprel, ob->pltrelsz / 24);
}

/* ---- dynamic-section parse (ptrs are runtime addresses) ---- */
static void parse_dynamic(obj_t *ob, struct dyn *dyn) {
    u64 rpath_off = 0, runpath_off = 0, soname_off = 0;
    for (int i = 0; dyn[i].tag; i++) {
        u64 v = ob->bias + dyn[i].val;
        switch (dyn[i].tag) {
        case 1:  if (ob->nneeded < MAXDEP) ob->needed_off[ob->nneeded++] = (u32)dyn[i].val; break;
        case 2:  ob->pltrelsz = dyn[i].val; break;
        case 4:  ob->hash = v; break;
        case 5:  ob->strtab = v; break;
        case 6:  ob->symtab = v; break;
        case 7:  ob->rela = v; break;
        case 8:  ob->relasz = dyn[i].val; break;
        case 12: ob->init = v; break;
        case 14: soname_off = dyn[i].val; break;
        case 15: rpath_off = dyn[i].val; break;
        case 17: fail(ob->name, "DT_REL objects not supported in v1", 0); break;
        case 20: ob->pltrel = dyn[i].val; break;
        case 23: ob->jmprel = v; break;
        case 25: ob->initarr = v; break;
        case 27: ob->initarrsz = dyn[i].val; break;
        case 29: runpath_off = dyn[i].val; break;
        }
    }
    if (soname_off) {
        ob->soname = (const char *)(ob->strtab + soname_off);
        scopy(ob->name, ob->soname);
    }
    const char *rp = runpath_off ? (const char *)(ob->strtab + runpath_off)
                                 : (rpath_off ? (const char *)(ob->strtab + rpath_off) : 0);
    if (rp) scopy(ob->runpath, rp);
}

/* ---- file loading ---- */
static int read_full(i64 fd, void *buf, u64 len) {
    u64 got = 0;
    while (got < len) {
        i64 r = xread(fd, (u8 *)buf + got, len - got);
        if (r <= 0) return -1;
        got += (u64)r;
    }
    return 0;
}

/* Load the ELF at `path` into a fresh object slot. Returns index or
   -1 with g_err set (caller decides fail() vs dlerror). */
static int load_object(const char *path) {
    if (g_nobj >= MAXOBJ) { set_err(path, "too many objects"); return -1; }
    i64 fd = xopen(path);
    if (fd < 0) { set_err(path, "cannot open"); return -1; }
    struct ehdr eh;
    if (read_full(fd, &eh, sizeof(eh)) || eh.ident[0] != 0x7f || eh.ident[1] != 'E' ||
        eh.ident[2] != 'L' || eh.ident[3] != 'F' || eh.type != 3) {
        xclose(fd); set_err(path, "not an ET_DYN object"); return -1;
    }
    if (eh.phnum > 32) { xclose(fd); set_err(path, "too many phdrs"); return -1; }
    struct phdr ph[32];
    xlseek(fd, eh.phoff);
    if (read_full(fd, ph, (u64)eh.phnum * sizeof(struct phdr))) {
        xclose(fd); set_err(path, "cannot read phdrs"); return -1;
    }
    u64 lo = ~0ULL, hi = 0, dynv = 0;
    obj_t *ob = &g_objs[g_nobj];
    memset(ob, 0, sizeof(*ob));
    for (int i = 0; i < eh.phnum; i++) {
        if (ph[i].type == 1) {                                   /* PT_LOAD */
            if (ph[i].vaddr < lo) lo = ph[i].vaddr;
            if (ph[i].vaddr + ph[i].memsz > hi) hi = ph[i].vaddr + ph[i].memsz;
            if (ob->nsegs < MAXSEG) {
                ob->segv[ob->nsegs] = ph[i].vaddr;
                ob->segm[ob->nsegs] = ph[i].memsz;
                ob->segf[ob->nsegs] = ph[i].flags;
                ob->nsegs++;
            }
        } else if (ph[i].type == 2) dynv = ph[i].vaddr;          /* PT_DYNAMIC */
        else if (ph[i].type == 7 && ph[i].memsz > 0) {           /* PT_TLS */
            xclose(fd); set_err(path, "TLS in dynamic objects not supported in v1");
            return -1;
        }
    }
    if (!dynv || hi <= lo) { xclose(fd); set_err(path, "no PT_DYNAMIC/PT_LOAD"); return -1; }
    u64 lo_pg = lo & ~0xfffULL, hi_pg = (hi + 0xfff) & ~0xfffULL;
    i64 map = xmmap(hi_pg - lo_pg, 3);                           /* R|W */
    if (map < 0) { xclose(fd); set_err(path, "mmap failed"); return -1; }
    ob->bias = (u64)map - lo_pg;
    for (int i = 0; i < eh.phnum; i++) {
        if (ph[i].type != 1 || !ph[i].filesz) continue;
        xlseek(fd, ph[i].off);
        if (read_full(fd, (void *)(ob->bias + ph[i].vaddr), ph[i].filesz)) {
            xclose(fd); set_err(path, "cannot read segment"); return -1;
        }
    }
    xclose(fd);
    scopy(ob->path, path);
    scopy(ob->name, path);
    ob->refcount = 1;
    parse_dynamic(ob, (struct dyn *)(ob->bias + dynv));
    return g_nobj++;
}

/* Find a library file: app dir, then the needing object's RUNPATH
   entries (literal, colon-separated), then /LIB. Writes the found
   path into out; returns 0 on success. */
static int find_lib(const obj_t *needer, const char *name, char *out) {
    char cand[256];
    /* 1. app dir */
    scopy(cand, g_appdir); scat(cand, name);
    i64 fd = xopen(cand);
    if (fd >= 0) { xclose(fd); scopy(out, cand); return 0; }
    /* 2. RUNPATH entries of the needing object */
    if (needer && needer->runpath[0]) {
        const char *p = needer->runpath;
        while (*p) {
            const char *q = p;
            while (*q && *q != ':') q++;
            cand[0] = 0;
            u64 n = (u64)(q - p);
            for (u64 i = 0; i < n && i < 200; i++) cand[i] = p[i];
            cand[n] = 0;
            if (n && cand[n - 1] != '/') scat(cand, "/");
            scat(cand, name);
            fd = xopen(cand);
            if (fd >= 0) { xclose(fd); scopy(out, cand); return 0; }
            p = (*q == ':') ? q + 1 : q;
        }
    }
    /* 3. /LIB */
    scopy(cand, "/LIB/"); scat(cand, name);
    fd = xopen(cand);
    if (fd >= 0) { xclose(fd); scopy(out, cand); return 0; }
    return -1;
}

static int find_loaded(const char *soname) {
    for (int i = 0; i < g_nobj; i++)
        if (g_objs[i].soname && seq(g_objs[i].soname, soname)) return i;
    return -1;
}

/* Breadth-first dependency closure starting at object `from` (newly
   registered, its needed list unprocessed). fatal!=0: failures exit
   127 (startup); fatal==0: return -1 with g_err (dlopen). */
static int close_deps(int from, int fatal) {
    for (int i = from; i < g_nobj; i++) {
        obj_t *ob = &g_objs[i];
        for (int k = 0; k < ob->nneeded; k++) {
            const char *nm = (const char *)(ob->strtab + ob->needed_off[k]);
            int idx = find_loaded(nm);
            if (idx < 0) {
                char path[256];
                if (find_lib(ob, nm, path)) {
                    if (fatal) fail(ob->name, "cannot find library", nm);
                    set_err(nm, "cannot find library");
                    return -1;
                }
                idx = load_object(path);
                if (idx < 0) {
                    if (fatal) fail(ob->name, g_err, 0);
                    return -1;
                }
            } else {
                g_objs[idx].refcount++;
            }
            if (ob->ndeps < MAXDEP) ob->deps[ob->ndeps++] = idx;
        }
    }
    return 0;
}

static void finalize_obj(obj_t *ob) {
    for (int i = 0; i < ob->nsegs; i++) {
        u64 prot = 0;
        if (ob->segf[i] & 4) prot |= 1;   /* PF_R -> PROT_READ */
        if (ob->segf[i] & 2) prot |= 2;   /* PF_W -> PROT_WRITE */
        if (ob->segf[i] & 1) prot |= 4;   /* PF_X -> PROT_EXEC */
        u64 a = ob->bias + (ob->segv[i] & ~0xfffULL);
        u64 e = ob->bias + ((ob->segv[i] + ob->segm[i] + 0xfff) & ~0xfffULL);
        if (e > a) xmprotect(a, e - a, prot);
    }
}

static void run_inits(int from, int upto) {
    for (int i = upto - 1; i >= from; i--) {
        obj_t *ob = &g_objs[i];
        if (ob->initialized) continue;
        ob->initialized = 1;
        if (ob->init) ((void (*)(void))ob->init)();
        if (ob->initarr) {
            u64 n = ob->initarrsz / 8;
            u64 *arr = (u64 *)ob->initarr;
            for (u64 k = 0; k < n; k++)
                if (arr[k] && arr[k] != ~0ULL) ((void (*)(void))arr[k])();
        }
    }
}

/* ---- ld_start: called by ld0 after self-resolution ---- */
u64 ld_start(struct auxinfo *ai, u64 argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    /* app dir from AT_EXECFN (keep trailing '/') */
    {
        const char *e = ai->execfn;
        u64 last = 0, n = slen(e);
        for (u64 i = 0; i < n; i++) if (e[i] == '/') last = i + 1;
        if (last > 120) last = 120;
        for (u64 i = 0; i < last; i++) g_appdir[i] = e[i];
        g_appdir[last] = 0;
    }
    /* register the main executable as object 0 */
    obj_t *exe = &g_objs[0];
    memset(exe, 0, sizeof(*exe));
    struct phdr *ph = (struct phdr *)ai->phdr;
    u64 dynv = 0;
    for (u64 i = 0; i < ai->phnum; i++) {
        if (ph[i].type == 6) exe->bias = ai->phdr - ph[i].vaddr;   /* PT_PHDR */
        else if (ph[i].type == 2) dynv = ph[i].vaddr;              /* PT_DYNAMIC */
        else if (ph[i].type == 7 && ph[i].memsz > 0)
            fail("executable", "TLS in dynamic objects not supported in v1", ai->execfn);
    }
    if (!dynv) fail("executable", "no PT_DYNAMIC", ai->execfn);
    if (!exe->bias) {
        /* No PT_PHDR (design open item 3 fallback): read the exe's
           ehdr from file; for the lld layout the phdr array sits at
           vaddr == e_phoff, so bias = AT_PHDR - e_phoff. */
        i64 fd = xopen(ai->execfn);
        struct ehdr eh;
        if (fd >= 0 && !read_full(fd, &eh, sizeof(eh))) exe->bias = ai->phdr - eh.phoff;
        if (fd >= 0) xclose(fd);
        if (!exe->bias) fail("executable", "cannot derive load bias", ai->execfn);
    }
    exe->refcount = 1;
    scopy(exe->name, ai->execfn);
    scopy(exe->path, ai->execfn);
    g_nobj = 1;
    parse_dynamic(exe, (struct dyn *)(exe->bias + dynv));
    if (close_deps(0, 1)) xexit(127);       /* unreachable (fatal) */
    for (int i = 0; i < g_nobj; i++) relocate_obj(&g_objs[i]);
    for (int i = 1; i < g_nobj; i++) finalize_obj(&g_objs[i]);
    run_inits(0, g_nobj);
    return ai->entry;
}

/* ---- D4 runtime services (pure user space, via r8 table) ---- */
static volatile int g_dl_lock;
static int g_dl_depth;
static void dl_lock(void) {
    while (__sync_lock_test_and_set(&g_dl_lock, 1)) sys1(9, 0);
}
static void dl_unlock(void) { __sync_lock_release(&g_dl_lock); }

/* Load path + its closure, relocate/finalize/init only the new tail.
   Caller holds the lock and dl_depth. Returns object index or -1. */
static int dl_load_path(const char *path) {
    int before = g_nobj;
    int idx = load_object(path);
    if (idx < 0) return -1;
    if (close_deps(idx, 0)) return -1;
    for (int i = before; i < g_nobj; i++) relocate_obj(&g_objs[i]);
    for (int i = before; i < g_nobj; i++) finalize_obj(&g_objs[i]);
    run_inits(before, g_nobj);
    return idx;
}

static void *ld_dlopen(const char *path) {
    if (!path) { set_err("dlopen", "null path"); return 0; }
    if (g_dl_depth > 0) {           /* recursion via DT_INIT: refuse, no deadlock */
        set_err(path, "recursive dlopen not supported in v1");
        return 0;
    }
    dl_lock();
    g_dl_depth++;
    void *ret = 0;
    /* already loaded? match by soname or by path */
    int idx = find_loaded(path);
    if (idx < 0)
        for (int i = 0; i < g_nobj; i++)
            if (seq(g_objs[i].path, path)) { idx = i; break; }
    if (idx >= 0) {
        g_objs[idx].refcount++;
        ret = (void *)&g_objs[idx];
    } else {
        char full[256];
        const char *use = path;
        int has_slash = 0;
        for (const char *p = path; *p; p++) if (*p == '/') has_slash = 1;
        if (!has_slash) {
            if (!find_lib(&g_objs[0], path, full)) use = full;
            /* if not found anywhere, load_object sets the error */
        }
        idx = dl_load_path(use);
        if (idx >= 0) ret = (void *)&g_objs[idx];
    }
    g_dl_depth--;
    dl_unlock();
    return ret;
}

static u64 sym_in_obj(obj_t *ob, const char *name) {
    if (!ob->hash || !ob->symtab) return 0;
    u32 nchain = ((u32 *)ob->hash)[1];
    struct sym *syms = (struct sym *)ob->symtab;
    const char *strs = (const char *)ob->strtab;
    for (u32 i = 1; i < nchain; i++) {
        if (!syms[i].shndx || !syms[i].name) continue;
        if (seq(strs + syms[i].name, name)) return ob->bias + syms[i].value;
    }
    return 0;
}

static void *ld_dlsym(void *handle, const char *name) {
    if (!name) { set_err("dlsym", "null name"); return 0; }
    dl_lock();
    void *res = 0;
    u64 v = 0;
    if (!handle) {
        v = sym_lookup(name);
    } else if (handle == (void *)-1) {
        set_err(name, "RTLD_NEXT not supported in v1");
        dl_unlock();
        return 0;
    } else {
        obj_t *ob = (obj_t *)handle;
        if (ob < &g_objs[0] || ob >= &g_objs[MAXOBJ] || !ob->refcount) {
            set_err(name, "invalid handle");
            dl_unlock();
            return 0;
        }
        /* the object itself, then its dependency subtree (BFS) */
        int queue[MAXOBJ], qh = 0, qt = 0;
        static int seen[MAXOBJ];
        for (int i = 0; i < MAXOBJ; i++) seen[i] = 0;
        queue[qt++] = (int)(ob - &g_objs[0]);
        seen[queue[0]] = 1;
        while (qh < qt && !v) {
            obj_t *cur = &g_objs[queue[qh++]];
            v = sym_in_obj(cur, name);
            if (v) break;
            for (int k = 0; k < cur->ndeps; k++)
                if (!seen[cur->deps[k]]) { seen[cur->deps[k]] = 1; queue[qt++] = cur->deps[k]; }
        }
    }
    if (!v) set_err(name, "undefined symbol");
    else res = (void *)v;
    dl_unlock();
    return res;
}

static int ld_dlclose(void *handle) {
    obj_t *ob = (obj_t *)handle;
    if (!handle || ob < &g_objs[0] || ob >= &g_objs[MAXOBJ] || !ob->refcount) {
        set_err("dlclose", "invalid handle");
        return -1;
    }
    ob->refcount--;                 /* v1: never unmaps, never runs fini */
    return 0;
}

static char *ld_dlerror(void) {
    if (!g_err_set) return 0;
    g_err_set = 0;
    return g_err;
}

struct svctab { u64 dlopen, dlsym, dlclose, dlerror; };
static struct svctab g_svc = {
    (u64)ld_dlopen, (u64)ld_dlsym, (u64)ld_dlclose, (u64)ld_dlerror
};
u64 ld_svctab(void) { return (u64)&g_svc; }
