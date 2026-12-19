/* clock2: Alex OS native clock suite (B-2). Freestanding GUI app on the
   native int 0x80 GUI syscalls (calc/guiq pattern). Four tabs: world
   clock (true RTC time, zone math in pure integers), alarm, stopwatch,
   countdown timer. No SSE2 in user space, no double anywhere: all time
   math is integer civil/epoch conversion (Hinnant algorithms).
   Sound: there is NO user-space beep syscall (native table ends at
   case 84; audio_beep is kernel-internal, reached only by the shell
   `beep` command and the Settings test tone), so the alarm/timer ring
   is a flashing banner + serial marker until a beep syscall lands;
   the gap is recorded in results/b2-clock-report.md, not faked.
   Startup runs a self-test through the real action path and prints
   CLOCK-SELFTEST on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
/* Host cross-check: syscalls stubbed; serial writes captured. */
static char host_out[4096];
static int host_out_n;
static i64 sc1(u64 n, u64 a) { (void)n; (void)a; return 0; }
static i64 sc2(u64 n, u64 a, u64 b) { (void)n; (void)a; (void)b; return 0; }
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 4000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; }
    (void)a; (void)c; return 0;
}
#else
static inline i64 sc1(u64 n, u64 a) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory"); return r;
}
static inline i64 sc2(u64 n, u64 a, u64 b) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b) : "memory"); return r;
}
static inline i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory"); return r;
}
#endif

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void puts1(const char *s) { sc3(1, 1, (u64)s, (u64)slen(s)); }

/* ---- integer civil/epoch math (Howard Hinnant, public domain) ---- */
static i64 days_from_civil(i64 y, int m, int d) {
    if (m <= 2) y--;
    i64 era = (y >= 0 ? y : y - 399) / 400;
    i64 yoe = y - era * 400;
    i64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(i64 z, i64 *y, int *m, int *d) {
    z += 719468;
    i64 era = (z >= 0 ? z : z - 146096) / 146097;
    i64 doe = z - era * 146097;
    i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 yy = yoe + era * 400;
    i64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    i64 mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp + (mp < 10 ? 3 : -9));
    *y = yy + (*m <= 2);
}
static i64 epoch_from_tm(i64 y, int mo, int d, int h, int mi, int s) {
    return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
}
static void tm_from_epoch(i64 e, i64 *y, int *mo, int *d, int *h, int *mi, int *s) {
    i64 days = e / 86400; i64 rem = e % 86400;
    if (rem < 0) { rem += 86400; days--; }
    civil_from_days(days, y, mo, d);
    *h = (int)(rem / 3600); *mi = (int)((rem % 3600) / 60); *s = (int)(rem % 60);
}

/* RTC is the local wall clock; the desktop treats it as local time in
   UTC+8 (taskbar shows RTC directly). World-clock zones are offsets
   from UTC derived from it. */
#define LOCAL_OFF_MIN (8 * 60)
struct zone { const char *name; int off_min; };
static const struct zone zones[8] = {
    { "Beijing", 480 }, { "Tokyo", 540 }, { "Sydney", 660 }, { "UTC", 0 },
    { "London", 0 }, { "Paris", 60 }, { "New York", -300 }, { "Los Angeles", -480 },
};

static void two(char *d, u32 v) { d[0] = (char)('0' + (v / 10) % 10); d[1] = (char)('0' + v % 10); }
static void fmt_hms(char *d, int h, int mi, int s) {
    two(d + 0, (u32)h); d[2] = ':'; two(d + 3, (u32)mi); d[5] = ':'; two(d + 6, (u32)s); d[8] = 0;
}
static void fmt_ymd(char *d, i64 y, int mo, int dd) {
    /* year (4 digits, no padding beyond 4) + -MM-DD */
    char t[8]; int tn = 0; i64 v = y;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0; while (tn) d[n++] = t[--tn];
    d[n++] = '-'; two(d + n, (u32)mo); n += 2; d[n++] = '-'; two(d + n, (u32)dd); n += 2; d[n] = 0;
}
/* stopwatch/timer display: MM:SS.cc (minutes may exceed 59) */
static void fmt_ms(char *d, u64 ms) {
    u64 total_cs = ms / 10;
    u64 mm = total_cs / 6000, ss = (total_cs / 100) % 60, cc = total_cs % 100;
    char t[8]; int tn = 0; u64 v = mm;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0;
    if (mm < 10) d[n++] = '0';   /* zero-pad minutes to 2 digits */
    while (tn) d[n++] = t[--tn];
    d[n++] = ':'; two(d + n, (u32)ss); n += 2; d[n++] = '.'; two(d + n, (u32)cc); n += 2; d[n] = 0;
}
static u64 clock_ms(void) { return (u64)sc1(56, 0); }
/* s91: native case 85 audio_beep(freq, ms) - real ring sound */
static void beep(u32 freq, u32 ms) { sc2(85, freq, ms); puts1("CLOCK-BEEP\n"); }
static void rtc_now(u32 tm[6]) { sc3(21, 0, (u64)tm, 0); }

