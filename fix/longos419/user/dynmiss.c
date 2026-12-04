/* Alex OS N6-2 negative probe: NEEDs LIBNOPE.SO, which is never
   staged into the guest. ld-alexos must print a "cannot find
   library" line naming LIBNOPE.SO and exit 127; this program's
   entry must never run (the DYNMISS RAN line must never print). */
typedef unsigned long u64;
typedef long i64;

long nope_fn(long);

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

void _start(u64 argc, char **argv) {
    (void)argc; (void)argv;
    puts1("DYNMISS RAN (must not happen)\n");
    (void)nope_fn(1);
    sys1(0, 0);
}
