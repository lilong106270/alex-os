/* Alex OS N6-2 negative probe: PT_INTERP=/NOLD.ELF, which does not
   exist. The kernel's load_interp fails, so spawn itself returns
   -1 and this entry never runs (DYNBAD RAN must never print). */
typedef unsigned long u64;
typedef long i64;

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
    puts1("DYNBAD RAN (must not happen)\n");
    sys1(0, 0);
}
