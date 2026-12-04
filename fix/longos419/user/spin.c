/* spin: background-friendly demo. Prints a line every ~0.5 s using
   the sleep syscall, so it visibly runs CONCURRENTLY with the shell
   when spawned (not run). Exits with code 7. */
typedef unsigned long u64;
typedef long i64;
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static void emit(const char *s) { sys3(1, 1, (u64)s, slen(s)); }
static void emit_u64(u64 v) {
    char t[20]; int n = 0;
    do { t[n++] = (char)('0' + (v % 10)); v /= 10; } while (v);
    while (n) { char c = t[--n]; sys3(1, 1, (u64)&c, 1); }
}
void _start(u64 argc, char **argv) {
    u64 pid = (u64)sys3(7, 0, 0, 0);
    u64 steps = 6;
    if (argc > 1) {                     /* optional: spin <steps> for a longer run */
        u64 v = 0;
        for (const char *p = argv[1]; *p >= '0' && *p <= '9'; p++) v = v * 10 + (u64)(*p - '0');
        if (v > 0 && v <= 100000) steps = v;
    }
    for (u64 i = 0; i < steps; i++) {
        emit("spin[pid "); emit_u64(pid); emit("] step ");
        emit_u64(i); emit(" t="); emit_u64((u64)sys3(3, 0, 0, 0)); emit("\n");
        sys3(8, 50, 0, 0);            /* sleep ~0.5 s */
    }
    emit("spin done\n");
    sys3(0, 7, 0, 0);
}
