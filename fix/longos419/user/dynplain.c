/* Alex OS N6-2 phase-0 pre-probe: a PIE main program with
   PT_INTERP=/LDALEXOS.ELF and NO DT_NEEDED. Proves the real
   ld-alexos bootstrap (ld:0/1/2 stage markers), the auxv handover
   and the jump to AT_ENTRY before the load core is exercised.
   Also checks r8 carries a nonzero service-table pointer. */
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
static void putdec(u64 v) {
    char buf[24];
    int i = 23;
    buf[23] = 0;
    if (!v) buf[--i] = '0';
    while (v) { buf[--i] = (char)('0' + v % 10); v /= 10; }
    puts1(buf + i);
}

static __attribute__((used)) void plain_main(u64 argc, char **argv, char **envp, u64 r8v) {
    (void)envp;
    puts1("DYNPLAIN argc=");
    putdec(argc);
    puts1(" argv0=");
    puts1(argc ? argv[0] : "?");
    puts1(" r8nz=");
    putdec(r8v ? 1 : 0);
    puts1(" DONE\n");
    sys1(0, 0);
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "mov %r8, %rcx\n"
        "jmp plain_main\n");
}
