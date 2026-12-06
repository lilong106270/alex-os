/* powerstat: Alex OS native power-statistics viewer (B-5, last B item).
   Freestanding GUI app on the native int 0x80 syscalls (clock2 pattern).
   Honest scope, by code survey (see results/b5-powerstat-report.md):
   the tree has NO reachable battery data source -- ACPI parses only
   XSDT/MADT/FADT/HPET + \_S5 poweroff (no _BIF/_BST, no AML interpreter),
   ec.c is P-256 elliptic-curve crypto (not an embedded controller),
   power.c is only system_reboot(), the native syscall table has no power
   query case, the synthetic /sys tree has no power_supply class, and
   QEMU q35 emulates no battery device. So the app probes the real
   channels that exist (/sys/class listing via getdents, BAT0/AC sysfs
   files, sysinfo uptime, RTC) and reports "no battery device" when they
   come back empty. It NEVER invents a percentage, wattage or time.
   The only real power-adjacent numbers shown are uptime-derived:
   boot time (RTC minus sysinfo uptime) and elapsed run time.
   Startup runs a self-test through the real probe/action path and
   prints PWR-SELFTEST on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
/* Host cross-check: syscalls stubbed; serial writes captured. */
static char host_out[8192];
static int host_out_n;
static i64 sc1(u64 n, u64 a) { (void)n; (void)a; return 0; }
static i64 sc2(u64 n, u64 a, u64 b) { (void)n; (void)a; (void)b; return 0; }
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 8000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; }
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
static int seq_eq(const char *a, const char *b) {
    for (int i = 0;; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
}
static int starts_with(const char *s, const char *pre) {
    for (int i = 0;; i++) { if (!pre[i]) return 1; if (s[i] != pre[i]) return 0; }
}
static int contains(const char *s, const char *sub) {
    int n = slen(s), m = slen(sub);
    if (!m) return 1;
    for (int i = 0; i + m <= n; i++) { int ok = 1; for (int j = 0; j < m; j++) if (s[i + j] != sub[j]) { ok = 0; break; } if (ok) return 1; }
    return 0;
}
static void puts1(const char *s) { sc3(1, 1, (u64)s, (u64)slen(s)); }
static void dec_u64(char *d, u64 v) {
    char t[24]; int tn = 0;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0; while (tn) d[n++] = t[--tn]; d[n] = 0;
}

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
static void two(char *d, u32 v) { d[0] = (char)('0' + (v / 10) % 10); d[1] = (char)('0' + v % 10); }
static void fmt_hms(char *d, int h, int mi, int s) {
    two(d + 0, (u32)h); d[2] = ':'; two(d + 3, (u32)mi); d[5] = ':'; two(d + 6, (u32)s); d[8] = 0;
}
static void fmt_ymd(char *d, i64 y, int mo, int dd) {
    char t[8]; int tn = 0; i64 v = y;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0; while (tn) d[n++] = t[--tn];
    d[n++] = '-'; two(d + n, (u32)mo); n += 2; d[n++] = '-'; two(d + n, (u32)dd); n += 2; d[n] = 0;
}
/* uptime display: ticks are 10 ms (sysinfo uptime = sched_ticks_count) */
static void fmt_dur(char *d, u64 ticks) {
    u64 secs = ticks / 100;
    fmt_hms(d, (int)(secs / 3600), (int)((secs % 3600) / 60), (int)(secs % 60));
}

/* ---- probe layer: real syscalls, injectable fake fs for self-test ---- */
struct fakefs {
    const char **class_names; int class_n; int class_fail;
    const char *cap; const char *status; const char *ac; /* NULL = file missing */
    u64 uptime_ticks; u32 rtc[6];
};
static const struct fakefs *inject_fs; /* set only by selftest() */

static int fake_getdents(const char *path, int idx, char *out) {
    if (!inject_fs) return -2; /* not injected: fall through to real */
    if (inject_fs->class_fail) return -1;
    if (!seq_eq(path, "/sys/class")) return -1;
    if (idx < 0 || idx >= inject_fs->class_n) return -1;
    int i = 0;
    while (inject_fs->class_names[idx][i] && i < 63) { out[i] = inject_fs->class_names[idx][i]; i++; }
    out[i] = 0;
    for (int k = i + 1; k < 80; k++) out[k] = 0;
    return 0;
}
static int fake_open_read(const char *path, char *buf, int cap) {
    if (!inject_fs) return -2;
    const char *v = 0;
    if (seq_eq(path, "/sys/class/power_supply/BAT0/capacity")) v = inject_fs->cap;
    else if (seq_eq(path, "/sys/class/power_supply/BAT0/status")) v = inject_fs->status;
    else if (seq_eq(path, "/sys/class/power_supply/AC/online")) v = inject_fs->ac;
    if (!v) return -1;
    int n = 0; while (v[n] && n < cap - 1) { buf[n] = v[n]; n++; }
    buf[n] = 0; return n;
}
static int sys_getdents(const char *path, int idx, char *out) {
    int f = fake_getdents(path, idx, out);
    if (f != -2) return f;
#ifdef HOST_TEST
    return -1;
#else
    return (int)sc3(23, (u64)idx, (u64)path, (u64)out);
#endif
}
static int sys_open_read(const char *path, char *buf, int cap) {
    int f = fake_open_read(path, buf, cap);
    if (f != -2) return f;
#ifdef HOST_TEST
    return -1;
#else
    int fd = (int)sc2(4, (u64)path, 0); /* open(path, O_RDONLY) */
    if (fd < 0) return -1;
    int n = (int)sc3(5, (u64)fd, (u64)buf, (u64)cap);
    sc1(6, (u64)fd);
    if (n < 0) return -1;
    if (n < cap) buf[n] = 0; else buf[cap - 1] = 0;
    return n;
#endif
}
static void sys_sysinfo(u64 *o) {
#ifdef HOST_TEST
    o[0] = 0; o[1] = 0; o[2] = inject_fs ? inject_fs->uptime_ticks : 0; o[3] = 0;
#else
    if (inject_fs) { o[0] = 0; o[1] = 0; o[2] = inject_fs->uptime_ticks; o[3] = 0; return; }
    sc2(22, 0, (u64)o);
#endif
}
static void sys_rtc(u32 *t) {
#ifdef HOST_TEST
    if (inject_fs) { for (int i = 0; i < 6; i++) t[i] = inject_fs->rtc[i]; return; }
    for (int i = 0; i < 6; i++) t[i] = 0;
#else
    if (inject_fs) { for (int i = 0; i < 6; i++) t[i] = inject_fs->rtc[i]; return; }
    sc3(21, 0, (u64)t, 0);
#endif
}

/* capacity: strict 0..100; >100 clamps (driver quirk), <0 or non-numeric
   means unknown (-1) -- never fabricate a percentage from bad data. */
static int parse_pct(const char *s) {
    if (!s || !*s) return -1;
    int i = 0, neg = 0;
    if (s[0] == '-') { neg = 1; i = 1; }
    if (!s[i]) return -1;
    int v = 0;
    for (; s[i]; i++) {
        if (s[i] < '0' || s[i] > '9') {
            if (s[i] == '\n' || s[i] == ' ') break;
            return -1;
        }
        v = v * 10 + (s[i] - '0');
        if (v > 100000) return -1;
    }
    if (neg) return -1;
    if (v > 100) v = 100;
    return v;
}
static int map_status(const char *s) {
    if (starts_with(s, "Charging")) return 1;
    if (starts_with(s, "Discharging")) return 2;
    if (starts_with(s, "Full")) return 3;
    return 0;
}

/* ---- probed state ---- */
struct pwr {
    int class_ok; int has_ps;
    int bat; int pct; int st; /* st: 0 unknown 1 charging 2 discharging 3 full */
    int ac; /* -1 unknown 0 offline 1 online */
    u64 uptime_ticks;
    u32 boot_tm[6];
};
static struct pwr P;
static int probe_count;

static void probe_all(void) {
    char out[80]; char buf[32];
    P.class_ok = 0; P.has_ps = 0; P.bat = 0; P.pct = -1; P.st = 0; P.ac = -1;
    for (int i = 0; i < 16; i++) {
        if (sys_getdents("/sys/class", i, out) != 0) break;
        P.class_ok = 1;
        if (seq_eq(out, "power_supply")) P.has_ps = 1;
    }
    if (P.has_ps) {
        if (sys_open_read("/sys/class/power_supply/BAT0/capacity", buf, (int)sizeof(buf)) >= 0) {
            P.bat = 1; P.pct = parse_pct(buf);
        }
        if (sys_open_read("/sys/class/power_supply/BAT0/status", buf, (int)sizeof(buf)) >= 0) {
            P.bat = 1; P.st = map_status(buf);
        }
        if (sys_open_read("/sys/class/power_supply/AC/online", buf, (int)sizeof(buf)) >= 0) {
            P.ac = (buf[0] == '1') ? 1 : 0;
        }
    }
    u64 si[4]; sys_sysinfo(si); P.uptime_ticks = si[2];
    u32 tm[6]; sys_rtc(tm);
    i64 now_ep = epoch_from_tm(tm[0], (int)tm[1], (int)tm[2], (int)tm[3], (int)tm[4], (int)tm[5]);
    i64 boot_ep = now_ep - (i64)(P.uptime_ticks / 100);
    i64 y; int mo, d, h, mi, s;
    tm_from_epoch(boot_ep, &y, &mo, &d, &h, &mi, &s);
    P.boot_tm[0] = (u32)y; P.boot_tm[1] = (u32)mo; P.boot_tm[2] = (u32)d;
    P.boot_tm[3] = (u32)h; P.boot_tm[4] = (u32)mi; P.boot_tm[5] = (u32)s;
    probe_count++;
}

static void bat_line(char *b) {
    int n = 0; const char *p;
    if (!P.bat) { p = "电池节点 BAT0: 不存在"; while (*p) b[n++] = *p++; b[n] = 0; return; }
    p = "电池 BAT0: 存在 · 电量 "; while (*p) b[n++] = *p++;
    if (P.pct < 0) { p = "未知"; while (*p) b[n++] = *p++; }
    else { char t[8]; dec_u64(t, (u64)P.pct); int i = 0; while (t[i]) b[n++] = t[i++]; b[n++] = '%'; }
    if (P.st == 1) { p = " · 充电中"; while (*p) b[n++] = *p++; }
    else if (P.st == 2) { p = " · 放电中"; while (*p) b[n++] = *p++; }
    else if (P.st == 3) { p = " · 已充满"; while (*p) b[n++] = *p++; }
    b[n] = 0;
}
static void state_line(char *b) {
    int n = 0; const char *p = "PWR-STATE battery=";
    while (*p) b[n++] = *p++;
    if (P.bat) {
        p = "present("; while (*p) b[n++] = *p++;
        if (P.pct < 0) { p = "?"; while (*p) b[n++] = *p++; }
        else { char t[8]; dec_u64(t, (u64)P.pct); int i = 0; while (t[i]) b[n++] = t[i++]; }
        b[n++] = ')';
    } else { p = "absent"; while (*p) b[n++] = *p++; }
    p = " ac="; while (*p) b[n++] = *p++;
    p = P.ac == 1 ? "online" : (P.ac == 0 ? "offline" : "unknown");
    while (*p) b[n++] = *p++;
    p = " watts=nodata uptime="; while (*p) b[n++] = *p++;
    { char t[24]; dec_u64(t, P.uptime_ticks / 100); int i = 0; while (t[i]) b[n++] = t[i++]; }
    b[n++] = '\n'; b[n] = 0;
}

/* ---- actions ---- */
#define A_REFRESH 1
static int want_close;
static void do_action(int kind, int param) {
    (void)param;
    if (kind == A_REFRESH) {
        probe_all();
        char b[160]; state_line(b);
        puts1(b);
        char r[32]; int n = 0; const char *p = "PWR-REFRESH n=";
        while (*p) r[n++] = *p++;
        dec_u64(r + n, (u64)probe_count); while (r[n]) n++;
        r[n++] = '\n'; r[n] = 0;
        puts1(r);
    }
}

/* ---- GUI (clock2 pattern: canvas fill_rect + text2) ---- */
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
#define WH 424
static u32 band[WW * 16];
static int gwin;
static void fill_rect(int x, int y, int w, int h, u32 color) {
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(gwin, x, y + yy, w, bh, band);
    }
}
/* UTF-8 aware width: CJK glyphs are ~1em wide, Latin ~0.6em */
static int text_w(const char *s, int size) {
    int w = 0;
    for (int i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) w += size * 3 / 5 + 1;
        else if ((c & 0xC0) != 0x80) w += size;
    }
    return w;
}
static void text_c(int x, int y, int w, int size, u32 color, const char *s) {
    int tw = text_w(s, size);
    text2(gwin, x + (w - tw) / 2, y, size, color, s);
}