/* ---- state ---- */
static int tab;                       /* 0 world, 1 alarm, 2 stopwatch, 3 timer */
static int a_hh = 7, a_mi = 30;       /* alarm time */
static int a_armed, a_ring, a_ndig;
static int a_dig[4];
static int sw_running;                /* stopwatch */
static u64 sw_start_ms, sw_acc_ms;
static u64 sw_laps[5];
static int sw_nlap;
static u64 tm_set_ms = 5 * 60 * 1000; /* timer */
static int tm_running, tm_done;
static u64 tm_end_ms;

/* ---- actions: every input path funnels through here ---- */
#define A_TAB 1
#define A_ALARM_DIGIT 2
#define A_ALARM_HH 3     /* param +1/-1 */
#define A_ALARM_MI 4     /* param +1/-1 */
#define A_ALARM_ARM 5
#define A_ALARM_DISMISS 6
#define A_SW_TOGGLE 7
#define A_SW_LAP 8
#define A_SW_RESET 9
#define A_TM_PRESET 10   /* param minutes */
#define A_TM_MIN 11      /* param +1/-1 */
#define A_TM_TOGGLE 12
#define A_TM_RESET 13
#define A_TM_DISMISS 14

static void sw_now_ms(u64 *out) {
    *out = sw_acc_ms + (sw_running ? clock_ms() - sw_start_ms : 0);
}
static void tm_left_ms(u64 *out) {
    if (tm_running) {
        u64 now = clock_ms();
        *out = now >= tm_end_ms ? 0 : tm_end_ms - now;
    } else {
        *out = tm_done ? 0 : tm_set_ms;
    }
}
static int alarm_due(i64 now_epoch, i64 alarm_today_epoch) {
    return now_epoch >= alarm_today_epoch && now_epoch < alarm_today_epoch + 60;
}

static void do_action(int kind, int param) {
    switch (kind) {
    case A_TAB:
        if (param >= 0 && param < 4) tab = param;
        break;
    case A_ALARM_DIGIT: {
        if (a_ndig < 4) a_dig[a_ndig++] = param;
        if (a_ndig == 4) {
            a_hh = a_dig[0] * 10 + a_dig[1];
            a_mi = a_dig[2] * 10 + a_dig[3];
            if (a_hh > 23) a_hh = 23;
            if (a_mi > 59) a_mi = 59;
        }
        break;
    }
    case A_ALARM_HH: a_hh += param; if (a_hh < 0) a_hh += 24; if (a_hh > 23) a_hh -= 24; break;
    case A_ALARM_MI: a_mi += param; if (a_mi < 0) a_mi += 60; if (a_mi > 59) a_mi -= 60; break;
    case A_ALARM_ARM: a_armed = !a_armed; a_ndig = 0; break;
    case A_ALARM_DISMISS: a_ring = 0; a_armed = 0; break;
    case A_SW_TOGGLE:
        if (sw_running) { u64 n; sw_now_ms(&n); sw_acc_ms = n; sw_running = 0; }
        else { sw_start_ms = clock_ms(); sw_running = 1; }
        break;
    case A_SW_LAP: {
        u64 n; sw_now_ms(&n);
        if (sw_nlap < 5) sw_laps[sw_nlap++] = n;
        else { for (int i = 0; i < 4; i++) sw_laps[i] = sw_laps[i + 1]; sw_laps[4] = n; }
        break;
    }
    case A_SW_RESET: sw_running = 0; sw_acc_ms = 0; sw_nlap = 0; break;
    case A_TM_PRESET: tm_set_ms = param == 0 ? 10000 : (u64)param * 60 * 1000; tm_done = 0; break;  /* param 0 = 10 s quick preset */
    case A_TM_MIN:
        if (!tm_running) {
            i64 v = (i64)tm_set_ms + (i64)param * 60 * 1000;
            if (v < 10000) v = 10000; if (v > 99 * 60 * 1000) v = 99 * 60 * 1000;
            tm_set_ms = (u64)v; tm_done = 0;
        }
        break;
    case A_TM_TOGGLE:
        if (tm_running) { u64 l; tm_left_ms(&l); tm_set_ms = l; tm_running = 0; }
        else if (!tm_done) { tm_end_ms = clock_ms() + tm_set_ms; tm_running = 1; }
        break;
    case A_TM_RESET: tm_running = 0; tm_done = 0; tm_set_ms = 5 * 60 * 1000; break;
    case A_TM_DISMISS: tm_done = 0; tm_running = 0; break;
    default: break;
    }
}

