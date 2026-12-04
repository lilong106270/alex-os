/* upper: stdin -> stdout uppercase filter. Demonstrates pipes:
   reads fd 0 until EOF, uppercases ASCII letters, writes fd 1.
   Pipe reads that would block return -3 (EAGAIN); poll with sleep. */
typedef unsigned long u64;
typedef long i64;
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
void _start(void) {
    char buf[128];
    for (;;) {
        i64 n = sys3(5, 0, (u64)buf, sizeof(buf));
        if (n == -3) { sys3(8, 2, 0, 0); continue; }
        if (n == 0) break;                 /* EOF */
        if (n < 0) sys3(0, 2, 0, 0);
        for (i64 i = 0; i < n; i++)
            if (buf[i] >= 'a' && buf[i] <= 'z') buf[i] -= 32;
        i64 off = 0;
        while (off < n) {
            i64 w = sys3(1, 1, (u64)(buf + off), (u64)(n - off));
            if (w == -3) { sys3(8, 2, 0, 0); continue; }
            if (w < 0) sys3(0, 3, 0, 0);
            off += w;
        }
    }
    sys3(0, 0, 0, 0);
}
