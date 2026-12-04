/* Alex OS N6-1 probe: a dynamic main program. ET_DYN (PIE) with
   PT_INTERP=/NULLI.ELF and no DT_NEEDED. The kernel loads it at
   USER_BASE (nv_bias), loads the null interpreter at +128MiB, builds
   the auxv stack (D1) and starts the interpreter; the interpreter
   prints the auxv and jumps here with the static-spawn register view.
   This program then proves the D6 sentinel from the inside:
     - it mmaps 17 x 8 MiB (136 MiB cumulative), pushing the arena bump
       frontier across the interpreter span at +128 MiB: no returned VA
       may fall inside the interpreter window (the bump skip), and
       every region must be writable;
     - munmap/mprotect aimed at the interpreter base must return -1
       (the sentinel record is untouchable), while munmap of its own
       regions still returns 0.
   Written relocation-free in practice (static helpers, no globals):
   host-verified .rela.dyn has no entry the code path dereferences,
   because the null interpreter applies no relocations. */
typedef unsigned long u64;
typedef long i64;

#define IBASE 0x40008000000ULL /* USER_BASE + 0x8000000: interpreter base */
#define IWIN  0x100000ULL      /* 1 MiB guard window over the interp span */

static i64 sys1(u64 n, u64 a) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory");
    return r;
}
static i64 sys2(u64 n, u64 a, u64 b) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b) : "memory");
    return r;
}
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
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
    while (v) { buf[--i] = (char)('0' + v % 10); v /= 10; }
    puts1(buf + i);
}
static void puti64(i64 v) {
    if (v < 0) { puts1("-"); putdec((u64)(-v)); }
    else putdec((u64)v);
}
static void fail(const char *what) {
    puts1("DYNMAIN FAIL ");
    puts1(what);
    puts1("\n");
    sys1(0, 1);
}

void _start(u64 argc, char **argv) {
    puts1("DYNMAIN argc=");
    putdec(argc);
    puts1(" argv0=");
    puts1(argv[0]);
    puts1("\n");

    /* 17 x 8 MiB across the interpreter span */
    u64 vas[17];
    for (int i = 0; i < 17; i++) {
        i64 va = sys3(46, 0, 0x800000, 3);
        if (va < 0) fail("mmap");
        vas[i] = (u64)va;
        if (vas[i] >= IBASE && vas[i] < IBASE + IWIN) fail("va-in-interp");
        if (vas[i] + 0x800000 > IBASE && vas[i] < IBASE) fail("va-overlaps-interp");
        volatile unsigned char *p = (volatile unsigned char *)vas[i];
        p[0] = 0xA5;
        p[0x7FF000] = 0x5A;
        if (p[0] != 0xA5 || p[0x7FF000] != 0x5A) fail("rw");
    }
    puts1("DYNMAIN mmap17 ok\n");

    /* sentinel: the interpreter span refuses munmap/mprotect */
    i64 r1 = sys2(47, IBASE, 4096);
    i64 r2 = sys3(48, IBASE, 4096, 3);
    puts1("DYNMAIN sent-munmap=");
    puti64(r1);
    puts1(" sent-mprotect=");
    puti64(r2);
    puts1("\n");
    if (r1 != -1 || r2 != -1) fail("sentinel");

    for (int i = 0; i < 17; i++)
        if (sys2(47, vas[i], 0x800000) != 0) fail("munmap-own");
    puts1("DYNMAIN sent-ok\n");
    puts1("DYNMAIN DONE\n");
    sys1(0, 0);
}
