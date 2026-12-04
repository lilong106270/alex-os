/* clock: store demo app - a GUI clock. Opens a window through the
   gui_* syscalls and shows the RTC time (syscall 21), refreshing
   twice a second. Exits when its window is closed. */
typedef unsigned long u64;
typedef unsigned int u32;
typedef long i64;
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static void puts1(const char *s) { u64 n = 0; while (s[n]) n++; sys3(1, 1, (u64)s, n); }
struct open_req { char title[28]; u32 x, y, w, h; };
struct rect_req { u32 x, y, w, h, color; };
struct text_req { u32 x, y, color; char s[48]; };
struct event { u32 type, x, y; };
static void rect(i64 win, u32 x, u32 y, u32 w, u32 h, u32 color) {
    struct rect_req r; r.x = x; r.y = y; r.w = w; r.h = h; r.color = color;
    sys3(41, (u64)win, (u64)&r, 0);
}
static void text(i64 win, u32 x, u32 y, u32 color, const char *s) {
    struct text_req t; t.x = x; t.y = y; t.color = color;
    int i = 0; while (s[i] && i < 47) { t.s[i] = s[i]; i++; } t.s[i] = 0;
    sys3(42, (u64)win, (u64)&t, 0);
}
static void two(char *d, u32 v) { d[0] = (char)('0' + (v / 10) % 10); d[1] = (char)('0' + v % 10); }
static void paint(i64 win) {
    u32 tm[6];
    sys3(21, 0, (u64)tm, 0);
    rect(win, 0, 0, 300, 126, 0x101c26);
    char b[16];
    two(b + 0, tm[3]); b[2] = ':'; two(b + 3, tm[4]); b[5] = ':'; two(b + 6, tm[5]); b[8] = 0;
    text(win, 24, 30, 0x00c8c8, b);
    char d[24]; int n = 0;
    u32 v = tm[0]; char t[8]; int tn = 0;
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    while (tn) d[n++] = t[--tn];
    d[n++] = '-'; two(d + n, tm[1]); n += 2; d[n++] = '-'; two(d + n, tm[2]); n += 2; d[n] = 0;
    text(win, 24, 58, 0x9fb6c2, d);
    text(win, 24, 84, 0x9fb6c2, "from the App Store");
}
void _start(void) {
    struct open_req o;
    const char *t = "Clock";
    for (int i = 0; i < 28; i++) o.title[i] = 0;
    for (int i = 0; t[i]; i++) o.title[i] = t[i];
    o.x = 430; o.y = 290; o.w = 300; o.h = 150;
    i64 win = sys3(40, 0, (u64)&o, 0);
    if (win < 0) { puts1("clock: no window\n"); sys3(0, 1, 0, 0); }
    puts1("CLOCK-OK window open\n");
    paint(win);
    for (;;) {
        struct event e; e.type = 0; e.x = 0; e.y = 0;
        i64 r = sys3(43, (u64)win, (u64)&e, 0);
        if (r < 0) break;                  /* window closed */
        if (e.type == 1) paint(win);       /* expose */
        sys3(8, 50, 0, 0);                 /* sleep 50 ticks */
        paint(win);
    }
    puts1("clock: closed\n");
    sys3(0, 0, 0, 0);
}
