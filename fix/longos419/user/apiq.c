/* Alex OS native ABI probe (developer platform N1). No libc: raw
   int 0x80 syscalls. Exercises api_query (28): type 0 returns
   (API_LEVEL << 32) | feature bits; an unknown type must return -1.
   Output goes to fd 1 (the tty mirrors to serial). */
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
    while (v) { buf[--i] = (char)('0' + v % 10); v /= 10; }
    puts1(buf + i);
}
static void puthex8(u64 v) {
    char buf[9];
    const char *h = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) { buf[i] = h[v & 15]; v >>= 4; }
    buf[8] = 0;
    puts1(buf);
}

void _start(void) {
    u64 r = (u64)sys1(28, 0);
    puts1("APIQ level=");
    putdec(r >> 32);
    puts1(" bits=0x");
    puthex8(r & 0xffffffffULL);
    puts1("\n");
    puts1("APIQ bit0=");
    puts1((r & 1) ? "SET" : "CLEAR");
    puts1("\n");
    puts1("APIQ bit1=");
    puts1((r & 2) ? "SET" : "CLEAR");
    puts1("\n");
    puts1("APIQ bit2=");
    puts1((r & 4) ? "SET" : "CLEAR");
    puts1("\n");
    puts1("APIQ bit3=");
    puts1((r & 8) ? "SET" : "CLEAR");
    puts1("\n");
    i64 bad = sys1(28, 99);
    puts1("APIQ badtype=");
    if (bad == -1) puts1("-1");
    else { puts1("UNEXPECTED "); putdec((u64)bad); }
    puts1("\n");
    puts1("APIQ DONE\n");
    sys1(0, 0);
}
