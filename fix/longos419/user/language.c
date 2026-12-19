/* language.c - C-6 语言支持：接 IME/字体/区域真设置。
 *
 * 侦察结论（均已从源码核实，见 results/language-report.md §1）：
 *  - 语言：树内无任何语言配置键；界面文案为硬编码中文；设置中心
 *    15 页无语言页。界面语言如实标「中文（固定，无切换设置）」。
 *  - 区域/时区：树内无时区键（/SYS.CFG 键只有 theme/seconds/bg/
 *    salt/pin/sigpol/dnd/mspeed/alock/vol/h24/user/dns）；RTC 即 UTC，
 *    任务栏直接显示 RTC；O35 CMOS 写回（src/rtc.c）只写 RTC 芯片，
 *    不设时区。时钟世界时钟用固定偏移（clock2.c）。故「时区」作为
 *    系统设置不存在；本应用的显示时区是本应用自有设置，存自有
 *    /LANGUAGE.CFG（tz_off=，默认 +8），只影响本应用自己的时间行。
 *  - 24 小时制：h24= 在 /SYS.CFG（桌面启动时读一次，缺失默认开）；
 *    设置中心「时间」页同款开关。本应用可改（改写时保留其余键，
 *    C-2 sigpol 同款口径），重启生效。注意：设置中心按内存态全量
 *    重写 /SYS.CFG，改后若在设置中心改任一设置，本应用的改动可能
 *    被覆盖（共享文件竞态，见报告边界）。
 *  - 键盘布局：唯一 US QWERTY（C-3 定案），只读展示。
 *  - 拼音 IME：仅编辑器内可用（src/editor.c O16，编辑器按
 *    Ctrl+Space 开关）；音节 403 / 候选字 6763（pinyin_dict.h，
 *    Unihan kMandarin 生成）/ 词组 519（phrases.h，O34 联想：
 *    ime_associate，提交单字后按数字选词组；候选 8 个/页）。
 *    无全局开关接口——用户态无法开关/配置它；桌面全局接通属
 *    D 类系统级输入法框架单独立项。设置中心「输入」页
 *    「词组联想未做」一行已过期（O34 已落地）。
 *  - 字体：6 字体实测覆盖见 user/language_data.h（生成器逐字复用
 *    gen_fontview_data.py 的双解析测量＋与 fontview_data.h 交叉
 *    核对）；默认界面字体 DejaVu Sans；Noto CJK SC 为文件加载
 *    （/FONT/NotoSansCJKsc-subset.ttf，运行时探测）；text2 只渲染
 *    默认字体、无字体选择接口（fontview 轮次定案），故字体区只读。
 * 分层绘制铁律从第一行代码起执行：fill_rect 进画布 -> canvas_show
 *  -> 全部 text2 在合成之后画；expose 只重画文字层、绝不调
 *  canvas_show。开机自检走真实处理路径，串口打印 LANG-SELFTEST。
 */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
static char host_out[16384];
static int host_out_n;
static u64 host_clock;
static i64 sc1(u64 n, u64 a) {
    (void)a;
    if (n == 56) { host_clock += 10; return (i64)host_clock; }
    return 0;
}
static i64 sc2(u64 n, u64 a, u64 b) {
    (void)a;
    if (n == 20) { /* uname: 5 x 32-byte strings */
        static const char *un[5] = {"Alex OS", "alexos", "6.9", "Alex OS 6.9 graphical", "x86_64"};
        char *o = (char *)b;
        for (int s = 0; s < 5; s++) {
            for (int k = 0; k < 32; k++) o[s * 32 + k] = 0;
            int k = 0; while (un[s][k] && k < 31) { o[s * 32 + k] = un[s][k]; k++; }
        }
        return 0;
    }
    if (n == 21) { /* time: 6 x u32 */
        u32 *o = (u32 *)b;
        o[0] = 2026; o[1] = 12; o[2] = 7; o[3] = 2; o[4] = 30; o[5] = 0;
        return 0;
    }
    if (n == 22) { /* sysinfo: 4 x u64 */
        u64 *o = (u64 *)b;
        o[0] = 8ULL << 30; o[1] = 6ULL << 30; o[2] = 12345; o[3] = 3;
        return 0;
    }
    if (n == 28) return (i64)((1ULL << 32) | 31u); /* api_query type 0 */
    (void)b;
    return 0;
}
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    (void)a; (void)c;
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 16000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; return 0; }
    if (n == 4) return -1; /* open: no files on host, like the guest synth paths */
    return 0;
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
static void mem_set(void *d, int v, u32 n) { u8 *p = (u8 *)d; for (u32 i = 0; i < n; i++) p[i] = (u8)v; }
static int seqn(const char *a, const char *b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }
static int seq(const char *a, const char *b) { int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static void scpy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int sdec(char *b, u64 v) { char t[20]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } int o = 0; while (n) b[o++] = t[--n]; b[o] = 0; return o; }
static int sdec_s(char *b, i64 v) {
    int o = 0;
    if (v < 0) { b[o++] = '-'; v = -v; }
    return o + sdec(b + o, (u64)v);
}
static void scat(char *d, int cap, const char *s) { int n = slen(d); int i = 0; while (s[i] && n + 1 < cap) d[n++] = s[i++]; d[n] = 0; }
static void scat_n(char *d, int cap, const char *s, int n) { int o = slen(d); int i = 0; while (i < n && s[i] && o + 1 < cap) d[o++] = s[i++]; d[o] = 0; }
static void two(char *b, u32 v) { b[0] = (char)('0' + (v / 10) % 10); b[1] = (char)('0' + v % 10); b[2] = 0; }
/* keycode.h enum values (user code carries no kernel headers) */
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_UP 69
#define KC_DOWN 68

#include "language_data.h"

