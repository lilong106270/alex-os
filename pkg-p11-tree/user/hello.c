/* Alex OS ring-3 demo program. No libc: raw int 0x80 syscalls.
   ABI: rax=number, args rcx/rdx/rsi, result in rax.
     0 exit(code)  1 write(1, buf, len)  2 read_key()  3 ticks() */
typedef unsigned long u64;

static long sys1(u64 n, u64 a) {
    long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory");
    return r;
}
static long sys3(u64 n, u64 a, u64 b, u64 c) {
    long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static void puts(const char *s) {
    u64 n = 0;
    while (s[n]) n++;
    sys3(1, 1, (u64)s, n);
}
static void putnum(u64 v) {
    char buf[24];
    int i = 23;
    buf[23] = 0;
    if (!v) buf[--i] = '0';
    while (v) { buf[--i] = (char)('0' + v % 10); v /= 10; }
    puts(buf + i);
}

void _start(void) {
    puts("Hello from ring 3! Alex OS user process alive.\n");
    puts("syscall ticks at start: ");
    putnum((u64)sys1(3, 0));
    puts("\nType keys to echo; q quits.\n");
    for (;;) {
        long k = sys1(2, 0);
        if (k == 'q') {
            puts("\nbye from ring 3\n");
            sys1(0, 42);
        }
        if (k) {
            char c[2] = { (char)k, 0 };
            sys3(1, 1, (u64)c, 1);
        }
    }
}
