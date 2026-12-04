/* envtest: prints the environment it was spawned with (envp arrives in
   the third entry register, rdx - the SysV-style extension of the
   argc/argv entry ABI). Used by the O7 acceptance to prove that ush
   variables reach child processes. Exits with code 0. */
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
void _start(u64 argc, char **argv, char **envp) {
    (void)argc; (void)argv;
    u64 n = 0;
    if (envp) while (envp[n]) n++;
    emit("envtest: "); emit_u64(n); emit(" vars\n");
    for (u64 i = 0; i < n; i++) { emit("ENV "); emit(envp[i]); emit("\n"); }
    emit("envtest done\n");
    sys3(0, 0, 0, 0);
}