/* ---- runtime queries (native syscalls) ---- */
static char g_uname[160];   /* 5 x 32 */
static u32 g_time[6];       /* y, mo, d, h, mi, s (RTC = UTC) */
static u64 g_sysinfo[4];    /* total, free, uptime ticks, procs */
static u64 g_api;           /* (level << 32) | feature bits */
static int sys_uname(void) { return (int)sc2(20, 0, (u64)g_uname); }
static int sys_time(void) { return (int)sc2(21, 0, (u64)g_time); }
static int sys_sysinfo(void) { return (int)sc2(22, 0, (u64)g_sysinfo); }
static int sys_api(void) { g_api = (u64)sc2(28, 0, 0); return 0; }
static u64 sys_clock_ms(void) { return (u64)sc1(56, 0); }

/* ---- file I/O (native syscalls; open takes path in rdx, flags in rsi) ---- */
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_open_w(const char *path) { return (int)sc3(4, 0, (u64)path, 0x241); } /* O_WRONLY|O_CREAT|O_TRUNC */
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_write(int fd, const u8 *buf, int len) { return (int)sc3(1, (u64)fd, (u64)buf, (u64)len); }
static void file_close(int fd) { sc1(6, (u64)fd); }
static int read_file_all(const char *path, char *buf, int cap) {
    int fd = file_open_ro(path);
    if (fd < 0) return -1;
    int n = file_read(fd, (u8 *)buf, cap);
    file_close(fd);
    if (n < 0) return -1;
    return n;
}
static int write_file_all(const char *path, const char *buf, int len) {
    int fd = file_open_w(path);
    if (fd < 0) return -1;
    int off = 0;
    while (off < len) {
        int w = file_write(fd, (const u8 *)buf + off, len - off);
        if (w <= 0) { file_close(fd); return -2; }
        off += w;
    }
    file_close(fd);
    return len;
}

/* ---- civil date math (Hinnant algorithm, clock2.c 同款) ---- */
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

/* ---- /LANGUAGE.CFG: tz_off=N (own file; default +8) ---- */
#define TZ_MIN (-12)
#define TZ_MAX 14
#define TZ_DEFAULT 8
static int tz_clamp(int v) { if (v < TZ_MIN) return TZ_MIN; if (v > TZ_MAX) return TZ_MAX; return v; }
/* Parse tz_off= from text; returns value, or TZ_DEFAULT when absent/garbage.
 * *found = 1 when a well-formed tz_off= line was present (even if clamped). */
static int langcfg_parse_tz(const char *in, int inlen, int *found) {
    const char *key = "tz_off=";
    int kl = slen(key);
    const char *p = in; const char *end = in + inlen;
    *found = 0;
    while (p < end) {
        const char *eol = p; while (eol < end && *eol != '\n') eol++;
        int ll = (int)(eol - p);
        if (ll > kl && seqn(p, key, kl)) {
            const char *v = p + kl;
            int i = 0, neg = 0, val = 0, dig = 0;
            if (v[i] == '+' || v[i] == '-') { neg = (v[i] == '-'); i++; }
            while (v + i < eol && v[i] >= '0' && v[i] <= '9') { val = val * 10 + (v[i] - '0'); dig++; i++; }
            if (!dig) return TZ_DEFAULT;
            if (v + i < eol && v[i] != '\r' && v[i] != ' ' && v[i] != '\t') return TZ_DEFAULT;
            *found = 1;
            return tz_clamp(neg ? -val : val);
        }
        p = (eol < end) ? eol + 1 : eol;
    }
    return TZ_DEFAULT;
}
static int langcfg_build(int tz, char *out, int cap) {
    int o = 0;
    const char *k = "tz_off=";
    for (int i = 0; k[i]; i++) { if (o + 1 >= cap) return -1; out[o++] = k[i]; }
    if (tz > 0) { if (o + 1 >= cap) return -1; out[o++] = '+'; }
    char nb[8];
    int n = sdec_s(nb, (i64)tz);
    for (int i = 0; i < n; i++) { if (o + 1 >= cap) return -1; out[o++] = nb[i]; }
    if (o + 1 >= cap) return -1; out[o++] = '\n';
    out[o] = 0;
    return o;
}

/* ---- /SYS.CFG key edit (software.c syscfg_set_sigpol 泛化) ----
 * Replace existing "key=N" line or append it; other lines preserved
 * byte-for-byte. Returns new length or -1. */
static int syscfg_set_key(const char *in, int inlen, const char *key, int val, char *out, int cap) {
    int kl = slen(key);
    int o = 0; int done = 0;
    const char *p = in; const char *end = in + inlen;
    while (p < end) {
        const char *eol = p; while (eol < end && *eol != '\n') eol++;
        int ll = (int)(eol - p);
        if (ll > kl && seqn(p, key, kl) && p[kl] == '=' && (p[kl + 1] == '0' || p[kl + 1] == '1')) {
            char rep[32]; int rl = 0;
            for (int i = 0; i < kl; i++) rep[rl++] = key[i];
            rep[rl++] = '='; rep[rl++] = val ? '1' : '0'; rep[rl] = 0;
            if (o + rl + 1 >= cap) return -1;
            for (int i = 0; i < rl; i++) out[o++] = rep[i];
            if (ll > kl + 1 && p[kl + 2] == '\r') { if (o + 1 >= cap) return -1; out[o++] = '\r'; }
            done = 1;
        } else {
            if (o + ll + 1 >= cap) return -1;
            for (int i = 0; i < ll; i++) out[o++] = p[i];
        }
        if (eol < end) { if (o + 1 >= cap) return -1; out[o++] = '\n'; p = eol + 1; }
        else p = eol;
    }
    if (!done) {
        if (o > 0 && out[o - 1] != '\n') { if (o + 1 >= cap) return -1; out[o++] = '\n'; }
        char rep[32]; int rl = 0;
        for (int i = 0; i < kl; i++) rep[rl++] = key[i];
        rep[rl++] = '='; rep[rl++] = val ? '1' : '0'; rep[rl++] = '\n'; rep[rl] = 0;
        if (o + rl >= cap) return -1;
        for (int i = 0; i < rl; i++) out[o++] = rep[i];
    }
    out[o] = 0; return o;
}
/* Read key= (0/1) from /SYS.CFG text; -1 when absent/other value. */
static int syscfg_get_key(const char *in, int inlen, const char *key) {
    int kl = slen(key);
    const char *p = in; const char *end = in + inlen;
    while (p < end) {
        const char *eol = p; while (eol < end && *eol != '\n') eol++;
        if ((int)(eol - p) >= kl + 2 && seqn(p, key, kl) && p[kl] == '=' && (p[kl + 1] == '0' || p[kl + 1] == '1'))
            return p[kl + 1] - '0';
        p = (eol < end) ? eol + 1 : eol;
    }
    return -1;
}

