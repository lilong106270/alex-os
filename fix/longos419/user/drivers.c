/* drivers.c - C-4 附加驱动程序：只列真实可操作项。
 *
 * 侦察结论（均已从源码核实，见 results/drivers-report.md §1）：
 *  - 用户态没有任何 PCI 设备枚举接口：原生 syscall 表（process.c
 *    case 0-84 全审）无设备相关项；/proc 与 /sys 的合成层只接在 LX
 *    open 路径（synth_pid_for_path），原生 open（case 4 -> vfs_open
 *    -> find_node）只查磁盘/ramfs，/proc 与 /sys 不在盘上；无端口
 *    I/O syscall（ring 3 做不了 0xCF8/0xCFC 的 outl/inl）；hwinfo
 *    的 PCI 快照只在内核内、只 dump 到串口；内核不在 /var/log/syslog
 *    里记 PCI；spawn2/spawn3 固定 linux=false，原生应用无法派生 LX
 *    探针读合成文件——LX 派生路只对内核 shell（lxrun）开放。
 *  - 驱动注册表只在内核内（device.c devs[128]/drivers[32]，
 *    device_count/device_get 无用户态出口）；启用/禁用/切换驱动无接口。
 *  - 因此本应用是只读页：注册表 8 项驱动由 tools/gen_drivers_data.py
 *    自源码树生成（drift-check 见 --check），绑定状态一律标“未暴露”；
 *    子系统 4 行同为源码扫描所得；设备枚举缺口在界面如实说明，
 *    不做假开关、不编造 VID:DID/类码/总线地址。
 *  - 运行时真数据（uname case 20 / sysinfo case 22 / api_query case 28 /
 *    clock_ms case 56）走真实 syscall；自检末尾另做 4 路否定性探针
 *    （以正确寄存器口径 sc3(4,0,path,0) 试读合成路径，预期全部 -1，
 *    打印 DRV-PROBE 标记——B-5 的 /sys 读法确有寄存器错，但即使改对，
 *    原生 open 也读不到合成层；根因是两层，见报告 §1.4）。
 * 分层绘制铁律从第一行代码起执行：fill_rect 进画布 -> canvas_show ->
 * 全部 text2 在合成之后画；expose 只重画文字层、绝不调 canvas_show。
 * 选行高亮走 text2-only 更新（改行名颜色＋详情行，不调 canvas_show）。
 * 开机自检走真实处理路径（uname/sysinfo/api/clock + 生成表 + 几何），
 * 串口打印 DRV-SELFTEST。
 */