/* ---- GUI (calc pattern: canvas fill_rect + text2) ---- */
static int gui_open(const char *title, int x, int y, int w, int h) {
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
static int gui_close(int win) { return (int)sc1(44, (u64)win); }

#define WW 480
#define WH 400
static u32 band[WW * 16];
static int gwin;
static void fill_rect(int x, int y, int w, int h, u32 color) {
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(gwin, x, y + yy, w, bh, band);
    }
}
static int text_w(const char *s, int size) { return slen(s) * (size * 3 / 5 + 1); }
static void text_c(int x, int y, int w, int size, u32 color, const char *s) {
    int tw = text_w(s, size);
    text2(gwin, x + (w - tw) / 2, y, size, color, s);
}

static const char *tab_names[4] = { "World", "Alarm", "Stopwatch", "Timer" };
#define TAB_Y 8
#define TAB_H 30
#define TAB_W 112
#define CT_Y 48

/* Layered paint (logs.c standard): rects into the canvas, canvas_show
   composites the canvas copy (wiping any direct framebuffer text2), then
   text2 is drawn on top. Expose (r==1) repaints TEXT ONLY - a full
   draw_all there would call canvas_show, re-trigger render_all and a
   new expose (the B-3/B-4 loop). draw_world is text-only by nature. */
static void draw_tabs_rects(void) {
    for (int m = 0; m < 4; m++) {
        int x = 8 + m * (TAB_W + 6);
        fill_rect(x, TAB_Y, TAB_W, TAB_H, m == tab ? 0x1f7a4d : 0x2b3644);
    }
}
static void draw_tabs_text(void) {
    for (int m = 0; m < 4; m++) {
        int x = 8 + m * (TAB_W + 6);
        text_c(x, TAB_Y + 7, TAB_W, 16, 0xffffff, tab_names[m]);
    }
}
static void draw_ring_banner_rects(void) {
    /* flashing alarm banner (sound is unavailable: see header) */
    int phase = (int)((clock_ms() / 500) % 2);
    fill_rect(8, CT_Y, WW - 16, 40, phase ? 0x7a2e2e : 0x9e3a3a);
}
static void draw_ring_banner_text(const char *msg) {
    text_c(8, CT_Y + 10, WW - 16, 18, 0xffffff, msg);
}

static void draw_world(void) {
    u32 tm[6]; rtc_now(tm);
    char b[32], d[24];
    fmt_hms(b, (int)tm[3], (int)tm[4], (int)tm[5]);
    text_c(8, CT_Y + 6, WW - 16, 40, 0xffffff, b);
    fmt_ymd(d, tm[0], (int)tm[1], (int)tm[2]);
    text_c(8, CT_Y + 52, WW - 16, 16, 0x9fb6c2, d);
    i64 local_epoch = epoch_from_tm(tm[0], (int)tm[1], (int)tm[2], (int)tm[3], (int)tm[4], (int)tm[5]);
    i64 utc_epoch = local_epoch - LOCAL_OFF_MIN * 60;
    for (int i = 0; i < 8; i++) {
        int y = CT_Y + 84 + i * 32;
        i64 y2; int mo, dd, h, mi, s;
        tm_from_epoch(utc_epoch + (i64)zones[i].off_min * 60, &y2, &mo, &dd, &h, &mi, &s);
        char row[64]; int n = 0;
        const char *nm = zones[i].name; while (*nm) row[n++] = *nm++;
        row[n++] = ' '; row[n++] = '(';
        row[n++] = zones[i].off_min >= 0 ? '+' : '-';
        int ao = zones[i].off_min >= 0 ? zones[i].off_min : -zones[i].off_min;
        row[n++] = (char)('0' + (ao / 600) % 10); row[n++] = (char)('0' + (ao / 60) % 10);
        row[n++] = ':'; two(row + n, (u32)(ao % 60)); n += 2; row[n++] = ')'; row[n++] = ' ';
        fmt_hms(row + n, h, mi, s); n += 8;
        /* day shift marker vs local date */
        if (y2 != (i64)tm[0] || mo != (int)tm[1] || dd != (int)tm[2]) {
            const char *mk = (y2 < (i64)tm[0] || (y2 == (i64)tm[0] && (mo < (int)tm[1] || (mo == (int)tm[1] && dd < (int)tm[2])))) ? " -1d" : " +1d";
            while (*mk) row[n++] = *mk++;
        }
        row[n] = 0;
        text2(gwin, 16, y, 16, 0xffffff, row);
    }
}