/* ---- self-test (host + guest same path, real processing) ---- */
static int font_row_at(int x, int y);
static int select_font(int idx);
static void build_detail_line(char *b, int cap);
static int st_n, st_pass;
/* estimated pixel width of a text2 line at size 13 (Latin ~7 px,
 * CJK ~13 px); used by the self-test to catch lines that would be
 * clipped at the 612 px content edge. */
static int text_width_est(const char *s) {
    int w = 0;
    for (int i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) w += 7;
        else if ((c & 0xC0) == 0xC0) w += 13; /* UTF-8 lead byte: one glyph */
        /* continuation bytes add nothing */
    }
    return w;
}

static void st_check(int ok, const char *name) {
    st_n++;
    if (ok) st_pass++;
    else {
        char b[96]; b[0] = 0;
        scat(b, sizeof b, "LANG-SELFTEST-FAIL ");
        scat(b, sizeof b, name);
        scat(b, sizeof b, "\n");
        puts1(b);
    }
}
static void selftest(void) {
    st_n = 0; st_pass = 0;
    /* runtime: uname / RTC / sysinfo / api / clock */
    st_check(sys_uname() == 0, "rt-uname-rc");
    st_check(seq(g_uname, "Alex OS"), "rt-sysname");
    st_check(seq(g_uname + 32, "alexos"), "rt-host");
    st_check(seq(g_uname + 64, "6.9"), "rt-release");
    st_check(seq(g_uname + 128, "x86_64"), "rt-machine");
    st_check(sys_time() == 0, "rt-time-rc");
    st_check(g_time[0] >= 2026 && g_time[0] <= 2030, "rt-year");
    st_check(g_time[1] >= 1 && g_time[1] <= 12, "rt-month");
    st_check(sys_sysinfo() == 0, "rt-sysinfo-rc");
    st_check(g_sysinfo[0] > 0, "rt-mem-total");
    st_check(g_sysinfo[1] <= g_sysinfo[0], "rt-mem-free");
    st_check(g_sysinfo[3] >= 1, "rt-procs");
    sys_api();
    st_check((g_api >> 32) == 1, "rt-api-level");
    st_check(((u32)g_api & 0x1F) == 0x1F, "rt-api-bits");
    {
        u64 t0 = sys_clock_ms();
        u64 t1 = sys_clock_ms();
        st_check(t1 >= t0, "rt-clock-mono");
    }
    /* civil date math: known vectors */
    {
        i64 y; int mo, d, h, mi, s;
        tm_from_epoch(0, &y, &mo, &d, &h, &mi, &s);
        st_check(y == 1970 && mo == 1 && d == 1 && h == 0 && mi == 0 && s == 0, "cv-epoch0");
        tm_from_epoch(86400, &y, &mo, &d, &h, &mi, &s);
        st_check(y == 1970 && mo == 1 && d == 2 && h == 0, "cv-epoch86400");
        /* clock2 vector: 2026-12-06 12:00 UTC+8 -> UTC 04:00 */
        tm_from_epoch(epoch_from_tm(2026, 12, 6, 12, 0, 0) - 8 * 3600, &y, &mo, &d, &h, &mi, &s);
        st_check(y == 2026 && mo == 12 && d == 6 && h == 4 && mi == 0, "cv-tzminus8");
        /* date rollover back: 2026-12-06 00:30 - 1h -> 2026-12-05 23:30 */
        tm_from_epoch(epoch_from_tm(2026, 12, 6, 0, 30, 0) - 3600, &y, &mo, &d, &h, &mi, &s);
        st_check(y == 2026 && mo == 12 && d == 5 && h == 23 && mi == 30, "cv-roll-back");
        /* year rollover: 2026-12-31 23:00 + 2h -> 2027-01-01 01:00 */
        tm_from_epoch(epoch_from_tm(2026, 12, 31, 23, 0, 0) + 2 * 3600, &y, &mo, &d, &h, &mi, &s);
        st_check(y == 2027 && mo == 1 && d == 1 && h == 1, "cv-roll-year");
        /* leap day round-trip */
        tm_from_epoch(epoch_from_tm(2024, 2, 29, 10, 20, 30), &y, &mo, &d, &h, &mi, &s);
        st_check(y == 2024 && mo == 2 && d == 29 && h == 10 && mi == 20 && s == 30, "cv-leap");
        /* round-trip: 2030-06-15 23:59:58 */
        tm_from_epoch(epoch_from_tm(2030, 6, 15, 23, 59, 58), &y, &mo, &d, &h, &mi, &s);
        st_check(y == 2030 && mo == 6 && d == 15 && h == 23 && mi == 59 && s == 58, "cv-roundtrip");
        st_check(days_from_civil(2026, 12, 6) == days_from_civil(2026, 12, 7) - 1, "cv-days-step");
        st_check(tz_clamp(15) == TZ_MAX, "cv-clamp-hi");
        st_check(tz_clamp(-13) == TZ_MIN, "cv-clamp-lo");
    }
    /* tz_off parse */
    {
        int f = 0;
        st_check(langcfg_parse_tz("tz_off=+8\n", 9, &f) == 8 && f, "tz-plus8");
        st_check(langcfg_parse_tz("tz_off=-5\n", 9, &f) == -5 && f, "tz-minus5");
        st_check(langcfg_parse_tz("tz_off=0\n", 8, &f) == 0 && f, "tz-zero");
        st_check(langcfg_parse_tz("tz_off=+15\n", 10, &f) == TZ_MAX && f, "tz-clamp15");
        st_check(langcfg_parse_tz("tz_off=-13\n", 10, &f) == TZ_MIN && f, "tz-clamp-13");
        st_check(langcfg_parse_tz("theme=1\n", 8, &f) == TZ_DEFAULT && !f, "tz-absent");
        st_check(langcfg_parse_tz("tz_off=\n", 7, &f) == TZ_DEFAULT && !f, "tz-empty");
        st_check(langcfg_parse_tz("tz_off=abc\n", 10, &f) == TZ_DEFAULT && !f, "tz-garbage");
        st_check(langcfg_parse_tz("tz_off=+8x\n", 10, &f) == TZ_DEFAULT && !f, "tz-trailing");
        st_check(langcfg_parse_tz("foo=1\ntz_off=-3\r\n", 17, &f) == -3 && f, "tz-crlf");
    }
    /* langcfg build/parse round-trip */
    {
        char b[32]; int f = 0;
        st_check(langcfg_build(8, b, sizeof b) > 0 && seq(b, "tz_off=+8\n"), "cfg-build8");
        st_check(langcfg_parse_tz(b, slen(b), &f) == 8 && f, "cfg-rt8");
        st_check(langcfg_build(-5, b, sizeof b) > 0 && seq(b, "tz_off=-5\n"), "cfg-build-5");
        st_check(langcfg_parse_tz(b, slen(b), &f) == -5 && f, "cfg-rt-5");
        st_check(langcfg_build(0, b, sizeof b) > 0 && seq(b, "tz_off=0\n"), "cfg-build0");
    }
    /* /SYS.CFG key edit (software.c vectors, generalized) */
    {
        char out[256];
        st_check(syscfg_set_key("theme=1\nh24=1\n", 14, "h24", 0, out, sizeof out) > 0 && seq(out, "theme=1\nh24=0\n"), "sys-replace");
        st_check(syscfg_set_key("theme=1\n", 8, "h24", 1, out, sizeof out) > 0 && seq(out, "theme=1\nh24=1\n"), "sys-append");
        st_check(syscfg_set_key("h24=1\r\n", 7, "h24", 0, out, sizeof out) > 0 && seq(out, "h24=0\r\n"), "sys-crlf");
        st_check(syscfg_set_key("theme=1", 7, "h24", 1, out, sizeof out) > 0 && seq(out, "theme=1\nh24=1\n"), "sys-noeol");
        st_check(syscfg_get_key("theme=1\nh24=0\n", 14, "h24") == 0, "sys-get0");
        st_check(syscfg_get_key("theme=1\n", 8, "h24") == -1, "sys-getabsent");
        st_check(syscfg_get_key("h24x=1\nh24=1\n", 13, "h24") == 1, "sys-getprefix");
    }
    /* font table (measured; block sums never exceed glyphs) */
    {
        int ok = 1;
        for (int i = 0; i < LANG_NFONTS; i++) {
            int sum = 0;
            for (int b = 0; b < LANG_NBLOCKS; b++) {
                if (lang_fonts[i].blocks[b] > lang_block_denom[b]) ok = 0;
                sum += lang_fonts[i].blocks[b];
            }
            if (lang_fonts[i].nglyphs <= 0 || sum > lang_fonts[i].nglyphs) ok = 0;
            for (int j = 0; j < i; j++) if (seq(lang_fonts[i].name, lang_fonts[j].name)) ok = 0;
        }
        st_check(ok, "ft-table-shape");
        st_check(LANG_NFONTS == 6, "ft-six");
        st_check(seq(lang_fonts[0].name, "DejaVu Sans"), "ft-default-name");
        st_check(lang_fonts[0].nglyphs == 641 && lang_fonts[0].blocks[0] == 95, "ft-sans-641");
        st_check(lang_fonts[3].nglyphs == 6908 && lang_fonts[3].blocks[5] == 6763, "ft-noto-6908");
        st_check(lang_fonts[5].nglyphs == 6896 && lang_fonts[5].blocks[5] == 6763, "ft-cjkbitmap");
        st_check(lang_fonts[4].nglyphs == 95 && lang_fonts[4].blocks[0] == 95, "ft-terminus");
        st_check(lang_block_denom[5] == 6763 && lang_block_denom[0] == 95, "ft-denoms");
        /* detail line fits the window for every font: < 119 bytes
         * (text2 cap) and < 612 px estimated width (the estimator is
         * conservative: Latin counts 7 px vs ~6.5 actual, and the "·"
         * separator counts as CJK width, so 612 est is safely inside
         * the 612 px content edge). */
        {
            char db[160];
            for (int i = 0; i < LANG_NFONTS; i++) {
                select_font(i);
                build_detail_line(db, sizeof db);
                char nm[16]; nm[0] = 0;
                scat(nm, sizeof nm, "ft-detail-");
                char nb[4]; int n = sdec(nb, (u64)i); scat_n(nm, sizeof nm, nb, n);
                st_check(slen(db) < 119 && text_width_est(db) < 612, nm);
            }
            select_font(0);
        }
    }
    /* IME constants off the real sources */
    st_check(LANG_PY_NSYL == 403, "ime-syllables");
    st_check(LANG_PY_NCAND == 6763, "ime-candidates");
    st_check(LANG_PH_N == 519, "ime-phrases");
    /* geometry: section rects in bounds, no overlap, hit tests */
    {
        /* rects: x,y,w,h - tz buttons, h24 button, 6 font rows, detail, footer */
        int rx[11] = {280, 314, 280, 14, 14, 14, 330, 330, 330, 14, 14};
        int ry[11] = {120, 120, 156, 332, 350, 368, 332, 350, 368, 392, 416};
        int rw[11] = {28, 28, 80, 300, 300, 300, 296, 296, 296, 612, 612};
        int rh[11] = {20, 20, 20, 16, 16, 16, 16, 16, 16, 16, 40};
        int ok = 1;
        for (int i = 0; i < 11; i++) {
            if (rx[i] < 0 || ry[i] < 0 || rx[i] + rw[i] > 640 || ry[i] + rh[i] > 480) ok = 0;
            for (int j = i + 1; j < 11; j++) {
                if (rx[i] < rx[j] + rw[j] && rx[j] < rx[i] + rw[i] &&
                    ry[i] < ry[j] + rh[j] && ry[j] < ry[i] + rh[i]) ok = 0;
            }
        }
        st_check(ok, "geo-bounds");
        /* font row hit: (14,332) -> row 0, (330,350) -> row 4, (100,470) -> none */
        st_check(font_row_at(14, 332) == 0, "geo-hit0");
        st_check(font_row_at(330, 350) == 4, "geo-hit4");
        st_check(font_row_at(100, 470) == -1, "geo-hitnone");
        st_check(font_row_at(640, 332) == -1, "geo-hitoutside");
    }
    /* selection clamp */
    st_check(select_font(-1) == 0 && select_font(6) == 5, "sel-clamp");
    st_check(select_font(3) == 3, "sel-3");
    select_font(0); /* self-test must not leak selection state into the UI */
    {
        char b[256]; b[0] = 0;
        scat(b, sizeof b, "LANG-SELFTEST PASS ");
        char nb[8]; int n = sdec(nb, (u64)st_pass); scat_n(b, sizeof b, nb, n);
        scat(b, sizeof b, "/");
        n = sdec(nb, (u64)st_n); scat_n(b, sizeof b, nb, n);
        scat(b, sizeof b, "\n");
        puts1(b);
    }
}

