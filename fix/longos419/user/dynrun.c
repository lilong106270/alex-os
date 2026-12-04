/* Alex OS N6 probe runner (static ET_EXEC): spawns each target in
   argv[1..] first (so two targets run concurrently), then waits for
   each and prints its exit code. Used to verify ld-alexos failure
   semantics (127 for a missing library, spawn -1 for a missing
   interpreter) and dual-process mapping of the same .so. */
typedef unsigned long u64;
typedef long i64;

static i64 sys1(u64 n, u64 a) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory");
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
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    puts1(buf + i);
}
static void puti64(i64 v) {
    if (v < 0) { puts1("-"); putdec((u64)(-v)); }
    else putdec((u64)v);
}

void _start(u64 argc, char **argv) {
    i64 tids[4];
    u64 n = 0;
    if (argc > 5) argc = 5;
    for (u64 i = 1; i < argc; i++) {
        i64 tid = sys3(10, 0, (u64)argv[i], (u64)"");
        puts1("DYNRUN spawn ");
        puts1(argv[i]);
        puts1(" tid=");
        puti64(tid);
        puts1("\n");
        tids[n++] = tid;
    }
    for (u64 i = 0; i < n; i++) {
        if (tids[i] < 0) continue;
        i64 code = -2;
        for (int t = 0; t < 600; t++) {
            code = sys1(11, (u64)tids[i]);
            if (code != -2) break;
            sys1(8, 5);
        }
        puts1("DYNRUN code ");
        puts1(argv[i + 1]);
        puts1(" = ");
        puti64(code);
        puts1("\n");
    }
    puts1("DYNRUN DONE\n");
    sys1(0, 0);
}
