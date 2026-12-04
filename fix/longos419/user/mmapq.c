/* Alex OS native ABI probe (developer platform N2). No libc: raw
   int 0x80 syscalls. Exercises mmap/munmap/mprotect (46/47/48) and the
   api_query feature bit0 they light.
   Modes (argv[1], self-spawned via syscall 10):
     (none)  full suite t1/t2/t4/t5, then t3 which must DIE on a write
             to a read-only page (the harness checks the shell lives)
     kid     mmap 1 MiB at the arena base, write pattern B, exit 7
     loop    mmap 8 MiB, touch every page, exit 0 (leak-loop child)
   Output goes to fd 1 (the tty mirrors to serial). */
typedef unsigned long u64;
typedef long i64;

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
static void puthex16(u64 v) {
    char buf[17];
    const char *h = "0123456789abcdef";
    for (int i = 15; i >= 0; i--) { buf[i] = h[v & 15]; v >>= 4; }
    buf[16] = 0;
    puts1(buf);
}
static void puthex8(u64 v) {
    char buf[9];
    const char *h = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) { buf[i] = h[v & 15]; v >>= 4; }
    buf[8] = 0;
    puts1(buf);
}
static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void fail(const char *stage) {
    puts1("MMAPQ FAIL ");
    puts1(stage);
    puts1("\n");
    sys1(0, 1);
    __builtin_unreachable();
}
static i64 wait_loop(i64 tid) {
    for (int i = 0; i < 200000; i++) {
        i64 r = sys1(11, (u64)tid);
        if (r != -2) return r;
        sys1(8, 1); /* sleep 1 tick */
    }
    return -999;
}
static u64 sysinfo_free(void) {
    u64 o[4];
    sys2(22, 0, (u64)o);
    return o[1];
}

#define MIB (1024ULL * 1024ULL)
#define PAT_A 0xAAAA000000000001ULL
#define PAT_B 0xBBBB000000000002ULL

