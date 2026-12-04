/* Alex OS N6-2 acceptance probe: dynamic main program.
   PIE, PT_INTERP=/LDALEXOS.ELF, DT_NEEDED = LIBBAR.SO only;
   libbar itself NEEDs libfoo. Exercises: transitive dependency
   loading, cross-library function calls (exe->bar->foo), data
   symbols across libraries (bar_data read here, foo_data read
   inside bar_fn). Expected: bar_fn(1)=445, bar_data=222. */
typedef unsigned long u64;
typedef long i64;

extern long bar_data;
long bar_fn(long);

static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static i64 sys1(u64 n, u64 a) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory");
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
    (void)argc; (void)argv;
    i64 r = bar_fn(1);
    puts1("HELLODYN bar_fn(1)=");
    puti64(r);
    puts1(" bar_data=");
    puti64(bar_data);
    puts1(" DONE\n");
    sys1(0, (r == 445 && bar_data == 222) ? 0 : 3);
}
