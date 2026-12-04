/* guiq: developer-platform N4 probe (native canvas + extended GUI
   events + gui_text2 + 8 window slots). The orchestrator (no args)
   spawns two children (kid1/kid2), each opening its own window and
   exercising canvas + text2 + a timed-out event wait, then drives
   its own window through the canvas/show/text2 sequence and blocks
   in gui_event_wait for the harness to feed it events (expose,
   timeout, content click, key press/release, title close box).
   Verdicts ride the serial markers; pixels are verified host-side
   from screendumps (GOP framebuffer) by the harness. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

/* Native syscalls are int $0x80 (the apiq/sockq convention); the
   syscall instruction is the LX Linux path and wedges a native
   process. Register convention: nr=rax, args rcx, rdx, rsi. */
static inline i64 sc1(u64 n, u64 a) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory"); return r;
}
static inline i64 sc2(u64 n, u64 a, u64 b) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b) : "memory"); return r;
}
static inline i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory"); return r;
}

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
/* Marker lines are assembled in a buffer and written with ONE write
   syscall: the serial log interleaves concurrent writers at write
   granularity, and multi-call lines get split apart. */
static void lcat(char *b, int *n, const char *s) { while (*s) b[(*n)++] = *s++; b[*n] = 0; }
static void lnum(char *b, int *n, u32 v) {
    char t[12]; int i = 0;
    if (!v) { lcat(b, n, "0"); return; }
    while (v) { t[i++] = (char)('0' + (v % 10)); v /= 10; }
    while (i) { char c[2] = { t[--i], 0 }; lcat(b, n, c); }
}
static void lhex(char *b, int *n, u32 v) {
    lcat(b, n, "0x");
    for (int s = 28; s >= 0; s -= 4) { int d = (v >> s) & 15; char c[2] = { (char)(d < 10 ? '0' + d : 'a' + d - 10), 0 }; lcat(b, n, c); }
}
static void puts1(const char *s) { sc3(1, 1, (u64)s, (u64)slen(s)); }
static void putu(u32 v) {
    char b[12]; int i = 0;
    if (!v) { puts1("0"); return; }
    while (v) { b[i++] = (char)('0' + (v % 10)); v /= 10; }
    while (i) { char c[2] = { b[--i], 0 }; puts1(c); }
}
static void putx(u32 v) {
    puts1("0x");
    for (int s = 28; s >= 0; s -= 4) { int d = (v >> s) & 15; char c[2] = { (char)(d < 10 ? '0' + d : 'a' + d - 10), 0 }; puts1(c); }
}
static int api_bits(void) { i64 r = sc2(28, 0, 0); return r < 0 ? -1 : (int)(r & 0xffffffff); }

static int gui_open(const char *title, int x, int y, int w, int h) {
    /* kernel case 40: req{title[28],x,y,w,h} (48 B) arrives in rdx */
    struct { char t[28]; int x, y, w, h; } rq;
    int i = 0; while (title[i] && i < 27) { rq.t[i] = title[i]; i++; } rq.t[i] = 0;
    rq.x = x; rq.y = y; rq.w = w; rq.h = h;
    return (int)sc3(40, 0, (u64)&rq, 0);
}
static int canvas_set(int win, int w, int h) { return (int)sc3(80, (u64)win, (u64)w, (u64)h); }
static int canvas_write(int win, int x, int y, int w, int h, const u32 *px) {
    int rq[4]; rq[0] = x; rq[1] = y; rq[2] = w; rq[3] = h;
    return (int)sc3(81, (u64)win, (u64)rq, (u64)px);
}
static int canvas_show(int win) { return (int)sc1(82, (u64)win); }
static int text2(int win, int x, int y, int size, u32 color, const char *s) {
    struct { int x, y, size; u32 color; char s[120]; } rq;
    rq.x = x; rq.y = y; rq.size = size; rq.color = color;
    int i = 0; while (s[i] && i < 119) { rq.s[i] = s[i]; i++; } rq.s[i] = 0;
    return (int)sc2(83, (u64)win, (u64)&rq);
}
static int evwait(int win, u32 *out, u64 timeout) { return (int)sc3(84, (u64)win, (u64)out, timeout); }
static int gui_close(int win) { return (int)sc1(44, (u64)win); }   /* case 44 = gui_close (45 is http_get) */

