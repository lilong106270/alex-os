/* gui: first ring-3 GUI program. Opens a real window through the
   gui_* syscalls, paints with rects/text, reacts to expose events
   (repaint) and clicks (draws a marker, counts them), exits on 'q'
   or after ~30 seconds (3000 ticks at the calibrated 10 ms tick;
   the budget was 600 from the era when the QEMU tick was really
   ~16 ms - with an honest tick the probe's click landed right at
   the 6 s edge and the guiapp check went flaky). */
typedef unsigned long u64;
typedef unsigned int u32;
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
struct open_req { char title[28]; u32 x, y, w, h; };
struct rect_req { u32 x, y, w, h, color; };
struct text_req { u32 x, y, color; char s[48]; };
struct event { u32 type, x, y; };   /* 0 none, 1 expose, 2 click */
static void rect(i64 win, u32 x, u32 y, u32 w, u32 h, u32 color) {
    struct rect_req r; r.x = x; r.y = y; r.w = w; r.h = h; r.color = color;
    sys3(41, (u64)win, (u64)&r, 0);
}
static void text(i64 win, u32 x, u32 y, u32 color, const char *s) {
    struct text_req t; t.x = x; t.y = y; t.color = color;
    int i = 0; while (s[i] && i < 47) { t.s[i] = s[i]; i++; } t.s[i] = 0;
    sys3(42, (u64)win, (u64)&t, 0);
}
static void numstr(char *d, i64 v) {
    char t[24]; int n = 0, i = 0;
    if (!v) { d[0] = '0'; d[1] = 0; return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) d[i++] = t[--n];
    d[i] = 0;
}
static int clicks;
static void paint(i64 win, i64 ticks) {
    rect(win, 0, 0, 560, 200, 0x18303c);
    rect(win, 0, 0, 560, 26, 0x005f73);
    text(win, 10, 5, 0xffffff, "painted by a ring-3 process via syscalls");
    text(win, 16, 44, 0x00c8c8, "Hello from ring 3!");
    rect(win, 16, 70, 60, 40, 0xc0392b);
    rect(win, 86, 70, 60, 40, 0x27ae60);
    rect(win, 156, 70, 60, 40, 0x2471a3);
    char b[40]; int n = 0;
    const char *p = "clicks: "; while (*p) b[n++] = *p++;
    char ns[16]; numstr(ns, clicks); p = ns; while (*p) b[n++] = *p++;
    b[n] = 0;
    text(win, 16, 126, 0xffffff, b);
    n = 0; p = "uptime ticks: "; while (*p) b[n++] = *p++;
    numstr(ns, ticks); p = ns; while (*p) b[n++] = *p++;
    b[n] = 0;
    text(win, 16, 150, 0x9fb6c2, b);
    text(win, 16, 176, 0x9fb6c2, "click inside, or press q in the tty");
}
void _start(void) {
    struct open_req o;
    const char *t = "Ring-3 GUI Demo"; int i = 0;
    while (t[i]) { o.title[i] = t[i]; i++; } o.title[i] = 0;
    o.x = 300; o.y = 170; o.w = 560; o.h = 224;
    i64 win = sys3(40, 0, (u64)&o, 0);
    if (win < 0) { puts1("gui: cannot open window\n"); sys3(0, 2, 0, 0); }
    puts1("GUIAPP-OK win "); putn(win); puts1("\n");
    paint(win, 0);
    i64 start = sys3(3, 0, 0, 0);
    for (;;) {
        struct event e; e.type = 0;
        i64 ev = sys3(43, (u64)win, (u64)&e, 0);
        if (ev == 1) paint(win, sys3(3, 0, 0, 0) - start);
        if (ev == 2) {
            clicks++;
            rect(win, e.x > 8 ? e.x - 8 : 0, e.y > 8 ? e.y - 8 : 0, 16, 16, 0xf1c40f);
            paint(win, sys3(3, 0, 0, 0) - start);
        }
        i64 k = sys3(2, 0, 0, 0);
        if (k == 'q') break;
        i64 el = sys3(3, 0, 0, 0) - start;
        if (el >= 3000) break;
        sys3(8, 5, 0, 0);
    }
    sys3(44, (u64)win, 0, 0);
    puts1("gui: window closed, clicks "); putn(clicks); puts1("\n");
    sys3(0, 0, 0, 0);
}
