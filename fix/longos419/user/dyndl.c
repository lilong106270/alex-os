/* Alex OS N6-3 acceptance probe: runtime dlopen/dlsym via the r8
   service table handed over by ld-alexos.
     dlopen("LIBBAZ.SO")   (app dir) -> dlsym baz_fn/baz_data, call
     dlsym miss            -> NULL + dlerror naming the symbol
     dlopen("LIBQUX.SO")   (only in /LIB) -> qux_fn(7) = 21
     dlopen("LIBNOPE.SO")  (nowhere) -> NULL + dlerror naming it
     dlclose ok / bogus    -> 0 / -1
   Prints one DYNDL line per step; ends with DYNDL DONE. */
typedef unsigned long u64;
typedef long i64;

typedef void *(*dlopen_t)(const char *);
typedef void *(*dlsym_t)(void *, const char *);
typedef int (*dlclose_t)(void *);
typedef char *(*dlerror_t)(void);
struct svc { dlopen_t dlopen; dlsym_t dlsym; dlclose_t dlclose; dlerror_t dlerror; };

static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static i64 sys1(u64 n, u64 a) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory");
    return r;
}
static void puts1(const char *s) {
    u64 n = 0;
    while (s[n]) n++;
    sys3(1, 1, (u64)s, n);
}
static void putdec(u64 v) {
    char buf[24];
    int i = 23;
    buf[23] = 0;
    if (!v) buf[--i] = '0';
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    puts1(buf + i);
}
static void puti64(i64 v) {
    if (v < 0) { puts1("-"); putdec((u64)(-v)); }
    else putdec((u64)v);
}
static int has(const char *s, const char *sub) {
    if (!s) return 0;
    for (u64 i = 0; s[i]; i++) {
        u64 j = 0;
        while (sub[j] && s[i + j] == sub[j]) j++;
        if (!sub[j]) return 1;
    }
    return 0;
}
static int fails;
static void expect(const char *what, i64 got, i64 want) {
    puts1("DYNDL ");
    puts1(what);
    puts1("=");
    puti64(got);
    puts1("\n");
    if (got != want) fails++;
}

static __attribute__((used)) void dl_main(u64 argc, char **argv, char **envp, u64 r8v) {
    (void)argc; (void)argv; (void)envp;
    struct svc *svc = (struct svc *)r8v;
    expect("svc", svc ? 1 : 0, 1);
    if (!svc) { sys1(0, 3); }

    void *h = svc->dlopen("LIBBAZ.SO");
    expect("open-baz", h ? 1 : 0, 1);
    long (*baz_fn)(long) = (long (*)(long))svc->dlsym(h, "baz_fn");
    expect("baz_fn(5)", baz_fn ? baz_fn(5) : -999, 82);
    long *baz_data = (long *)svc->dlsym(h, "baz_data");
    expect("baz_data", baz_data ? *baz_data : -999, 77);

    void *miss = svc->dlsym(h, "nope_fn");
    expect("miss-null", miss ? 1 : 0, 0);
    char *err = svc->dlerror();
    expect("miss-err-names", has(err, "nope_fn"), 1);

    void *h2 = svc->dlopen("LIBQUX.SO");
    expect("open-qux-lib", h2 ? 1 : 0, 1);
    long (*qux_fn)(long) = (long (*)(long))svc->dlsym(h2, "qux_fn");
    expect("qux_fn(7)", qux_fn ? qux_fn(7) : -999, 21);

    void *h3 = svc->dlopen("LIBNOPE.SO");
    expect("open-nope", h3 ? 1 : 0, 0);
    err = svc->dlerror();
    expect("nope-err-names", has(err, "LIBNOPE.SO"), 1);

    expect("close-ok", svc->dlclose(h), 0);
    expect("close-bogus", svc->dlclose((void *)0x1234), -1);

    puts1("DYNDL DONE\n");
    sys1(0, fails ? 3 : 0);
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "mov %r8, %rcx\n"
        "jmp dl_main\n");
}
