/* big: regression program for the multi-transaction FAT write path.
   Writes a 6000-byte patterned file in three appends (>2048 bytes,
   >8 sectors with metadata), reads it back and verifies length and
   content, printing BIGWRITE-OK on success. */
typedef unsigned long u64;
typedef long i64;
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static void puts1(const char *s) { u64 n = 0; while (s[n]) n++; sys3(1, 1, (u64)s, n); }
static void putn(i64 v) {
    char t[24]; int n = 0;
    if (!v) { puts1("0"); return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) { char c[2]; c[0] = t[--n]; c[1] = 0; puts1(c); }
}
#define TOTAL 6000
static char buf[TOTAL];
void _start(void) {
    for (int i = 0; i < TOTAL; i++) buf[i] = (char)('A' + (i / 977) % 26);
    i64 fd = sys3(4, 0, (u64)"/BIG.TXT", 0x42 /* WRONLY|CREAT */);
    if (fd < 0) { puts1("big: open for write failed\n"); sys3(0, 2, 0, 0); }
    i64 w = 0;
    for (int c = 0; c < 3; c++) {
        i64 r = sys3(1, (u64)fd, (u64)(buf + c * 2000), 2000);
        if (r != 2000) { puts1("big: chunk write failed at "); putn(c); puts1("\n"); sys3(0, 3, 0, 0); }
        w += r;
    }
    sys3(6, (u64)fd, 0, 0);
    fd = sys3(4, 0, (u64)"/BIG.TXT", 0);
    if (fd < 0) { puts1("big: reopen failed\n"); sys3(0, 4, 0, 0); }
    i64 tot = 0; i64 r;
    static char rb[512];
    while ((r = sys3(5, (u64)fd, (u64)rb, sizeof(rb))) > 0) {
        for (i64 i = 0; i < r; i++)
            if (rb[i] != (char)('A' + ((tot + i) / 977) % 26)) { puts1("big: content mismatch\n"); sys3(0, 5, 0, 0); }
        tot += r;
    }
    sys3(6, (u64)fd, 0, 0);
    if (tot != TOTAL || w != TOTAL) { puts1("big: length mismatch "); putn(tot); puts1("\n"); sys3(0, 6, 0, 0); }
    puts1("BIGWRITE-OK "); putn(tot); puts1("\n");
    sys3(0, 0, 0, 0);
}
