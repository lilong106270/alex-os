/* bigapp: O15 acceptance program. Links against a payload object
   (tools/qemu_o15_test.py generates it with .incbin, 300,000 bytes)
   so the ELF file itself exceeds the old 262,144-byte whole-file
   limit, with the payload inside a real PT_LOAD. At runtime it sums
   the payload and prints the size and sum for the host to verify. */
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
extern const unsigned char payload[];
extern const unsigned char payload_end[];
void _start(void) {
    u64 n = (u64)(payload_end - payload);
    u64 sum = 0;
    for (u64 i = 0; i < n; i++) sum += payload[i];
    puts1("BIGAPP size="); putn((i64)n);
    puts1(" sum="); putn((i64)sum); puts1("\n");
    puts1("BIGAPP-OK\n");
    sys3(0, 0, 0, 0);
}