#define CW 200
#define CH 120
static u32 pxbuf[CW * CH];

static void fill_px(u32 base) {
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++)
            pxbuf[y * CW + x] = (x < 100) ? base : 0x00332244u;
}

/* ---------------- child mode ---------------- */
static int kid(const char *name, int wx, int wy, u32 base) {
    int win = gui_open(name, wx, wy, 260, 180);
    if (win < 9 || win > 16) { puts1("GUIQ "); puts1(name); puts1(" badwin\n"); return 3; }
    if (canvas_set(win, CW, CH) != 0) { puts1("GUIQ "); puts1(name); puts1(" setfail\n"); return 4; }
    fill_px(base);
    if (canvas_write(win, 0, 0, CW, CH, pxbuf) != 0) { puts1("GUIQ "); puts1(name); puts1(" writefail\n"); return 5; }
    if (canvas_show(win) != 0) { puts1("GUIQ "); puts1(name); puts1(" showfail\n"); return 6; }
    if (text2(win, 8, 130, 16, 0x00FFFFFFu, name) != 0) { puts1("GUIQ "); puts1(name); puts1(" textfail\n"); return 7; }
    u32 ev[4];
    int r = evwait(win, ev, 30);   /* drains the pending expose (or times out) */
    if (r < 0) { puts1("GUIQ "); puts1(name); puts1(" waitfail\n"); return 8; }
    { char b[64]; int n = 0; lcat(b, &n, "GUIQ "); lcat(b, &n, name); lcat(b, &n, " win "); lnum(b, &n, (u32)win); lcat(b, &n, " ok\n"); puts1(b); }
    /* stay open so the harness can observe the canvas; leave on a
       close-request or after a bounded patience (~24 s of ticks --
       the harness dumps within ~10 s, and the orchestrator's reap
       wait must stay well inside its own patience) */
    for (int i = 0; i < 12; i++) {
        r = evwait(win, ev, 200);
        if (r == 5 || r < 0) break;
    }
    gui_close(win);
    return 0;
}

static i64 wait_child(i64 tid) {
    for (int i = 0; i < 100000; i++) {
        i64 r = sc1(11, (u64)tid);
        if (r != -2) return r;
        sc1(8, 1); /* sleep 1 tick */
    }
    return -999;
}

static void draw_texts(int win) {
    text2(win, 220, 10, 24, 0x00FFFFFFu, "AlexOS \xe4\xb8\xad\xe6\x96\x87 Test 123");
    text2(win, 220, 50, 12, 0x00FFFF00u, "small \xe5\xad\x97 12");
}