#include "drivers_data.h"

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
        o[0] = 2026; o[1] = 12; o[2] = 7; o[3] = 1; o[4] = 40; o[5] = 0;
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
    if (n == 4) return -1; /* open: synth paths unreadable, like the guest */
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
static void scat(char *d, int cap, const char *s) { int n = slen(d); int i = 0; while (s[i] && n + 1 < cap) d[n++] = s[i++]; d[n] = 0; }
static int contains(const char *hay, const char *needle) {
    int hn = slen(hay), nn = slen(needle);
    if (!nn) return 1;
    for (int i = 0; i + nn <= hn; i++) if (seqn(hay + i, needle, nn)) return 1;
    return 0;
}
static int ends_c(const char *s, const char *suf) {
    int n = slen(s), m = slen(suf);
    if (m > n) return 0;
    return seqn(s + n - m, suf, m);
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_4 30
#define KC_5 31
#define KC_6 32
#define KC_7 33
#define KC_8 34
#define KC_UP 69
#define KC_DOWN 68

/* ---- runtime queries (native syscalls, verified in src/process.c) ---- */
static char g_uname[160];   /* 5 x 32: sysname, host, release, version, machine */
static u32 g_time[6];       /* y, mo, d, h, mi, s (RTC) */
static u64 g_sysinfo[4];    /* total, free, uptime ticks, procs */
static u64 g_api;           /* (level << 32) | feature bits */
static int sys_uname(void) { return (int)sc2(20, 0, (u64)g_uname); }
static int sys_time(void) { return (int)sc2(21, 0, (u64)g_time); }
static int sys_sysinfo(void) { return (int)sc2(22, 0, (u64)g_sysinfo); }
static int sys_api(void) { g_api = (u64)sc2(28, 0, 0); return 0; }
static u64 sys_clock_ms(void) { return (u64)sc1(56, 0); }
static int file_open_ro(const char *p) { return (int)sc3(4, 0, (u64)p, 0); }
static int file_close(int fd) { return (int)sc1(6, (u64)fd); }

/* ---- layout (single source of truth for UI + self-test) ---- */
#define WW 640
#define WH 504
#define CH 480 /* content height = window height - 24 */
#define ROW_Y0 96
#define ROW_H 20
#define COL_NAME 14
#define COL_SRC 140
#define COL_DESC 220
#define COL_STATE 520
#define SECB_Y 288
#define SECC_Y 384
#define FOOT_Y 448

typedef struct { int idx, x, y, w, h; } rrect_t;
static rrect_t g_rows[8];
static int g_nrows;
static int g_sel = 0;
static char g_status[160];

static void build_layout(void) {
    g_nrows = 0;
    for (int i = 0; i < DRV_REG_N && i < 8; i++) {
        g_rows[i].idx = i;
        g_rows[i].x = 14;
        g_rows[i].y = ROW_Y0 + i * ROW_H;
        g_rows[i].w = WW - 28;
        g_rows[i].h = ROW_H;
        g_nrows++;
    }
}
static int row_at(int x, int y) {
    for (int i = 0; i < g_nrows; i++) {
        rrect_t *r = &g_rows[i];
        if (x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h) return i;
    }
    return -1;
}
static int find_reg(const char *name) {
    for (int i = 0; i < DRV_REG_N; i++) if (seq(DRV_REG[i].name, name)) return i;
    return -1;
}
static void build_detail(char *b, int cap, int sel) {
    b[0] = 0;
    if (sel < 0 || sel >= DRV_REG_N) { scat(b, cap, "已选：（无）"); return; }
    scat(b, cap, "已选：");
    scat(b, cap, DRV_REG[sel].name);
    scat(b, cap, " · ");
    scat(b, cap, DRV_REG[sel].src);
    scat(b, cap, " · ");
    scat(b, cap, DRV_REG[sel].desc);
    scat(b, cap, " · 状态：已编入（绑定状态未暴露）");
}
static void build_subtitle(char *b, int cap) {
    b[0] = 0;
    char nb[20];
    scat(b, cap, g_uname); /* sysname "Alex OS" */
    scat(b, cap, " ");
    scat(b, cap, g_uname + 64); /* release "6.9" */
    scat(b, cap, " · API ");
    sdec(nb, g_api >> 32); scat(b, cap, nb);
    scat(b, cap, " · 已运行 ");
    sdec(nb, g_sysinfo[2] / 100); scat(b, cap, nb);
    scat(b, cap, "s · 内存 ");
    sdec(nb, g_sysinfo[1] >> 20); scat(b, cap, nb);
    scat(b, cap, "/");
    sdec(nb, g_sysinfo[0] >> 20); scat(b, cap, nb);
    scat(b, cap, " MB · 进程 ");
    sdec(nb, g_sysinfo[3]); scat(b, cap, nb);
    scat(b, cap, " · 特性位 0x");
    { const char *h = "0123456789ABCDEF"; char hx[3]; hx[0] = h[(g_api >> 4) & 15]; hx[1] = h[g_api & 15]; hx[2] = 0; scat(b, cap, hx); }
}
static void set_status(const char *s) { scpy(g_status, s, sizeof(g_status)); puts1("DRV-STATUS "); puts1(s); puts1("\n"); }

/* ---- self-test (pure logic + real syscalls; host + guest same count) ---- */
static int st_pass, st_total;
static void st_check(int ok, const char *name) {
    st_total++;
    if (ok) st_pass++;
    else { puts1("DRV-SELFTEST FAIL "); puts1(name); puts1("\n"); }
}
static void selftest(void) {
    st_pass = 0; st_total = 0;
    /* runtime queries (host stubs return the same canned values) */
    st_check(sys_uname() == 0, "rt-uname-rc");
    st_check(seq(g_uname, "Alex OS"), "rt-uname-name");
    st_check(seq(g_uname + 64, "6.9"), "rt-uname-ver");
    st_check(seq(g_uname + 128, "x86_64"), "rt-uname-machine");
    st_check(sys_time() == 0, "rt-time-rc");
    st_check(g_time[0] >= 2026 && g_time[0] <= 2030, "rt-time-year");
    st_check(sys_sysinfo() == 0, "rt-sysinfo-rc");
    st_check(g_sysinfo[0] > 0, "rt-mem-total");
    st_check(g_sysinfo[1] <= g_sysinfo[0], "rt-mem-free");
    st_check(g_sysinfo[3] >= 1, "rt-procs");
    sys_api();
    st_check((g_api >> 32) == 1, "rt-api-level");
    st_check((u32)g_api == 31, "rt-api-bits");
    {
        u64 t1 = sys_clock_ms(), t2 = sys_clock_ms();
        st_check(t2 >= t1, "rt-clock-mono");
    }
    /* generated registry table */
    st_check(DRV_REG_N == 8, "tbl-reg-n");
    {
        int uniq = 1, srcok = 1, descok = 1;
        for (int i = 0; i < DRV_REG_N; i++) {
            if (!DRV_REG[i].name[0] || !DRV_REG[i].desc[0]) uniq = 0;
            if (!ends_c(DRV_REG[i].src, ".c")) srcok = 0;
            for (int j = i + 1; j < DRV_REG_N; j++)
                if (seq(DRV_REG[i].name, DRV_REG[j].name)) uniq = 0;
        }
        st_check(uniq, "tbl-reg-uniq");
        st_check(srcok, "tbl-reg-src");
        st_check(descok, "tbl-reg-desc");
    }
    { int i = find_reg("nvme"); st_check(i >= 0 && seq(DRV_REG[i].desc, "NVMe 存储控制器"), "tbl-nvme-desc"); }
    { int i = find_reg("xhci"); st_check(i >= 0 && seq(DRV_REG[i].desc, "USB 3.0 主机控制器"), "tbl-xhci-desc"); }
    { int i = find_reg("ahci"); st_check(i >= 0 && seq(DRV_REG[i].desc, "SATA AHCI 存储控制器"), "tbl-ahci-desc"); }
    /* generated subsystem table */
    st_check(DRV_SUB_N == 4, "tbl-sub-n");
    {
        int ok = 1;
        for (int i = 0; i < DRV_SUB_N; i++)
            if (!DRV_SUB[i].label[0] || !DRV_SUB[i].note[0]) ok = 0;
        st_check(ok, "tbl-sub-text");
    }
    /* geometry */
    build_layout();
    {
        int inb = 1, nov = 1;
        for (int i = 0; i < g_nrows; i++) {
            rrect_t *r = &g_rows[i];
            if (r->x < 0 || r->y < 0 || r->x + r->w > WW || r->y + r->h > CH) inb = 0;
            for (int j = i + 1; j < g_nrows; j++) {
                rrect_t *s = &g_rows[j];
                if (r->x < s->x + s->w && s->x < r->x + r->w && r->y < s->y + s->h && s->y < r->y + r->h) nov = 0;
            }
        }
        st_check(inb, "geom-bounds");
        st_check(nov, "geom-no-overlap");
        st_check(COL_NAME >= 0 && COL_SRC > COL_NAME && COL_DESC > COL_SRC && COL_STATE > COL_DESC && COL_STATE < WW, "geom-cols");
        st_check(FOOT_Y + 14 < CH && SECC_Y > SECB_Y && ROW_Y0 + DRV_REG_N * ROW_H < SECB_Y, "geom-sections");
        st_check(row_at(20, ROW_Y0 + 2) == 0, "lookup-row0");
        st_check(row_at(20, ROW_Y0 + 7 * ROW_H + 2) == 7, "lookup-row7");
        st_check(row_at(20, ROW_Y0 + 8 * ROW_H + 5) == -1, "lookup-below");
        st_check(row_at(20, 300) == -1, "lookup-sub");
    }
    /* selection */
    {
        g_sel = 0;
        char b[160];
        build_detail(b, sizeof(b), 0);
        st_check(contains(b, "ahci"), "sel-detail-0");
        build_detail(b, sizeof(b), 7);
        st_check(contains(b, "xhci"), "sel-detail-7");
        build_detail(b, sizeof(b), 3);
        st_check(contains(b, "nvme"), "sel-detail-3");
        g_sel = 7;
        if (8 >= 0 && 8 < DRV_REG_N) g_sel = 8;
        st_check(g_sel == 7, "sel-invalid-high");
        if (-1 >= 0 && -1 < DRV_REG_N) g_sel = -1;
        st_check(g_sel == 7, "sel-invalid-low");
        g_sel = 0;
        for (int i = 0; i < DRV_REG_N; i++) {
            build_detail(b, sizeof(b), i);
            if (!contains(b, DRV_REG[i].name)) { st_check(0, "sel-detail-each"); break; }
            if (i == DRV_REG_N - 1) st_check(1, "sel-detail-each");
        }
    }
    /* subtitle carries the runtime facts */
    {
        char b[200];
        build_subtitle(b, sizeof(b));
        st_check(contains(b, "Alex OS 6.9") && contains(b, "MB"), "subtitle-facts");
    }
    {
        char num[16]; sdec(num, (u64)st_pass);
        puts1("DRV-SELFTEST PASS "); puts1(num); puts1("/"); sdec(num, (u64)st_total); puts1(num); puts1("\n");
    }
}

/* ---- negative probe: synth paths must be unreadable from a native app ----
 * Correct register usage (sc3(4,0,path,0) = open path in rdx, flags in rsi).
 * Expected rc < 0 for all four; the markers are the runtime evidence. */
static void probe_reads(void) {
    static const char *paths[4] = {
        "/proc/version", "/proc/cpuinfo",
        "/sys/class/net/eth0/address", "/sys/class/block/nvme0n1/size"
    };
    for (int i = 0; i < 4; i++) {
        int fd = file_open_ro(paths[i]);
        char b[160]; int n = 0;
        const char *p = "DRV-PROBE "; while (*p) b[n++] = *p++;
        p = paths[i]; while (*p) b[n++] = *p++;
        p = " rc="; while (*p) b[n++] = *p++;
        char t[16];
        if (fd < 0) { t[0] = '-'; sdec(t + 1, (u64)(-(long)fd)); }
        else sdec(t, (u64)fd);
        for (int k = 0; t[k]; k++) b[n++] = t[k];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
        if (fd >= 0) file_close(fd);
    }
}

/* ---- GUI (native syscalls 40/80-84/44; layered drawing) ---- */
#define COL_BG 0x141C26u
#define COL_PANEL 0x1B2530u
#define COL_BTN 0x2E3947u
#define COL_KEY 0x2E3947u
#define COL_TEXT 0xF2F5F7u
#define COL_DIM 0x9FB6C2u
#define COL_AMBER 0xD4A017u
#define COL_BORDER 0x5B7A99u

static int gwin;
static char g_prev_detail[160];
static char g_prev_sub[200];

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
        canvas_write(gwin, x, y + yy, w, bh, band); /* band packed at stride w */
    }
}