void _start(u64 argc, char **argv) {
    const char *mode = (argc >= 2) ? argv[1] : "";

    if (streq(mode, "kid")) {
        i64 r = sys3(46, 0, MIB, 3);
        if (r < 0) { puts1("MMKID FAIL mmap\n"); sys1(0, 3); }
        u64 va = (u64)r;
        puts1("MMKID va=0x");
        puthex16(va);
        puts1("\n");
        *(volatile u64 *)va = PAT_B;
        puts1("MMKID word=0x");
        puthex16(*(volatile u64 *)va);
        puts1("\n");
        sys1(0, 7);
    }
    if (streq(mode, "loop")) {
        i64 r = sys3(46, 0, 8 * MIB, 3);
        if (r < 0) { puts1("MMLOOPK FAIL mmap\n"); sys1(0, 4); }
        u64 va = (u64)r;
        for (u64 pg = 0; pg < 8 * MIB / 4096; pg++)
            *(volatile u64 *)(va + pg * 4096) = pg;
        if (*(volatile u64 *)va != 0 ||
            *(volatile u64 *)(va + 8 * MIB - 4096) != 8 * MIB / 4096 - 1) {
            puts1("MMLOOPK FAIL pattern\n");
            sys1(0, 5);
        }
        puts1("MMLOOPK ok\n");
        sys1(0, 0); /* no munmap: exit teardown must reclaim the frames */
    }

    /* ---- suite ---- */
    u64 q = (u64)sys1(28, 0);
    puts1("MMAPQ bits=0x");
    puthex8(q & 0xffffffffULL);
    puts1("\n");
    if (!(q & 1)) fail("bit0");

    /* t1: 64 MiB pattern write/read */
    i64 r1 = sys3(46, 0, 64 * MIB, 3);
    if (r1 < 0) fail("t1-mmap");
    u64 p = (u64)r1;
    puts1("MMAPQ t1 va=0x");
    puthex16(p);
    puts1("\n");
    u64 npages = 64 * MIB / 4096;
    for (u64 i = 0; i < npages; i++) {
        *(volatile u64 *)(p + i * 4096) = 0xA500000000000000ULL | i;
        *(volatile u64 *)(p + i * 4096 + 4088) = i ^ 0x5A5A5A5A5A5A5A5AULL;
    }
    u64 errs = 0;
    for (u64 i = 0; i < npages; i++) {
        if (*(volatile u64 *)(p + i * 4096) != (0xA500000000000000ULL | i)) errs++;
        if (*(volatile u64 *)(p + i * 4096 + 4088) != (i ^ 0x5A5A5A5A5A5A5A5AULL)) errs++;
    }
    if (errs) { puts1("MMAPQ t1 errs="); putdec(errs); puts1("\n"); fail("t1-pattern"); }
    puts1("MMAPQ t1 ok\n");

    /* t2: munmap, remap (first-fit must hand the same VA back), zero check */
    if (sys2(47, p, 64 * MIB) != 0) fail("t2-munmap");
    i64 r2 = sys3(46, 0, 64 * MIB, 3);
    if (r2 < 0) fail("t2-remap");
    u64 p2 = (u64)r2;
    puts1("MMAPQ t2 va=0x");
    puthex16(p2);
    puts1("\n");
    if (p2 != p) fail("t2-sameva");
    errs = 0;
    for (u64 i = 0; i < npages; i++) {
        if (*(volatile u64 *)(p2 + i * 4096) != 0) errs++;
        if (*(volatile u64 *)(p2 + i * 4096 + 4088) != 0) errs++;
    }
    if (errs) fail("t2-zero");
    puts1("MMAPQ t2 ok\n");
    if (sys2(47, p2, 64 * MIB) != 0) fail("t2-munmap2");
    /* negative: unrecorded ranges must be rejected */
    if (sys2(47, p, 4096) != -1) fail("t2b-munmap-unrecorded");
    if (sys3(48, p, 4096, 1) != -1) fail("t2b-mprotect-unrecorded");
    if (sys3(46, 0, 256 * MIB, 3) != -1) fail("t2b-oversize");
    puts1("MMAPQ t2b ok\n");

    /* t4: two processes, same VA, contents isolated */
    i64 r4 = sys3(46, 0, MIB, 3);
    if (r4 < 0) fail("t4-mmap");
    u64 qva = (u64)r4;
    *(volatile u64 *)qva = PAT_A;
    puts1("MMAPQ t4 va=0x");
    puthex16(qva);
    puts1("\n");
    i64 tid = sys3(10, 0, (u64)"/MMAPQ.ELF", (u64)"mmapq kid");
    if (tid < 0) fail("t4-spawn");
    i64 code = wait_loop(tid);
    puts1("MMAPQ t4 kidcode=");
    putdec((u64)code);
    puts1("\n");
    if (code != 7) fail("t4-kidcode");
    if (*(volatile u64 *)qva != PAT_A) fail("t4-isolation");
    puts1("MMAPQ t4 ok\n");
    if (sys2(47, qva, MIB) != 0) fail("t4-munmap");

    /* t5: 30x spawn a child that mmaps 8 MiB and exits without munmap;
       PMM free bytes must not drift (exit teardown reclaims). */
    u64 free0 = sysinfo_free();
    for (int k = 0; k < 30; k++) {
        i64 t = sys3(10, 0, (u64)"/MMAPQ.ELF", (u64)"mmapq loop");
        if (t < 0) fail("t5-spawn");
        if (wait_loop(t) != 0) fail("t5-kidcode");
    }
    u64 free1 = sysinfo_free();
    puts1("MMAPQ t5 free0=");
    putdec(free0);
    puts1(" free1=");
    putdec(free1);
    puts1("\n");
    if (free1 + MIB < free0) fail("t5-leak");
    puts1("MMAPQ t5 ok\n");

    /* t3 (last, fatal by design): RO page must reject the write by
       killing this process; the kernel and shell must live. */
    i64 r3 = sys3(46, 0, 8192, 3);
    if (r3 < 0) fail("t3-mmap");
    u64 s = (u64)r3;
    *(volatile u64 *)s = 0x1122334455667788ULL;
    if (sys3(48, s, 8192, 1) != 0) fail("t3-mprotect-ro");
    if (*(volatile u64 *)s != 0x1122334455667788ULL) fail("t3-read-ro");
    if (sys3(48, s, 8192, 3) != 0) fail("t3-mprotect-rw");
    *(volatile u64 *)s = 0x99ULL;
    if (*(volatile u64 *)s != 0x99ULL) fail("t3-write-rw");
    if (sys3(48, s, 8192, 1) != 0) fail("t3-mprotect-ro2");
    puts1("MMAPQ t3 raising\n");
    *(volatile u64 *)s = 1; /* protection fault: process must be killed */
    puts1("MMAPQ t3 FAIL write-survived\n");
    sys1(0, 3);
}