/* ---- state (explicitly initialized; never trust .bss) ---- */
static int g_tz_off;
static int g_h24;          /* -1 absent (desktop default on), else 0/1 */
static int g_font_sel;
static int g_noto_present; /* -1 unknown, 0 absent, 1 present */
static int g_last_sec;
static int g_opened;
static char g_status[160];
static char g_prev_rtc[80];
static char g_prev_tz[80];
static char g_prev_disp[80];
static char g_prev_h24[80];
static char g_prev_detail[160];
static char g_prev_status[160];
static char g_prev_row[6][96];

/* font row geometry: left col rows 0-2, right col rows 3-5 */
static int font_row_at(int x, int y) {
    int rows_y[3] = {332, 350, 368};
    for (int r = 0; r < 3; r++) {
        if (y >= rows_y[r] && y < rows_y[r] + 16) {
            if (x >= 14 && x < 314) return r;
            if (x >= 330 && x < 626) return r + 3;
        }
    }
    return -1;
}
static int select_font(int idx) {
    if (idx < 0) idx = 0;
    if (idx >= LANG_NFONTS) idx = LANG_NFONTS - 1;
    g_font_sel = idx;
    return idx;
}


/* ---- GUI (native syscalls; firmware.c / keyboard.c exact convention) ---- */
#define COL_BG 0x1a1a2e
#define COL_PANEL 0x252540
#define COL_BTN 0x2e2e4a
#define COL_TEXT 0xf5f5f5
#define COL_DIM 0x9a9ab0
#define COL_AMBER 0xffb300
#define COL_GOLD 0xd4a017
#define COL_LINE 0x3a3a5c