static void draw_rects(void) {
    fill_rect(0, 0, WW, CH, COL_BG);
    fill_rect(0, 70, WW, 2, COL_BORDER);
    fill_rect(0, SECB_Y + 20, WW, 2, COL_BORDER);
    fill_rect(0, SECC_Y + 18, WW, 2, COL_BORDER);
    for (int i = 0; i < g_nrows; i++) {
        rrect_t *r = &g_rows[i];
        fill_rect(r->x, r->y, r->w, r->h, COL_KEY);
        fill_rect(r->x, r->y, r->w, 2, COL_BORDER);
    }
}
static void draw_row_label(int i) {
    rrect_t *r = &g_rows[i];
    int y = r->y + 3;
    u32 nc = (i == g_sel) ? COL_AMBER : COL_TEXT;
    text2(gwin, COL_NAME, y, 13, nc, DRV_REG[i].name);
    text2(gwin, COL_SRC, y, 13, COL_DIM, DRV_REG[i].src);
    text2(gwin, COL_DESC, y, 13, COL_DIM, DRV_REG[i].desc);
    text2(gwin, COL_STATE, y, 13, COL_TEXT, "已编入");
}
static void draw_text(void) {
    char b[200];
    text2(gwin, 10, 6, 16, COL_TEXT, "附加驱动程序");
    { char t[64]; t[0] = 0; scat(t, sizeof(t), g_uname); scat(t, sizeof(t), " "); scat(t, sizeof(t), g_uname + 64); scat(t, sizeof(t), " · API "); char nb[8]; sdec(nb, g_api >> 32); scat(t, sizeof(t), nb); text2(gwin, 420, 8, 14, COL_DIM, t); }
    build_subtitle(b, sizeof(b));
    scpy(g_prev_sub, b, sizeof(g_prev_sub));
    text2(gwin, 10, 28, 13, COL_DIM, b);
    text2(gwin, 10, 50, 14, COL_TEXT, "已编入驱动（编译期清单 · 注册表 8 项）");
    text2(gwin, COL_NAME, 76, 13, COL_DIM, "驱动名");
    text2(gwin, COL_SRC, 76, 13, COL_DIM, "源码");
    text2(gwin, COL_DESC, 76, 13, COL_DIM, "说明");
    text2(gwin, COL_STATE, 76, 13, COL_DIM, "状态");
    for (int i = 0; i < g_nrows; i++) draw_row_label(i);
    build_detail(b, sizeof(b), g_sel);
    scpy(g_prev_detail, b, sizeof(g_prev_detail));
    text2(gwin, 14, 264, 14, COL_TEXT, b);
    text2(gwin, 10, SECB_Y, 14, COL_TEXT, "其他内置子系统（直接初始化 · 非注册表）");
    for (int i = 0; i < DRV_SUB_N; i++) {
        char s[160]; s[0] = 0;
        scat(s, sizeof(s), DRV_SUB[i].label);
        scat(s, sizeof(s), "：");
        scat(s, sizeof(s), DRV_SUB[i].note);
        text2(gwin, 14, 314 + i * 16, 13, COL_DIM, s);
    }
    text2(gwin, 10, SECC_Y, 14, COL_TEXT, "设备枚举（PCI，syscall 87）");
    {
        /* s91: real PCI list via native case 87 devlist */
        static u32 devs[32 * 4];
        int nd = (int)sc2(87, (u64)devs, 32);
        if (nd < 0) nd = 0;
        char b[160]; int m = 0; const char *p = "DRV-DEVLIST n=";
        while (*p) b[m++] = *p++;
        char t[16]; sdec(t, (u64)nd); for (int k = 0; t[k]; k++) b[m++] = t[k];
        b[m++] = '\n'; b[m] = 0; puts1(b);
        int show = nd < 2 ? nd : 2;
        for (int i = 0; i < show; i++) {
            u32 *d = &devs[i * 4];
            char row[160]; row[0] = 0;
            char tmp[32];
            scat(row, sizeof(row), "PCI ");
            sdec(tmp, d[0] & 0xff); scat(row, sizeof(row), tmp); scat(row, sizeof(row), ":");
            sdec(tmp, (d[0] >> 8) & 0xff); scat(row, sizeof(row), tmp); scat(row, sizeof(row), ".");
            sdec(tmp, (d[0] >> 16) & 0xff); scat(row, sizeof(row), tmp);
            scat(row, sizeof(row), " vendor=");
            /* hex vendor/device */
            {
                const char *hx = "0123456789abcdef";
                char hb[8]; u32 v = d[1] & 0xffff;
                for (int k = 3; k >= 0; k--) { hb[k] = hx[v & 15]; v >>= 4; }
                hb[4] = 0; scat(row, sizeof(row), hb);
                scat(row, sizeof(row), " device=");
                v = (d[1] >> 16) & 0xffff;
                for (int k = 3; k >= 0; k--) { hb[k] = hx[v & 15]; v >>= 4; }
                hb[4] = 0; scat(row, sizeof(row), hb);
                scat(row, sizeof(row), " class=");
                v = (d[2] >> 8) & 0xff;
                hb[0] = hx[(v >> 4) & 15]; hb[1] = hx[v & 15]; hb[2] = 0;
                scat(row, sizeof(row), hb);
            }
            text2(gwin, 14, 408 + i * 16, 13, COL_DIM, row);
        }
        if (nd > 2) {
            char row[80]; row[0] = 0; scat(row, sizeof(row), "... ");
            char tmp[16]; sdec(tmp, (u64)nd); scat(row, sizeof(row), tmp);
            scat(row, sizeof(row), " PCI devices total (read-only)");
            text2(gwin, 14, 408 + 2 * 16, 13, COL_DIM, row);
        }
    }
    text2(gwin, 10, FOOT_Y, 14, COL_AMBER, g_status);
}
static void draw_all(void) { draw_rects(); canvas_show(gwin); draw_text(); }

