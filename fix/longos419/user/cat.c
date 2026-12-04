/* cat: user-space file dumper. Exercises open/read/write/close + argv.
   Usage: cat <path>  (exits 0, or 2 on usage/open error) */
typedef unsigned long u64;
typedef long i64;
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static void puts1(const char *s) {
    u64 n = 0; while (s[n]) n++;
    sys3(1, 1, (u64)s, n);
}
void _start(u64 argc, char **argv) {
    if (argc < 2) {                     /* no file: copy stdin to stdout */
        char sb[128];
        for (;;) {
            i64 m = sys3(5, 0, (u64)sb, sizeof(sb));
            if (m == -3) { sys3(8, 2, 0, 0); continue; }
            if (m <= 0) break;
            i64 off = 0;
            while (off < m) {
                i64 w = sys3(1, 1, (u64)(sb + off), (u64)(m - off));
                if (w == -3) { sys3(8, 2, 0, 0); continue; }
                if (w < 0) sys3(0, 3, 0, 0);
                off += w;
            }
        }
        sys3(0, 0, 0, 0);
    }
    i64 fd = sys3(4, 0, (u64)argv[1], 0);
    if (fd < 0) { puts1("cat: cannot open file\n"); sys3(0, 2, 0, 0); }
    char buf[4096];
    for (;;) {
        i64 n = sys3(5, (u64)fd, (u64)buf, sizeof(buf));
        if (n <= 0) break;
        sys3(1, 1, (u64)buf, (u64)n);
    }
    sys3(6, (u64)fd, 0, 0);
    sys3(0, 0, 0, 0);
}