#define COL_BG 0x1a222c
#define COL_PANEL 0x2b3644
#define COL_GREEN 0x1f7a4d
#define COL_AMBER 0x8a6d1f
#define COL_TXT 0xffffff
#define COL_DIM 0x9fb6c2

static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, COL_BG);
    /* battery banner: amber when absent, green when present */
    fill_rect(8, 56, WW - 16, 44, P.bat ? COL_GREEN : COL_AMBER);
    /* footer refresh button */
    fill_rect(368, 378, 96, 32, COL_PANEL);
}
static void draw_text(void) {
    char b[200];
    text2(gwin, 8, 8, 24, COL_TXT, "电源统计");
    text2(gwin, 8, 38, 14, COL_DIM, "Power Statistics - real sources only");
    if (P.bat) {
        int n = 0; const char *p = "电池 ";
        while (*p) b[n++] = *p++;
        if (P.pct < 0) { p = "电量未知"; while (*p) b[n++] = *p++; }
        else { char t[8]; dec_u64(t, (u64)P.pct); int i = 0; while (t[i]) b[n++] = t[i++]; b[n++] = '%'; }
        if (P.st == 1) { p = " · 充电中"; while (*p) b[n++] = *p++; }
        else if (P.st == 2) { p = " · 放电中"; while (*p) b[n++] = *p++; }
        else if (P.st == 3) { p = " · 已充满"; while (*p) b[n++] = *p++; }
        b[n] = 0;
        text_c(8, 68, WW - 16, 20, COL_TXT, b);
    } else {
        text_c(8, 68, WW - 16, 20, COL_TXT, "无电池设备");
    }
    /* probe results */
    text2(gwin, 8, 110, 16, COL_DIM, "检测结果");
    {
        int n = 0; const char *p = "电源设备目录 /sys/class/power_supply: ";
        while (*p) b[n++] = *p++;
        p = !P.class_ok ? "无法枚举" : (P.has_ps ? "存在" : "不存在");
        while (*p) b[n++] = *p++;
        b[n] = 0;
        text2(gwin, 16, 130, 16, COL_TXT, b);
    }
    bat_line(b);
    text2(gwin, 16, 150, 16, COL_TXT, b);
    {
        int n = 0; const char *p = "交流适配器: ";
        while (*p) b[n++] = *p++;
        p = P.ac == 1 ? "在线" : (P.ac == 0 ? "离线" : "无法检测");
        while (*p) b[n++] = *p++;
        b[n] = 0;
        text2(gwin, 16, 170, 16, COL_TXT, b);
    }
    text2(gwin, 16, 190, 16, COL_TXT, "内核接口: sysinfo 无电源字段");
    /* power-on session: real uptime-derived numbers */
    text2(gwin, 8, 218, 16, COL_DIM, "本次通电");
    {
        char d[16];
        fmt_ymd(d, P.boot_tm[0], (int)P.boot_tm[1], (int)P.boot_tm[2]);
        int n = 0; const char *p = "开机于 ";
        while (*p) b[n++] = *p++;
        int i = 0; while (d[i]) b[n++] = d[i++];
        b[n++] = ' ';
        fmt_hms(b + n, (int)P.boot_tm[3], (int)P.boot_tm[4], (int)P.boot_tm[5]); n += 8;
        b[n] = 0;
        text2(gwin, 16, 238, 16, COL_TXT, b);
    }
    {
        char d[16]; fmt_dur(d, P.uptime_ticks);
        int n = 0; const char *p = "已运行 ";
        while (*p) b[n++] = *p++;
        int i = 0; while (d[i]) b[n++] = d[i++];
        b[n] = 0;
        text2(gwin, 16, 258, 16, COL_TXT, b);
    }
    /* power draw: no source -> no numbers, ever */
    text2(gwin, 8, 286, 16, COL_DIM, "功耗");
    text2(gwin, 16, 306, 16, COL_TXT, "功率: 无数据   电压: 无数据   电流: 无数据");
    /* history: no sampling source -> no curve */
    text2(gwin, 8, 334, 16, COL_DIM, "历史");
    text2(gwin, 16, 354, 16, COL_TXT, "无采样源，暂无历史数据");
    /* footer */
    text_c(368, 386, 96, 16, COL_TXT, "刷新");
    text2(gwin, 8, 386, 14, COL_DIM, "R 刷新 · 关机: 桌面菜单或终端 poweroff");
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- hit testing ---- */
static int hit(int mx, int my, int *kind, int *param) {
    if (mx >= 368 && mx < 464 && my >= 378 && my < 410) { *kind = A_REFRESH; *param = 0; return 1; }
    return 0;
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_R 18
#define KC_ESC 38
static void on_key(u32 code, u32 mods) {
    (void)mods;
    if (code == KC_R) { do_action(A_REFRESH, 0); return; }
    if (code == KC_ESC) { want_close = 1; return; }
}

/* ---- self-test: drives probe_all / do_action exactly like input ---- */
static int st_total, st_pass;
static void st_fail(const char *name) {
    char b[64]; int n = 0;
    const char *p = "PWR-SELFTEST FAIL "; while (*p) b[n++] = *p++;
    while (*name) b[n++] = *name++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void st_ok(const char *name, int cond) {
    st_total++;
    if (cond) st_pass++;
    else st_fail(name);
}
static void selftest(void) {
    st_total = 0; st_pass = 0;
    char b[200];
    /* formatting */
    fmt_hms(b, 0, 0, 0); st_ok("fmt-hms-zero", seq_eq(b, "00:00:00"));
    fmt_hms(b, 1, 1, 1); st_ok("fmt-hms-3661", seq_eq(b, "01:01:01"));
    fmt_hms(b, 23, 59, 59); st_ok("fmt-hms-86399", seq_eq(b, "23:59:59"));
    fmt_hms(b, 25, 1, 1); st_ok("fmt-hms-90061", seq_eq(b, "25:01:01"));
    fmt_hms(b, 99, 59, 59); st_ok("fmt-hms-359999", seq_eq(b, "99:59:59"));
    fmt_dur(b, 100); st_ok("dur-ticks-100", seq_eq(b, "00:00:01"));
    fmt_dur(b, 0); st_ok("dur-ticks-0", seq_eq(b, "00:00:00"));
    /* epoch round-trip + boot-time math (RTC local, UTC+8 per B-2) */
    {
        i64 y; int mo, d, h, mi, s;
        i64 e = epoch_from_tm(2024, 2, 29, 23, 59, 58);
        tm_from_epoch(e, &y, &mo, &d, &h, &mi, &s);
        st_ok("epoch-rt", y == 2024 && mo == 2 && d == 29 && h == 23 && mi == 59 && s == 58);
    }
    {
        static const char *cls0[] = { "net", "block" };
        static struct fakefs f0 = { cls0, 2, 0, 0, 0, 0, 3600, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &f0; probe_all();
        st_ok("boot-same-day", P.boot_tm[0] == 2026 && P.boot_tm[1] == 12 && P.boot_tm[2] == 6 &&
                               P.boot_tm[3] == 11 && P.boot_tm[4] == 59 && P.boot_tm[5] == 24);
        static struct fakefs f1 = { cls0, 2, 0, 0, 0, 0, 3600, { 2026, 12, 6, 0, 0, 30 } };
        inject_fs = &f1; probe_all();
        st_ok("boot-day-cross", P.boot_tm[0] == 2026 && P.boot_tm[1] == 12 && P.boot_tm[2] == 5 &&
                                P.boot_tm[3] == 23 && P.boot_tm[4] == 59 && P.boot_tm[5] == 54);
    }
    /* probe logic against injected fake sysfs */
    {
        static const char *cls0[] = { "net", "block" };
        static struct fakefs fe = { cls0, 2, 0, 0, 0, 0, 100, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &fe; probe_all();
        st_ok("probe-empty", P.class_ok == 1 && P.has_ps == 0 && P.bat == 0 && P.ac == -1);
        static struct fakefs ff = { cls0, 2, 1, 0, 0, 0, 100, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &ff; probe_all();
        st_ok("probe-class-fail", P.class_ok == 0 && P.bat == 0);
        static const char *cls1[] = { "net", "block", "power_supply" };
        static struct fakefs fp = { cls1, 3, 0, "78\n", "Discharging\n", "0\n", 100, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &fp; probe_all();
        st_ok("probe-present", P.bat == 1 && P.pct == 78 && P.st == 2 && P.ac == 0);
        static struct fakefs fa = { cls1, 3, 0, "55\n", "Charging\n", "1\n", 100, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &fa; probe_all();
        st_ok("probe-ac-online", P.ac == 1 && P.st == 1);
        static struct fakefs fc = { cls1, 3, 0, "150\n", "Full\n", "1\n", 100, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &fc; probe_all();
        st_ok("probe-cap-clamp", P.pct == 100 && P.st == 3);
        static struct fakefs fb = { cls1, 3, 0, "abc\n", "Discharging\n", "0\n", 100, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &fb; probe_all();
        st_ok("probe-cap-bad", P.bat == 1 && P.pct == -1);
        static struct fakefs fn = { cls1, 3, 0, "-5\n", "Discharging\n", "0\n", 100, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &fn; probe_all();
        st_ok("probe-cap-neg", P.pct == -1);
        static struct fakefs fw = { cls1, 3, 0, "40\n", "Foo\n", "0\n", 100, { 2026, 12, 6, 12, 0, 0 } };
        inject_fs = &fw; probe_all();
        st_ok("probe-status-weird", P.st == 0 && P.pct == 40);
        /* display strings: absent case must carry no invented number */
        inject_fs = &fe; probe_all();
        bat_line(b);
        st_ok("bat-line-absent", seq_eq(b, "电池节点 BAT0: 不存在"));
        inject_fs = &fp; probe_all();
        bat_line(b);
        st_ok("bat-line-pct", contains(b, "78%"));
        inject_fs = &fe; probe_all();
        state_line(b);
        st_ok("state-line-absent", contains(b, "battery=absent") && contains(b, "watts=nodata"));
        /* refresh action re-probes through the real path */
        {
            static struct fakefs fr = { cls0, 2, 0, 0, 0, 0, 100, { 2026, 12, 6, 12, 0, 0 } };
            inject_fs = &fr; probe_all();
            int c0 = probe_count;
            fr.uptime_ticks = 250;
            do_action(A_REFRESH, 0);
            st_ok("refresh-action", probe_count == c0 + 1 && P.uptime_ticks == 250);
        }
    }
    inject_fs = 0;
    probe_all(); /* restore real probed state for the window */
    /* summary line, one write */
    char s[48]; int n = 0;
    const char *pre = "PWR-SELFTEST ";
    while (*pre) s[n++] = *pre++;
    const char *p2 = (st_pass == st_total) ? "PASS " : "FAIL ";
    while (*p2) s[n++] = *p2++;
    dec_u64(s + n, (u64)st_pass); while (s[n]) n++;
    s[n++] = '/';
    dec_u64(s + n, (u64)st_total); while (s[n]) n++;
    s[n++] = '\n'; s[n] = 0;
    puts1(s);
}

#ifndef HOST_TEST
void _start(void) {
    puts1("PWR start\n");
    selftest();
    /* probe report lines (real syscalls now that inject_fs is clear) */
    {
        char b[160]; int n = 0; const char *p = "PWR-PROBE class-list ok=";
        while (*p) b[n++] = *p++;
        b[n++] = (char)('0' + P.class_ok);
        p = " power_supply="; while (*p) b[n++] = *p++;
        p = P.has_ps ? "present" : "absent"; while (*p) b[n++] = *p++;
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
        state_line(b);
        puts1(b);
    }
    int win = gui_open("PowerStat", 400, 100, WW, WH);
    if (win < 0) { puts1("PWR nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("PWR canvas fail\n");
    draw_all();
    puts1("PWR-OK window open\n");
    u32 ev[4];
    int last_secs = -1;
    for (;;) {
        int r = evwait(win, ev, 100); /* 1 s tick: uptime display */
        if (r < 0 || r == 5) break;
        int acted = 0;
        if (r == 4 && (ev[3] & 1)) {
            int kind, param;
            if (hit((int)ev[1], (int)ev[2], &kind, &param)) { do_action(kind, param); acted = 1; }
        } else if (r == 3 && ev[1] == 1) {
            on_key(ev[3], ev[2]);
            acted = 1;
        }
        if (want_close) break;
        /* Layered drawing (logs round): text2 draws straight to the
           framebuffer and is NOT part of the kernel canvas copy, so a
           canvas_show recomposite wipes every text pixel. Expose must
           repaint the text layer -- only the text layer: canvas_show
           triggers render_all which re-arms ev_expose, so a full
           redraw on expose loops forever (B-3/B-4 hazard). text2
           alone does not trigger render_all, so draw_text() on
           expose is safe. Repaint on own action or a new uptime
           second as before. */
        u64 si[4]; sys_sysinfo(si);
        int secs = (int)(si[2] / 100);
        if (acted || secs != last_secs) {
            last_secs = secs; P.uptime_ticks = si[2];
            draw_all();
        } else if (r == 1) {
            draw_text();
        }
    }
    gui_close(win);
    puts1("PWR closed\n");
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