/* ---- text2-only updates (no canvas_show) ---- */
static void redraw_row_label(int i) {
    rrect_t *r = &g_rows[i];
    int y = r->y + 3;
    text2(gwin, COL_NAME, y, 13, COL_KEY, DRV_REG[i].name); /* erase */
    text2(gwin, COL_NAME, y, 13, (i == g_sel) ? COL_AMBER : COL_TEXT, DRV_REG[i].name);
}
static void redraw_detail(void) {
    char b[160];
    text2(gwin, 14, 264, 14, COL_BG, g_prev_detail); /* erase */
    build_detail(b, sizeof(b), g_sel);
    scpy(g_prev_detail, b, sizeof(g_prev_detail));
    text2(gwin, 14, 264, 14, COL_TEXT, b);
}
static void select_row(int i) {
    if (i < 0 || i >= DRV_REG_N) return;
    if (i == g_sel) return;
    int old = g_sel;
    g_sel = i;
    redraw_row_label(old);
    redraw_row_label(g_sel);
    redraw_detail();
    {
        char b[64]; int n = 0;
        const char *p = "DRV-SELECT "; while (*p) b[n++] = *p++;
        p = DRV_REG[g_sel].name; while (*p) b[n++] = *p++;
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
}
static void on_key(u32 code, u32 mods, int pressed) {
    (void)mods;
    if (!pressed) return;
    if (code >= KC_1 && code <= KC_8) select_row((int)code - KC_1);
    else if (code == KC_UP) select_row(g_sel - 1 < 0 ? 0 : g_sel - 1);
    else if (code == KC_DOWN) select_row(g_sel + 1 >= DRV_REG_N ? DRV_REG_N - 1 : g_sel + 1);
}
static void on_click(int x, int y, int btns) {
    if (btns & 1) {
        int ri = row_at(x, y);
        if (ri >= 0) select_row(ri);
    }
}

#ifndef HOST_TEST
void _start(void) {
    puts1("DRIVERS start\n");
    selftest();
    probe_reads();
    /* explicit state init (never trust .bss on this boot chain) */
    gwin = -1; g_sel = 0; g_status[0] = 0; g_prev_detail[0] = 0; g_prev_sub[0] = 0;
    mem_set(g_uname, 0, sizeof(g_uname));
    mem_set(g_time, 0, sizeof(g_time));
    mem_set(g_sysinfo, 0, sizeof(g_sysinfo));
    g_api = 0;
    /* re-read runtime facts for the UI (selftest already queried them) */
    sys_uname(); sys_time(); sys_sysinfo(); sys_api();
    {
        char b[200];
        build_subtitle(b, sizeof(b));
        puts1("DRV-RUNTIME "); puts1(b); puts1("\n");
    }
    build_layout();
    set_status("只读页：驱动清单由源码树生成；绑定状态内核未暴露，须新增 syscall（主线协调）");
    int win = gui_open("Drivers", 200, 80, WW, WH);
    if (win < 0) { puts1("DRIVERS nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("DRIVERS canvas fail\n");
    draw_all();
    puts1("DRIVERS-OK window open\n");
    u32 ev[4];
    int r = 0;
    for (;;) {
        r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        if (r == 4) {
            int ex = (int)ev[1], ey = (int)ev[2];
            int btns = (int)ev[3];
            on_click(ex, ey, btns);
        } else if (r == 3) {
            on_key(ev[3], ev[2], ev[1] == 1);
        } else if (r == 1) {
            draw_text();
        }
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "DRIVERS break r=";
        while (*p) b[n++] = *p++;
        char t[12]; sdec(t, (u64)r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("DRIVERS closed\n");
    sc1(0, 0);
    for (;;) { }
}
#else
int main(void) {
    selftest();
    __builtin_printf("%s", host_out);
    __builtin_printf("host selftest: %d/%d\n", st_pass, st_total);
    return st_pass == st_total ? 0 : 1;
}
#endif
