/* Fault-injection demo: touches an unmapped user page on purpose.
   Expected: the kernel kills this process (exit code 1014) and the
   shell keeps running. */
typedef unsigned long u64;
static long sys3(u64 n, u64 a, u64 b, u64 c) {
    long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
void _start(void) {
    const char *m = "bad: about to touch an unmapped page...\n";
    u64 n = 0; while (m[n]) n++;
    sys3(1, 1, (u64)m, n);
    volatile unsigned char *p = (volatile unsigned char *)0x4000008000000ULL; /* USER_BASE + 128 MiB: in range, unmapped */
    *p = 42;
    for (;;) { }
}