#define WIN_X 200
#define WIN_Y 80
#define WW 640
#define WH 504
#define CH 480 /* content height = window height - 24 */

static int g_win;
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

static u32 band[WW * 16];
static void fill_rect(int x, int y, int w, int h, u32 color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > WW) w = WW - x;
    if (y + h > CH) h = CH - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(g_win, x, y + yy, w, bh, band); /* band packed at stride w */
    }
}

static void fmt_hms(char *b, int cap, u32 tm[6]) {
    int o = 0; (void)cap;
    o += sdec(b + o, (u64)tm[0]); b[o++] = '-';
    two(b + o, tm[1]); o += 2; b[o++] = '-';
    two(b + o, tm[2]); o += 2; b[o++] = ' ';
    two(b + o, tm[3]); o += 2; b[o++] = ':';
    two(b + o, tm[4]); o += 2; b[o++] = ':';
    two(b + o, tm[5]); o += 2;
    b[o] = 0;
}
static void fmt_tz(char *b, int cap, int tz) {
    (void)cap;
    b[0] = 0;
    scat(b, cap, "UTC");
    if (tz >= 0) scat(b, cap, "+");
    char nb[8]; int n = sdec_s(nb, (i64)tz); scat_n(b, cap, nb, n);
}
static void build_rtc_line(char *b, int cap) {
    b[0] = 0;
    scat(b, cap, "RTC 时间（UTC）：");
    char t[32]; fmt_hms(t, sizeof t, g_time);
    scat(b, cap, t);
}
static void build_tz_line(char *b, int cap) {
    b[0] = 0;
    scat(b, cap, "本应用显示时区：");
    char t[12]; fmt_tz(t, sizeof t, g_tz_off);
    scat(b, cap, t);
}
static void build_disp_line(char *b, int cap) {
    i64 y; int mo, d, h, mi, s;
    tm_from_epoch(epoch_from_tm((i64)g_time[0], (int)g_time[1], (int)g_time[2],
                                (int)g_time[3], (int)g_time[4], (int)g_time[5]) + (i64)g_tz_off * 3600,
                  &y, &mo, &d, &h, &mi, &s);
    u32 tm[6] = {(u32)y, (u32)mo, (u32)d, (u32)h, (u32)mi, (u32)s};
    b[0] = 0;
    scat(b, cap, "显示时间：");
    char t[32]; fmt_hms(t, sizeof t, tm);
    scat(b, cap, t);
    scat(b, cap, "（");
    char tz[12]; fmt_tz(tz, sizeof tz, g_tz_off);
    scat(b, cap, tz);
    scat(b, cap, "）");
}
static void build_h24_line(char *b, int cap) {
    b[0] = 0;
    scat(b, cap, "24 小时制：");
    if (g_h24 < 0) scat(b, cap, "开（默认，无 /SYS.CFG）");
    else if (g_h24) scat(b, cap, "开");
    else scat(b, cap, "关");
}
static void build_detail_line(char *b, int cap) {
    const struct lang_font *f = &lang_fonts[g_font_sel];
    b[0] = 0;
    scat(b, cap, "已选：");
    scat(b, cap, f->name);
    scat(b, cap, " · ");
    scat(b, cap, seq(f->format, "TTF vector") ? "TTF" : "Bitmap");
    scat(b, cap, " · W");
    if (f->weight < 0) scat(b, cap, "-");
    else { char nb[8]; int n = sdec(nb, (u64)f->weight); scat_n(b, cap, nb, n); }
    /* show at most 3 nonzero blocks: the full list (e.g. DejaVu Sans has
     * 4) overflows the 612 px content width and gets clipped at the
     * window edge (seen on the r1 screenshot). */
    int shown = 0;
    for (int i = 0; i < LANG_NBLOCKS && shown < 3; i++) {
        if (!f->blocks[i]) continue;
        shown++;
        scat(b, cap, " · ");
        scat(b, cap, lang_block_name[i]);
        scat(b, cap, " ");
        char nb[8]; int n = sdec(nb, (u64)f->blocks[i]); scat_n(b, cap, nb, n);
        scat(b, cap, "/");
        n = sdec(nb, (u64)lang_block_denom[i]); scat_n(b, cap, nb, n);
    }
}
static void build_row_label(int idx, char *b, int cap) {
    const struct lang_font *f = &lang_fonts[idx];
    b[0] = 0;
    scat(b, cap, f->name);
    scat(b, cap, " · ");
    scat(b, cap, seq(f->format, "TTF vector") ? "TTF" : "Bitmap");
    scat(b, cap, " · ");
    char nb[8]; int n = sdec(nb, (u64)f->nglyphs); scat_n(b, cap, nb, n);
    scat(b, cap, " 字形");
    if (idx == 0) scat(b, cap, "（默认界面字体）");
    if (idx == 3) scat(b, cap, g_noto_present ? " · 已安装" : " · 未安装");
}
static int font_row_x(int idx) { return idx < 3 ? 14 : 330; }
static int font_row_y(int idx) { return 332 + (idx % 3) * 18; }