static void draw_alarm_rects(void) {
    struct { const char *l; int kind, param, x, y, w; } btns[] = {
        { "HH+", A_ALARM_HH, 1, 16, 130, 80 }, { "HH-", A_ALARM_HH, -1, 104, 130, 80 },
        { "MM+", A_ALARM_MI, 1, 192, 130, 80 }, { "MM-", A_ALARM_MI, -1, 280, 130, 80 },
        { a_armed ? "Disarm" : "Arm", A_ALARM_ARM, 0, 368, 130, 96 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        fill_rect(btns[i].x, btns[i].y, btns[i].w, 44, btns[i].kind == A_ALARM_ARM && a_armed ? 0x1f7a4d : 0x2b3644);
    }
    if (a_ring) draw_ring_banner_rects();
}
static void draw_alarm_text(void) {
    char b[32];
    b[0] = 0;
    two(b + 0, (u32)a_hh); b[2] = ':'; two(b + 3, (u32)a_mi); b[5] = 0;
    text_c(8, CT_Y + 6, WW - 16, 40, 0xffffff, b);
    text_c(8, CT_Y + 52, WW - 16, 16, 0x9fb6c2, a_armed ? "ARMED - rings at set time" : "tap digits or +/- then Arm");
    /* digit hint: show typed prefix */
    if (a_ndig) {
        char dg[8]; int n = 0;
        for (int i = 0; i < a_ndig; i++) dg[n++] = (char)('0' + a_dig[i]);
        dg[n] = 0;
        text_c(8, CT_Y + 74, WW - 16, 16, 0x9fb6c2, dg);
    }
    struct { const char *l; int kind, param, x, y, w; } btns[] = {
        { "HH+", A_ALARM_HH, 1, 16, 130, 80 }, { "HH-", A_ALARM_HH, -1, 104, 130, 80 },
        { "MM+", A_ALARM_MI, 1, 192, 130, 80 }, { "MM-", A_ALARM_MI, -1, 280, 130, 80 },
        { a_armed ? "Disarm" : "Arm", A_ALARM_ARM, 0, 368, 130, 96 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        text_c(btns[i].x, btns[i].y + 12, btns[i].w, 18, 0xffffff, btns[i].l);
    }
    if (a_ring) draw_ring_banner_text("ALARM - press Esc or tap to dismiss");
}

static void draw_stopwatch_rects(void) {
    struct { const char *l; int kind, x, w; } btns[] = {
        { sw_running ? "Stop" : "Start", A_SW_TOGGLE, 16, 120 },
        { "Lap", A_SW_LAP, 152, 120 },
        { "Reset", A_SW_RESET, 288, 120 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        fill_rect(btns[i].x, 130, btns[i].w, 44, btns[i].kind == A_SW_TOGGLE && sw_running ? 0x1f7a4d : 0x2b3644);
    }
}
static void draw_stopwatch_text(void) {
    u64 n; sw_now_ms(&n);
    char b[24]; fmt_ms(b, n);
    text_c(8, CT_Y + 6, WW - 16, 40, 0xffffff, b);
    text_c(8, CT_Y + 52, WW - 16, 16, 0x9fb6c2, sw_running ? "running" : (sw_acc_ms ? "paused" : "ready - Space to start"));
    struct { const char *l; int kind, x, w; } btns[] = {
        { sw_running ? "Stop" : "Start", A_SW_TOGGLE, 16, 120 },
        { "Lap", A_SW_LAP, 152, 120 },
        { "Reset", A_SW_RESET, 288, 120 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        text_c(btns[i].x, 142, btns[i].w, 18, 0xffffff, btns[i].l);
    }
    for (int i = 0; i < sw_nlap; i++) {
        char row[40]; int k = 0;
        row[k++] = (char)('0' + i + 1); row[k++] = '.'; row[k++] = ' ';
        fmt_ms(row + k, sw_laps[i]);
        text2(gwin, 16, 190 + i * 28, 16, 0xffffff, row);
    }
}

static void draw_timer_rects(void) {
    struct { const char *l; int kind, param, x, w; } btns[] = {
        { "10s", A_TM_PRESET, 0, 16, 96 }, { "1m", A_TM_PRESET, 1, 120, 80 },
        { "5m", A_TM_PRESET, 5, 208, 80 }, { "10m", A_TM_PRESET, 10, 296, 80 },
        { "30m", A_TM_PRESET, 30, 384, 80 },
    };
    /* 10s preset is a real quick preset (param 0 = 10 s, not minutes) */
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        fill_rect(btns[i].x, 130, btns[i].w, 44, 0x2b3644);
    }
    struct { const char *l; int kind, param, x, w; } btns2[] = {
        { "Start", A_TM_TOGGLE, 0, 16, 120 }, { "Pause", A_TM_TOGGLE, 0, 152, 120 },
        { "Reset", A_TM_RESET, 0, 288, 120 },
    };
    /* Start/Pause share the toggle action; draw Start green when idle */
    for (unsigned i = 0; i < sizeof(btns2) / sizeof(btns2[0]); i++) {
        fill_rect(btns2[i].x, 186, btns2[i].w, 44, (i == 0 && !tm_running) ? 0x1f7a4d : 0x2b3644);
    }
    if (tm_done) draw_ring_banner_rects();
}
static void draw_timer_text(void) {
    u64 l; tm_left_ms(&l);
    char b[24]; fmt_ms(b, l);
    text_c(8, CT_Y + 6, WW - 16, 40, 0xffffff, b);
    text_c(8, CT_Y + 52, WW - 16, 16, 0x9fb6c2, tm_running ? "counting down" : (tm_done ? "time up" : "set a preset, then Start"));
    struct { const char *l; int kind, param, x, w; } btns[] = {
        { "10s", A_TM_PRESET, 0, 16, 96 }, { "1m", A_TM_PRESET, 1, 120, 80 },
        { "5m", A_TM_PRESET, 5, 208, 80 }, { "10m", A_TM_PRESET, 10, 296, 80 },
        { "30m", A_TM_PRESET, 30, 384, 80 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        text_c(btns[i].x, 142, btns[i].w, 18, 0xffffff, btns[i].l);
    }
    struct { const char *l; int kind, param, x, w; } btns2[] = {
        { "Start", A_TM_TOGGLE, 0, 16, 120 }, { "Pause", A_TM_TOGGLE, 0, 152, 120 },
        { "Reset", A_TM_RESET, 0, 288, 120 },
    };
    for (unsigned i = 0; i < sizeof(btns2) / sizeof(btns2[0]); i++) {
        text_c(btns2[i].x, 198, btns2[i].w, 18, 0xffffff, btns2[i].l);
    }
    if (tm_done) draw_ring_banner_text("TIME UP - press Esc or tap to dismiss");
}

static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, 0x1a222c);
    draw_tabs_rects();
    if (tab == 1) draw_alarm_rects();
    else if (tab == 2) draw_stopwatch_rects();
    else if (tab == 3) draw_timer_rects();
    /* draw_world is text-only */
}
static void draw_text(void) {
    draw_tabs_text();
    if (tab == 0) draw_world();
    else if (tab == 1) draw_alarm_text();
    else if (tab == 2) draw_stopwatch_text();
    else draw_timer_text();
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- hit testing ---- */
static int hit(int mx, int my, int *kind, int *param) {
    if (my >= TAB_Y && my < TAB_Y + TAB_H) {
        for (int m = 0; m < 4; m++) {
            int x = 8 + m * (TAB_W + 6);
            if (mx >= x && mx < x + TAB_W) { *kind = A_TAB; *param = m; return 1; }
        }
        return 0;
    }
    if (tab == 1) {
        struct { int kind, param, x, y, w; } b[] = {
            { A_ALARM_HH, 1, 16, 130, 80 }, { A_ALARM_HH, -1, 104, 130, 80 },
            { A_ALARM_MI, 1, 192, 130, 80 }, { A_ALARM_MI, -1, 280, 130, 80 },
            { A_ALARM_ARM, 0, 368, 130, 96 },
        };
        for (unsigned i = 0; i < sizeof(b) / sizeof(b[0]); i++)
            if (mx >= b[i].x && mx < b[i].x + b[i].w && my >= b[i].y && my < b[i].y + 44) {
                *kind = b[i].kind; *param = b[i].param; return 1;
            }
        if (a_ring && my >= CT_Y && my < CT_Y + 40) { *kind = A_ALARM_DISMISS; *param = 0; return 1; }
        return 0;
    }
    if (tab == 2) {
        struct { int kind, x, w; } b[] = {
            { A_SW_TOGGLE, 16, 120 }, { A_SW_LAP, 152, 120 }, { A_SW_RESET, 288, 120 },
        };
        for (unsigned i = 0; i < sizeof(b) / sizeof(b[0]); i++)
            if (mx >= b[i].x && mx < b[i].x + b[i].w && my >= 130 && my < 174) {
                *kind = b[i].kind; *param = 0; return 1;
            }
        return 0;
    }
    /* tab 3 */
    {
        struct { int kind, param, x, y, w; } b[] = {
            { A_TM_PRESET, 0, 16, 130, 96 }, { A_TM_PRESET, 1, 120, 130, 80 },
            { A_TM_PRESET, 5, 208, 130, 80 }, { A_TM_PRESET, 10, 296, 130, 80 },
            { A_TM_PRESET, 30, 384, 130, 80 },
            { A_TM_TOGGLE, 0, 16, 186, 120 }, { A_TM_TOGGLE, 0, 152, 186, 120 },
            { A_TM_RESET, 0, 288, 186, 120 },
        };
        for (unsigned i = 0; i < sizeof(b) / sizeof(b[0]); i++)
            if (mx >= b[i].x && mx < b[i].x + b[i].w && my >= b[i].y && my < b[i].y + 44) {
                *kind = b[i].kind; *param = b[i].param; return 1;
            }
        if (tm_done && my >= CT_Y && my < CT_Y + 40) { *kind = A_TM_DISMISS; *param = 0; return 1; }
        return 0;
    }
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_L 12
#define KC_R 18
#define KC_S 19
#define KC_1 27
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_SPACE 41
#define KC_F1 54
static void on_key(u32 code, u32 mods) {
    (void)mods;
    if (a_ring && (code == KC_ESC || code == KC_SPACE || code == KC_ENTER)) { do_action(A_ALARM_DISMISS, 0); return; }
    if (tm_done && (code == KC_ESC || code == KC_SPACE || code == KC_ENTER)) { do_action(A_TM_DISMISS, 0); return; }
    /* tabs switch on F1-F4, NOT on digits 1-4: digits are alarm entry
       (smoke run 1: typing 02:45 switched tabs instead of arming) */
    if (code >= KC_F1 && code <= KC_F1 + 3) { do_action(A_TAB, (int)(code - KC_F1)); return; }
    if (tab == 1) {
        if (code >= KC_1 && code <= KC_1 + 8) { do_action(A_ALARM_DIGIT, (int)(code - KC_1 + 1)); return; }
        if (code == KC_0) { do_action(A_ALARM_DIGIT, 0); return; }
        if (code == KC_ENTER) { do_action(A_ALARM_ARM, 0); return; }
        return;
    }
    if (tab == 2) {
        if (code == KC_SPACE || code == KC_S) { do_action(A_SW_TOGGLE, 0); return; }
        if (code == KC_L) { do_action(A_SW_LAP, 0); return; }
        if (code == KC_R) { do_action(A_SW_RESET, 0); return; }
        return;
    }
    if (tab == 3) {
        if (code == KC_ENTER || code == KC_SPACE) { do_action(A_TM_TOGGLE, 0); return; }
        if (code == KC_R) { do_action(A_TM_RESET, 0); return; }
        return;
    }
    if (code == KC_ESC) { /* world tab: esc closes via the window loop */ }
}

/* ---- self-test: drives do_action / pure logic exactly like input ---- */
static int st_total, st_pass;
static void st_fail(const char *name) {
    char b[64]; int n = 0;
    const char *p = "CLOCK-SELFTEST FAIL "; while (*p) b[n++] = *p++;
    while (*name) b[n++] = *name++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void st_ok(const char *name, int cond) {
    st_total++;
    if (cond) st_pass++;
    else st_fail(name);
}
static int seq_eq(const char *a, const char *b) {
    for (int i = 0;; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
}
static void selftest(void) {
    st_total = 0; st_pass = 0;
    /* epoch round-trips */
    {
        i64 y; int mo, d, h, mi, s;
        i64 e = epoch_from_tm(2026, 12, 6, 10, 30, 0);
        tm_from_epoch(e, &y, &mo, &d, &h, &mi, &s);
        st_ok("epoch-rt", y == 2026 && mo == 12 && d == 6 && h == 10 && mi == 30 && s == 0);
        e = epoch_from_tm(2024, 2, 29, 23, 59, 58);
        tm_from_epoch(e, &y, &mo, &d, &h, &mi, &s);
        st_ok("epoch-leap", y == 2024 && mo == 2 && d == 29 && h == 23 && mi == 59 && s == 58);
        st_ok("epoch-zero", epoch_from_tm(1970, 1, 1, 0, 0, 0) == 0);
        /* zone math: local 2026-12-06 12:00 (+8) -> UTC 04:00, New York 23:00 prev day */
        i64 loc = epoch_from_tm(2026, 12, 6, 12, 0, 0);
        i64 utc = loc - LOCAL_OFF_MIN * 60;
        tm_from_epoch(utc, &y, &mo, &d, &h, &mi, &s);
        st_ok("zone-utc", y == 2026 && mo == 12 && d == 6 && h == 4 && mi == 0);
        tm_from_epoch(utc - 300 * 60, &y, &mo, &d, &h, &mi, &s);
        st_ok("zone-nyc", y == 2026 && mo == 12 && d == 5 && h == 23 && mi == 0);
    }
    /* formatting */
    {
        char b[24];
        fmt_ms(b, 61234); st_ok("fmt-610123", seq_eq(b, "01:01.23"));
        fmt_ms(b, 59999); st_ok("fmt-5959", seq_eq(b, "00:59.99"));
        fmt_ms(b, 3600000); st_ok("fmt-60min", seq_eq(b, "60:00.00"));
        fmt_hms(b, 7, 5, 9); st_ok("fmt-hms", seq_eq(b, "07:05:09"));
        fmt_ymd(b, 2026, 12, 6); st_ok("fmt-ymd", seq_eq(b, "2026-12-06"));
    }
    /* alarm due window: fires within the 60 s after the set minute */
    st_ok("alarm-due-before", !alarm_due(epoch_from_tm(2026, 12, 6, 7, 29, 59), epoch_from_tm(2026, 12, 6, 7, 30, 0)));
    st_ok("alarm-due-at", alarm_due(epoch_from_tm(2026, 12, 6, 7, 30, 0), epoch_from_tm(2026, 12, 6, 7, 30, 0)));
    st_ok("alarm-due-late", !alarm_due(epoch_from_tm(2026, 12, 6, 7, 31, 5), epoch_from_tm(2026, 12, 6, 7, 30, 0)));
    /* tab + alarm digit entry through the real action path */
    do_action(A_TAB, 2); st_ok("tab-sw", tab == 2);
    do_action(A_TAB, 1);
    do_action(A_ALARM_DIGIT, 0); do_action(A_ALARM_DIGIT, 7);
    do_action(A_ALARM_DIGIT, 3); do_action(A_ALARM_DIGIT, 0);
    st_ok("alarm-digits", a_hh == 7 && a_mi == 30);
    do_action(A_ALARM_ARM, 0); st_ok("alarm-arm", a_armed == 1);
    do_action(A_ALARM_DISMISS, 0); st_ok("alarm-dismiss", a_armed == 0 && a_ring == 0);
    do_action(A_TAB, 0); st_ok("tab-back", tab == 0);
    /* timer presets through the real action path (param 0 = 10 s quick) */
    do_action(A_TM_PRESET, 0); st_ok("tm-preset-10s", tm_set_ms == 10000);
    do_action(A_TM_PRESET, 5); st_ok("tm-preset", tm_set_ms == 5 * 60 * 1000);
    do_action(A_TM_RESET, 0); st_ok("tm-reset", tm_set_ms == 5 * 60 * 1000 && !tm_running && !tm_done);
    /* stopwatch lap bookkeeping through the real action path */
    do_action(A_TAB, 2);
    do_action(A_SW_LAP, 0); st_ok("sw-lap", sw_nlap == 1);
    do_action(A_SW_RESET, 0); st_ok("sw-reset", sw_nlap == 0 && sw_acc_ms == 0);
    do_action(A_TAB, 0);
    /* keyboard path (smoke run 1 regression): digits must NOT switch
       tabs (alarm entry), F1-F4 switch tabs */
    do_action(A_TAB, 1);
    do_action(A_ALARM_ARM, 0); do_action(A_ALARM_DISMISS, 0);  /* ndig = 0 */
    on_key(KC_1 + 1, 0);   /* digit '2' in the alarm tab */
    st_ok("key-digit-notab", tab == 1 && a_ndig == 1);
    on_key(KC_F1 + 2, 0);  /* F3 -> stopwatch tab */
    st_ok("key-f3-tab", tab == 2);
    do_action(A_TAB, 0);
    do_action(A_ALARM_ARM, 0); do_action(A_ALARM_DISMISS, 0);  /* ndig = 0 */
    /* summary line, one write */
    char b[48]; int n = 0;
    const char *pre = "CLOCK-SELFTEST ";
    while (*pre) b[n++] = *pre++;
    const char *p2 = (st_pass == st_total) ? "PASS " : "FAIL ";
    while (*p2) b[n++] = *p2++;
    char t[8]; int tn = 0; int v = st_pass;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    while (tn) b[n++] = t[--tn];
    b[n++] = '/';
    tn = 0; v = st_total;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    while (tn) b[n++] = t[--tn];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}

#ifndef HOST_TEST
void _start(void) {
    puts1("CLOCK2 start\n");
    selftest();
    /* print RTC once so the smoke harness can arm an alarm for now+2min */
    {
        u32 tm[6]; rtc_now(tm);
        char b[48]; int n = 0;
        const char *p = "CLOCK2 rtc ";
        while (*p) b[n++] = *p++;
        fmt_ymd(b + n, tm[0], (int)tm[1], (int)tm[2]);
        while (b[n]) n++;
        b[n++] = ' '; fmt_hms(b + n, (int)tm[3], (int)tm[4], (int)tm[5]); n += 8;
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    int win = gui_open("Clock", 400, 100, WW, WH);
    if (win < 0) { puts1("CLOCK2 nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("CLOCK2 canvas fail\n");
    draw_all();
    puts1("CLOCK2-OK window open\n");
    u32 ev[4];
    int last_sec = -1, last_cs = -1, last_flash = -1;
    for (;;) {
        int r = evwait(win, ev, 10);   /* 100 ms tick: stopwatch cs + flash */
        if (r < 0 || r == 5) break;
        int acted = 0;
        if (r == 4 && (ev[3] & 1)) {
            int kind, param;
            if (hit((int)ev[1], (int)ev[2], &kind, &param)) { do_action(kind, param); acted = 1; }
        } else if (r == 3 && ev[1] == 1) {
            on_key(ev[3], ev[2]);
            acted = 1;
        }
        /* alarm / timer firing, checked every tick */
        {
            u32 tm[6]; rtc_now(tm);
            i64 now = epoch_from_tm(tm[0], (int)tm[1], (int)tm[2], (int)tm[3], (int)tm[4], (int)tm[5]);
            i64 days = days_from_civil(tm[0], (int)tm[1], (int)tm[2]);
            i64 at = days * 86400 + a_hh * 3600 + a_mi * 60;
            if (a_armed && !a_ring && alarm_due(now, at)) {
                a_ring = 1;
                char b[40]; int n = 0;
                const char *p = "CLOCK-ALARM ";
                while (*p) b[n++] = *p++;
                two(b + n, (u32)a_hh); n += 2; b[n++] = ':'; two(b + n, (u32)a_mi); n += 2;
                b[n++] = '\n'; b[n] = 0;
                puts1(b);
                beep(880, 400);
            }
            if (tm_running && clock_ms() >= tm_end_ms) {
                tm_running = 0; tm_done = 1;
                puts1("CLOCK-TIMER-DONE\n");
                beep(660, 400);
            }
        }
        /* expose (r==1): render_all just composited the canvas copy over
           the content area and wiped the text2 layer - repaint TEXT ONLY.
           A full draw_all here would call canvas_show, re-trigger
           render_all and a new expose (the B-3/B-4 loop). */
        if (r == 1) draw_text();
        /* repaint only when something visible changed */
        u32 tm2[6]; rtc_now(tm2);
        int sec = (int)tm2[5];
        u64 swv; sw_now_ms(&swv);
        int cs = (int)((swv / 10) % 100);
        int flash = (a_ring || tm_done) ? (int)((clock_ms() / 500) % 2) : 0;
        int need = acted || sec != last_sec || flash != last_flash ||
                   (sw_running && cs != last_cs) || (tm_running && sec != last_sec);
        if (need) {
            last_sec = sec; last_cs = cs; last_flash = flash;
            draw_all();
        }
    }
    gui_close(win);
    puts1("CLOCK2 closed\n");
    sc1(0, 0);
    for (;;) { }
}
#else
int main(void) {
    selftest();
    /* dump captured serial output to host stdout */
    __builtin_printf("%s", host_out);
    return 0;
}
#endif