/* ---------------- orchestrator ---------------- */
void _start(int argc, char **argv) {
    if (argc > 1) {
        /* child entry: argv[1] = "kid1" | "kid2" */
        int is1 = (argv[1][3] == '1');
        int rc = is1 ? kid("kid1", 640, 90, 0x00228B22u) : kid("kid2", 640, 300, 0x00B03030u);
        sc1(0, (u64)rc);
        for (;;) { }
    }
    puts1("GUIQ start\n");
    int bits = api_bits();
    if (bits < 0 || !(bits & 4)) { puts1("GUIQ nobit2\n"); sc1(0, 2); for (;;) { } }

    /* spawn the two children: case 10 is (0, path, "prog args"
       single string) -- the sockq shape */
    static const char a0[] = "/GUIQ.ELF";
    i64 p1 = sc3(10, 0, (u64)a0, (u64)"guiq kid1");
    i64 p2 = sc3(10, 0, (u64)a0, (u64)"guiq kid2");
    if (p1 <= 0 || p2 <= 0) { puts1("GUIQ spawnfail\n"); sc1(0, 3); for (;;) { } }

    /* own window: fixed geometry the harness clicks against */
    int win = gui_open("guiq", 120, 90, 480, 300);
    if (win < 9 || win > 16) { puts1("GUIQ badwin\n"); sc1(0, 4); for (;;) { } }
    if (canvas_set(win, CW, CH) != 0) { puts1("GUIQ setfail\n"); sc1(0, 5); for (;;) { } }
    fill_px(0x00114488u);
    if (canvas_write(win, 0, 0, CW, CH, pxbuf) != 0) { puts1("GUIQ writefail\n"); sc1(0, 6); for (;;) { } }
    if (canvas_show(win) != 0) { puts1("GUIQ showfail\n"); sc1(0, 7); for (;;) { } }
    { char b[64]; int n = 0; lcat(b, &n, "GUIQ canvas shown win "); lnum(b, &n, (u32)win); lcat(b, &n, "\n"); puts1(b); }
    draw_texts(win);
    puts1("GUIQ text drawn\n");

    /* event sequence, driven by the harness. Direct draws (text2)
       are immediate-mode in this WM: any later full render erases
       them, so a real app redraws on expose -- this probe does the
       same, and its timeout phase tolerates expose wakeups. */
    u32 ev[4];
    int r = evwait(win, ev, 2000);
    if (r == 1) { puts1("GUIQ ev expose\n"); draw_texts(win); }
    else { puts1("GUIQ ev expose MISSING r="); putu((u32)r); puts1("\n"); }
    int tok = 0;
    for (int i = 0; i < 12 && !tok; i++) {
        r = evwait(win, ev, 40);
        if (r == 0) tok = 1;
        else if (r == 1) draw_texts(win);
        else break;
    }
    if (tok) puts1("GUIQ ev timeout ok\n");
    else { puts1("GUIQ ev timeout BAD r="); putu((u32)r); puts1("\n"); }
    int starve = 0;
    for (;;) {
        r = evwait(win, ev, 3000);
        if (r == 4) { char b[80]; int n = 0; lcat(b, &n, "GUIQ ev mouse x="); lnum(b, &n, ev[1]); lcat(b, &n, " y="); lnum(b, &n, ev[2]); lcat(b, &n, " b="); lnum(b, &n, ev[3]); lcat(b, &n, "\n"); puts1(b); starve = 0; }
        else if (r == 3 && ev[1] == 1) { char b[64]; int n = 0; lcat(b, &n, "GUIQ ev keydown "); lhex(b, &n, ev[3]); lcat(b, &n, "\n"); puts1(b); starve = 0; }
        else if (r == 3) { char b[64]; int n = 0; lcat(b, &n, "GUIQ ev keyup "); lhex(b, &n, ev[3]); lcat(b, &n, "\n"); puts1(b); starve = 0; }
        else if (r == 5) { puts1("GUIQ ev close\n"); break; }
        else if (r == 1 || r == 2) { draw_texts(win); starve = 0; }
        else if (r == 0) { if (++starve >= 5) { puts1("GUIQ ev STARVED\n"); break; } }
        else if (r < 0) { puts1("GUIQ ev ERROR\n"); break; }
    }
    gui_close(win);

    /* collect the children (case 11 wait: -2 while running) */
    i64 c1 = wait_child(p1), c2 = wait_child(p2);
    { char b[64]; int n = 0; lcat(b, &n, "GUIQ kids rc "); lnum(b, &n, (u32)c1); lcat(b, &n, " "); lnum(b, &n, (u32)c2); lcat(b, &n, "\n"); puts1(b); }
    puts1("GUIQ DONE\n");
    sc1(0, 0);
    for (;;) { }
}