static void draw_rects(void) {
    fill_rect(0, 0, WW, CH, COL_BG);
    fill_rect(0, 42, WW, 2, COL_LINE);
    fill_rect(0, 82, WW, 2, COL_LINE);
    fill_rect(0, 176, WW, 2, COL_LINE);
    fill_rect(0, 216, WW, 2, COL_LINE);
    fill_rect(0, 310, WW, 2, COL_LINE);
    fill_rect(0, 410, WW, 2, COL_LINE);
    /* tz buttons */
    fill_rect(280, 120, 28, 20, COL_BTN);
    fill_rect(314, 120, 28, 20, COL_BTN);
    /* 24h toggle button */
    fill_rect(280, 156, 80, 20, COL_BTN);
    /* font rows */
    for (int i = 0; i < LANG_NFONTS; i++)
        fill_rect(font_row_x(i), font_row_y(i), 296, 16, COL_PANEL);
}
static void draw_text(void) {
    char b[256];
    text2(g_win, 14, 4, 16, COL_TEXT, "语言支持");
    text2(g_win, 420, 6, 13, COL_DIM, "Alex OS 6.9 · API 1");
    b[0] = 0;
    scat(b, sizeof b, "已运行 ");
    char nb[8]; int n = sdec(nb, g_sysinfo[2] / 100); scat_n(b, sizeof b, nb, n);
    scat(b, sizeof b, "s · 内存 ");
    n = sdec(nb, g_sysinfo[1] >> 20); scat_n(b, sizeof b, nb, n);
    scat(b, sizeof b, "/");
    n = sdec(nb, g_sysinfo[0] >> 20); scat_n(b, sizeof b, nb, n);
    scat(b, sizeof b, " MB · 进程 ");
    n = sdec(nb, g_sysinfo[3]); scat_n(b, sizeof b, nb, n);
    scat(b, sizeof b, " · 特性位 ");
    n = sdec(nb, (u64)((u32)g_api & 0x1F)); scat_n(b, sizeof b, nb, n);
    text2(g_win, 14, 24, 13, COL_DIM, b);
    text2(g_win, 14, 46, 13, COL_GOLD, "语言 Language");
    text2(g_win, 14, 64, 13, COL_TEXT, "界面语言：中文（固定，无切换设置；树内无语言配置键）");
    text2(g_win, 14, 86, 13, COL_GOLD, "区域与时间 Region & Time");
    build_rtc_line(g_prev_rtc, sizeof g_prev_rtc);
    text2(g_win, 14, 104, 13, COL_TEXT, g_prev_rtc);
    build_tz_line(g_prev_tz, sizeof g_prev_tz);
    text2(g_win, 14, 122, 13, COL_TEXT, g_prev_tz);
    text2(g_win, 292, 122, 13, COL_TEXT, "-");
    text2(g_win, 326, 122, 13, COL_TEXT, "+");
    text2(g_win, 352, 122, 13, COL_DIM, "键 1 减 / 键 2 加");
    build_disp_line(g_prev_disp, sizeof g_prev_disp);
    text2(g_win, 14, 140, 13, COL_TEXT, g_prev_disp);
    build_h24_line(g_prev_h24, sizeof g_prev_h24);
    text2(g_win, 14, 158, 13, COL_TEXT, g_prev_h24);
    text2(g_win, 302, 158, 13, COL_TEXT, "切换");
    text2(g_win, 368, 158, 13, COL_DIM, "写 /SYS.CFG，重启生效");
    text2(g_win, 14, 180, 13, COL_GOLD, "键盘布局 Keyboard");
    text2(g_win, 14, 198, 13, COL_TEXT, "US QWERTY · PS/2 扫描码集 1 · 75 键码");
    text2(g_win, 14, 220, 13, COL_GOLD, "输入法 Input Method");
    text2(g_win, 14, 238, 13, COL_TEXT, "拼音输入法：系统级（Ctrl+Space 开关，各文本面统一）");
    text2(g_win, 14, 256, 13, COL_TEXT, "音节 403 · 候选字 6763 · 词组 519 · 候选 8 个/页");
    text2(g_win, 14, 274, 13, COL_TEXT, "覆盖：编辑器/AI/浏览器/终端/TextEdit/重命名；候选栏桌面统一");
    text2(g_win, 14, 292, 13, COL_DIM, "未覆盖：LX 图形应用、网页 JS 按键、锁屏 PIN（D2 边界）");
    text2(g_win, 14, 314, 13, COL_GOLD, "字体 Fonts");
    for (int i = 0; i < LANG_NFONTS; i++) {
        build_row_label(i, g_prev_row[i], sizeof g_prev_row[i]);
        text2(g_win, font_row_x(i) + 6, font_row_y(i) + 1, 13,
              i == g_font_sel ? COL_AMBER : COL_TEXT, g_prev_row[i]);
    }
    build_detail_line(g_prev_detail, sizeof g_prev_detail);
    text2(g_win, 14, 392, 13, COL_DIM, g_prev_detail);
    text2(g_win, 14, 416, 13, COL_DIM, "可改项：显示时区（/LANGUAGE.CFG）· 24 小时制（/SYS.CFG，重启生效）");
    text2(g_win, 14, 434, 13, COL_DIM, "其余均为只读：无全局语言/时区/字体选择接口");
    scpy(g_prev_status, g_status, sizeof g_prev_status);
    text2(g_win, 14, 456, 13, COL_AMBER, g_status);
}
/* text2-only updates (erase old with bg, then draw new; never canvas_show) */
static void redraw_line(int y, char *prev, int cap, const char *nw) {
    text2(g_win, 14, y, 13, COL_BG, prev);
    scpy(prev, nw, cap);
    text2(g_win, 14, y, 13, COL_TEXT, prev);
}
static void redraw_row(int idx) {
    text2(g_win, font_row_x(idx) + 6, font_row_y(idx) + 1, 13, COL_BG, g_prev_row[idx]);
    build_row_label(idx, g_prev_row[idx], sizeof g_prev_row[idx]);
    text2(g_win, font_row_x(idx) + 6, font_row_y(idx) + 1, 13,
          idx == g_font_sel ? COL_AMBER : COL_TEXT, g_prev_row[idx]);
}
static void set_status(const char *s) {
    text2(g_win, 14, 456, 13, COL_BG, g_prev_status);
    scpy(g_status, s, sizeof g_status);
    scpy(g_prev_status, g_status, sizeof g_prev_status);
    text2(g_win, 14, 456, 13, COL_AMBER, g_status);
}
static void save_tz(void) {
    char b[32];
    int n = langcfg_build(g_tz_off, b, sizeof b);
    if (n <= 0) { set_status("保存失败：配置生成错误"); return; }
    int rc = write_file_all("/LANGUAGE.CFG", b, n);
    char m[64]; m[0] = 0;
    scat(m, sizeof m, "LANG-SAVED tz_off=");
    char nb[8]; int k = sdec_s(nb, (i64)g_tz_off); scat_n(m, sizeof m, nb, k);
    scat(m, sizeof m, " rc=");
    k = sdec(nb, (u64)(rc < 0 ? -rc : rc)); if (rc < 0) scat(m, sizeof m, "-");
    scat_n(m, sizeof m, nb, k);
    scat(m, sizeof m, "\n");
    puts1(m);
    if (rc < 0) set_status("保存失败：/LANGUAGE.CFG 写失败");
    else set_status("已保存显示时区（/LANGUAGE.CFG）");
}
static void save_h24(void) {
    char in[1024];
    int n = read_file_all("/SYS.CFG", in, sizeof in - 1);
    char out[1088];
    int m;
    if (n < 0) { /* no /SYS.CFG: start from empty */
        m = syscfg_set_key("", 0, "h24", g_h24, out, sizeof out);
    } else {
        in[n] = 0;
        m = syscfg_set_key(in, n, "h24", g_h24, out, sizeof out);
    }
    if (m <= 0) { set_status("保存失败：/SYS.CFG 编辑错误"); return; }
    int rc = write_file_all("/SYS.CFG", out, m);
    char msg[64]; msg[0] = 0;
    scat(msg, sizeof msg, "LANG-SAVED h24=");
    char nb[8]; int k = sdec(nb, (u64)g_h24); scat_n(msg, sizeof msg, nb, k);
    scat(msg, sizeof msg, " rc=");
    k = sdec(nb, (u64)(rc < 0 ? -rc : rc)); if (rc < 0) scat(msg, sizeof msg, "-");
    scat_n(msg, sizeof msg, nb, k);
    scat(msg, sizeof msg, "\n");
    puts1(msg);
    if (rc < 0) set_status("保存失败：/SYS.CFG 写失败");
    else set_status("已保存 24 小时制（/SYS.CFG，重启生效）");
}
static void apply_tz_delta(int d) {
    g_tz_off = tz_clamp(g_tz_off + d);
    char b[80];
    build_tz_line(b, sizeof b);
    redraw_line(122, g_prev_tz, sizeof g_prev_tz, b);
    build_disp_line(b, sizeof b);
    redraw_line(140, g_prev_disp, sizeof g_prev_disp, b);
    save_tz();
}
static void toggle_h24(void) {
    int cur = (g_h24 < 0) ? 1 : g_h24; /* absent = desktop default on */
    g_h24 = cur ? 0 : 1;
    char b[80];
    build_h24_line(b, sizeof b);
    redraw_line(158, g_prev_h24, sizeof g_prev_h24, b);
    save_h24();
}
static void select_and_redraw(int idx) {
    int old = g_font_sel;
    if (idx == old) return;
    select_font(idx);
    redraw_row(old);
    redraw_row(idx);
    char b[160];
    build_detail_line(b, sizeof b);
    text2(g_win, 14, 392, 13, COL_BG, g_prev_detail);
    scpy(g_prev_detail, b, sizeof g_prev_detail);
    text2(g_win, 14, 392, 13, COL_DIM, g_prev_detail);
    char m[64]; m[0] = 0;
    scat(m, sizeof m, "LANG-SELECT ");
    scat(m, sizeof m, lang_fonts[g_font_sel].name);
    scat(m, sizeof m, "\n");
    puts1(m);
    set_status("已选字体（只读展示，不切换渲染）");
}
static void on_click(int x, int y, int btns) {
    if (!(btns & 1)) return;
    int hit = font_row_at(x, y);
    if (hit >= 0) { select_and_redraw(hit); return; }
    if (x >= 280 && x < 308 && y >= 120 && y < 140) { apply_tz_delta(-1); return; }
    if (x >= 314 && x < 342 && y >= 120 && y < 140) { apply_tz_delta(1); return; }
    if (x >= 280 && x < 360 && y >= 156 && y < 176) { toggle_h24(); return; }
}
static void on_key(int code) {
    if (code == KC_1) { apply_tz_delta(-1); return; }
    if (code == KC_2) { apply_tz_delta(1); return; }
    if (code == KC_3) { toggle_h24(); return; }
    if (code == KC_UP) { select_and_redraw(g_font_sel - 1 < 0 ? 5 : g_font_sel - 1); return; }
    if (code == KC_DOWN) { select_and_redraw(g_font_sel + 1 > 5 ? 0 : g_font_sel + 1); return; }
}

#ifdef HOST_TEST
int main(void) {
    host_out_n = 0;
    host_clock = 0;
    g_tz_off = TZ_DEFAULT; g_h24 = -1; g_font_sel = 0; g_noto_present = -1;
    g_last_sec = -1; g_opened = 0; g_status[0] = 0;
    g_prev_rtc[0] = 0; g_prev_tz[0] = 0; g_prev_disp[0] = 0;
    g_prev_h24[0] = 0; g_prev_detail[0] = 0; g_prev_status[0] = 0;
    for (int i = 0; i < 6; i++) g_prev_row[i][0] = 0;
    mem_set(g_uname, 0, sizeof g_uname);
    mem_set(g_time, 0, sizeof g_time);
    mem_set(g_sysinfo, 0, sizeof g_sysinfo);
    g_api = 0;
    puts1("LANGUAGE-START\n");
    selftest();
    __builtin_printf("%s", host_out);
    __builtin_printf("host selftest: %d/%d\n", st_pass, st_n);
    return st_pass == st_n ? 0 : 1;
}
#else
void _start(void) {
    g_tz_off = TZ_DEFAULT;
    g_h24 = -1;
    g_font_sel = 0;
    g_noto_present = -1;
    g_last_sec = -1;
    g_opened = 0;
    g_status[0] = 0;
    g_prev_rtc[0] = 0; g_prev_tz[0] = 0; g_prev_disp[0] = 0;
    g_prev_h24[0] = 0; g_prev_detail[0] = 0; g_prev_status[0] = 0;
    for (int i = 0; i < 6; i++) g_prev_row[i][0] = 0;
    mem_set(g_uname, 0, sizeof g_uname);
    mem_set(g_time, 0, sizeof g_time);
    mem_set(g_sysinfo, 0, sizeof g_sysinfo);
    g_api = 0;
    puts1("LANGUAGE-START\n");
    selftest();
    g_font_sel = 0; /* explicit init after self-test (never trust prior state) */
    /* load /LANGUAGE.CFG (own file; absent = default +8) */
    {
        char buf[128];
        int n = read_file_all("/LANGUAGE.CFG", buf, sizeof buf - 1);
        int found = 0;
        if (n > 0) {
            buf[n] = 0;
            g_tz_off = langcfg_parse_tz(buf, n, &found);
        }
        char m[64]; m[0] = 0;
        scat(m, sizeof m, "LANG-LOAD tz_off=");
        char nb[8]; int k = sdec_s(nb, (i64)g_tz_off); scat_n(m, sizeof m, nb, k);
        scat(m, sizeof m, " found=");
        k = sdec(nb, (u64)found); scat_n(m, sizeof m, nb, k);
        scat(m, sizeof m, "\n");
        puts1(m);
    }
    /* load h24 from /SYS.CFG (absent = desktop default on) */
    {
        char buf[1024];
        int n = read_file_all("/SYS.CFG", buf, sizeof buf - 1);
        if (n > 0) { buf[n] = 0; g_h24 = syscfg_get_key(buf, n, "h24"); }
        char m[64]; m[0] = 0;
        scat(m, sizeof m, "LANG-LOAD h24=");
        char nb[8]; int k = sdec(nb, (u64)(g_h24 < 0 ? 9 : g_h24)); scat_n(m, sizeof m, nb, k);
        scat(m, sizeof m, "\n");
        puts1(m);
    }
    /* probe Noto CJK file (runtime, like fontview) */
    {
        int fd = file_open_ro("/FONT/NotoSansCJKsc-subset.ttf");
        g_noto_present = (fd >= 0) ? 1 : 0;
        if (fd >= 0) file_close(fd);
        puts1(g_noto_present ? "LANG-NOTO present\n" : "LANG-NOTO absent\n");
    }
    scpy(g_status, "键 1/2 调时区 · 键 3 切 24 小时制 · 上下键选字体", sizeof g_status);
    g_win = gui_open("Language", WIN_X, WIN_Y, WW, WH);
    if (g_win < 0) { puts1("LANG-OPEN-FAIL\n"); sc1(0, 1); for (;;) { } }
    if (canvas_set(g_win, WW, WH) != 0) puts1("LANGUAGE canvas fail\n");
    draw_rects();
    canvas_show(g_win);
    draw_text();
    g_opened = 1;
    puts1("LANGUAGE-OPENED\n");
    u32 ev[4];
    int r = 0;
    for (;;) {
        r = evwait(g_win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        if (r == 4) {
            int ex = (int)ev[1], ey = (int)ev[2];
            int btns = (int)ev[3];
            on_click(ex, ey, btns);
        } else if (r == 3) {
            if (ev[1] == 1) on_key((int)ev[3]);
        } else if (r == 1) {
            draw_text();
        }
        /* ticking clock: refresh once per second */
        sys_time();
        {
            int sec = (int)g_time[5];
            if (sec != g_last_sec) {
                g_last_sec = sec;
                char b[80];
                build_rtc_line(b, sizeof b);
                redraw_line(104, g_prev_rtc, sizeof g_prev_rtc, b);
                build_disp_line(b, sizeof b);
                redraw_line(140, g_prev_disp, sizeof g_prev_disp, b);
            }
        }
    }
    gui_close(g_win);
    puts1("LANGUAGE break r=5\n");
    for (;;) { }
}
#endif
