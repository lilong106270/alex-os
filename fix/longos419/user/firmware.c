/* firmware.c - C-5 固件更新器：接 install/UEFI 真实版本信息；无可刷固件时如实显示。
 *
 * 侦察结论（均已从源码核实，见 results/firmware-report.md §1）：
 *  - 当前系统版本是唯一真实可读的版本源：uname case 20 回 5 个串
 *    （"Alex OS" / "alexos" / "6.9" / "Alex OS 6.9 graphical" / "x86_64"），
 *    版本唯一来源是 src/version.h 的 LONGOS_VERSION "6.9"；API 级别与特性
 *    位走 api_query case 28（级别 1，特性位 0x1F）。
 *  - UEFI/OVMF 固件版本用户态读不到：无 SMBIOS/DMI/EFI 变量 syscall；
 *    hwinfo 的 PCI 快照只在内核内、只 dump 到串口；合成 /proc 与 /sys
 *    只接 LX open 路径，原生 open 读不到（C-4 已定案）。界面如实标
 *    「无数据」并写明原因，不编造版本号。
 *  - 构建标识（如 P11-fix27）同样读不到：发布标签未写入内核镜像
 *    （src/ 与 tools/build.py 全树无 "P11-fix27" 字串；version.h 只有
 *    "6.9"）；EFI 文件不在客机磁盘上——fs.c 的挂载策略保证 ESP 不会
 *    遮蔽数据卷，客机可见卷只有 ext2 数据盘。界面如实标「无数据」。
 *  - 系统更新检查走与 C-2 完全相同的真实机制：读 /SOFTWARE.CFG 的
 *    update_channel=（与 software.c 共享），取 <通道>/UPDATE.TXT，
 *    解析 ver/size/sha256，与 uname 版本做相等比较（ver_cmp 与 C-2
 *    同款：相等为最新、不同即报有新版本——比较是相等比较，不是语
 *    义版本比较，界面同时显示两个版本串，标签差异一目了然）。
 *    本应用不改通道（通道编辑归 C-2「软件和更新」）；未设置通道时
 *    如实提示去 C-2 设置。
 *  - 上次检查：树内无既有记录；本应用把每次检查的真实结果（RTC 时
 *    间、通道版本、结论）写进自有 /FIRMWARE.CFG，下次打开时读回显示。
 *  - 无固件刷写接口，故本应用不提供任何刷写按钮（只读页＋真实检查）。
 * 分层绘制铁律从第一行代码起执行：fill_rect 进画布 -> canvas_show ->
 * 全部 text2 在合成之后画；expose 只重画文字层、绝不调 canvas_show。
 * 开机自检走真实处理路径（uname/time/sysinfo/api/clock + 解析器 +
 * 几何），串口打印 FW-SELFTEST。启动后另做 3 路否定性探针（以正确
 * 寄存器口径 sc3(4,0,path,0) 试读 /sys/firmware、/proc/version、
 * /EFI/BOOT/BOOTX64.EFI，预期全部 -1，打印 FW-PROBE 标记）。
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
    if (n == 4) return -1; /* open: synth paths + ESP unreadable, like the guest */
    if (n == 45) return -1; /* http_get: no network in host test */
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

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_1 27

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
/* http_get: native case 45 (cap=rcx, url=rdx, out=rsi); cap<=16384, -1 on fail */
static int sys_http_get(const char *url, char *out, int cap) {
#ifdef HOST_TEST
    (void)url; (void)out; (void)cap; return -1;
#else
    return (int)sc3(45, (u64)cap, (u64)url, (u64)out);
#endif
}

/* ---- parsing helpers (pure logic, host-testable; same as software.c) ---- */
static int url_ok(const char *u) {
    if (!u || !u[0]) return 0;
    if (!seqn(u, "http://", 7)) return 0;
    if (slen(u) <= 7) return 0;
    return 1;
}
static int join_url(char *out, int cap, const char *base, const char *leaf) {
    int o = 0; while (base[o] && o + 1 < cap) { out[o] = base[o]; o++; }
    if (o > 0 && out[o - 1] == '/') o--;
    if (o + 1 + slen(leaf) >= cap) return 0;
    out[o++] = '/';
    int i = 0; while (leaf[i]) out[o++] = leaf[i++];
    out[o] = 0; return 1;
}
/* kv parse: "key=value" lines. Returns 1 if key found. */
static int kv_get(const char *text, const char *key, char *out, int cap) {
    int kl = slen(key);
    const char *p = text;
    while (*p) {
        const char *eol = p; while (*eol && *eol != '\n') eol++;
        if (seqn(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1;
            int n = 0;
            while (v + n < eol && v[n] != '\r' && v[n] != ' ' && n + 1 < cap) { out[n] = v[n]; n++; }
            out[n] = 0; return 1;
        }
        p = (*eol == '\n') ? eol + 1 : eol;
    }
    out[0] = 0; return 0;
}
static int kv_u64(const char *text, const char *key, u64 *out) {
    char b[24];
    if (!kv_get(text, key, b, sizeof(b))) return 0;
    if (!b[0]) return 0;
    u64 v = 0;
    for (int i = 0; b[i]; i++) {
        if (b[i] < '0' || b[i] > '9') return 0;
        v = v * 10 + (u64)(b[i] - '0');
    }
    *out = v; return 1;
}
/* version compare: 0 = equal, 1 = different, -1 = remote empty.
 * Equality-only: any difference reports "newer" (same as C-2). */
static int ver_cmp(const char *running, const char *remote) {
    if (!remote || !remote[0]) return -1;
    return seq(running, remote) ? 0 : 1;
}
/* /SOFTWARE.CFG: "update_channel=<url>" line (shared with software.c) */
static int swcfg_get_channel(const char *in, int inlen, char *out, int cap) {
    const char *key = "update_channel=";
    int kl = slen(key);
    const char *p = in; const char *end = in + inlen;
    while (p < end) {
        const char *eol = p; while (eol < end && *eol != '\n') eol++;
        if ((int)(eol - p) > kl && seqn(p, key, kl)) {
            const char *v = p + kl;
            int n = 0;
            while (v + n < eol && v[n] != '\r' && v[n] != ' ' && n + 1 < cap) { out[n] = v[n]; n++; }
            out[n] = 0; return 1;
        }
        p = (eol < end) ? eol + 1 : eol;
    }
    out[0] = 0; return 0;
}

/* ---- /FIRMWARE.CFG record (app-owned last-check record) ----
 * last_check=2026-12-07T02:30:00 (ISO with T: kv_get stops values at space)
 * last_ver=6.9-P11-fix99
 * last_state=1 (latest) | 2 (newer) | 9 (failed) */
static void format_time(char *b, int cap) {
    /* g_time: y, mo, d, h, mi, s -> "YYYY-MM-DDTHH:MM:SS" */
    char tmp[32]; int o = 0;
    sdec(tmp, g_time[0]); for (int i = 0; tmp[i]; i++) b[o++] = tmp[i];
    b[o++] = '-';
    if (g_time[1] < 10) b[o++] = '0'; sdec(tmp, g_time[1]); for (int i = 0; tmp[i]; i++) b[o++] = tmp[i];
    b[o++] = '-';
    if (g_time[2] < 10) b[o++] = '0'; sdec(tmp, g_time[2]); for (int i = 0; tmp[i]; i++) b[o++] = tmp[i];
    b[o++] = 'T';
    if (g_time[3] < 10) b[o++] = '0'; sdec(tmp, g_time[3]); for (int i = 0; tmp[i]; i++) b[o++] = tmp[i];
    b[o++] = ':';
    if (g_time[4] < 10) b[o++] = '0'; sdec(tmp, g_time[4]); for (int i = 0; tmp[i]; i++) b[o++] = tmp[i];
    b[o++] = ':';
    if (g_time[5] < 10) b[o++] = '0'; sdec(tmp, g_time[5]); for (int i = 0; tmp[i]; i++) b[o++] = tmp[i];
    b[o] = 0;
    (void)cap;
}
static int build_fwcfg(char *out, int cap, const char *tstr, const char *ver, int state) {
    out[0] = 0;
    scat(out, cap, "last_check="); scat(out, cap, tstr); scat(out, cap, "\n");
    scat(out, cap, "last_ver="); scat(out, cap, ver); scat(out, cap, "\n");
    scat(out, cap, "last_state="); { char nb[8]; sdec(nb, (u64)state); scat(out, cap, nb); }
    scat(out, cap, "\n");
    return slen(out);
}
static int parse_fwcfg(const char *in, char *tstr, int tcap, char *ver, int vcap, int *state) {
    char b[64];
    tstr[0] = 0; ver[0] = 0; *state = 0;
    if (!kv_get(in, "last_check", b, sizeof(b)) || !b[0]) return 0;
    scpy(tstr, b, tcap);
    if (kv_get(in, "last_ver", b, sizeof(b))) scpy(ver, b, vcap);
    u64 st = 0;
    if (!kv_u64(in, "last_state", &st)) return 0;
    if (st != 1 && st != 2 && st != 9) return 0;
    *state = (int)st;
    return 1;
}
static const char *state_text(int st) {
    if (st == 1) return "已是最新版本";
    if (st == 2) return "有新版本";
    if (st == 9) return "检查失败";
    return "（尚未检查）";
}

/* ---- layout (single source of truth for UI + self-test) ---- */
#define WW 640
#define WH 504
#define CH 480 /* content height = window height - 24 */
#define SEC1_Y 76
#define ROW1_Y0 96
#define SEC2_Y 186
#define ROW2_Y0 206
#define SEC3_Y 280
#define ROW3_Y0 300
#define BTN_X 10
#define BTN_Y 348
#define BTN_W 140
#define BTN_H 24
#define SEC4_Y 394
#define ROW4_Y 414
#define FOOT_Y 448

#define CHAN_CAP 192
static char g_channel[CHAN_CAP];
static int g_channel_set;
static char g_upd_ver[64];
static char g_upd_sha[80];
static u64 g_upd_size;
static int g_upd_state;      /* 0 none, 1 latest, 2 newer, -1 failed/no-ver */
static char g_result[160];
static char g_fetch_buf[4096];
static char g_last_time[32];
static char g_last_ver[64];
static int g_last_state;     /* 0 none, 1 latest, 2 newer, 9 failed */
static char g_status[160];

static int in_button(int x, int y) {
    return x >= BTN_X && x < BTN_X + BTN_W && y >= BTN_Y && y < BTN_Y + BTN_H;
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
static void build_last_line(char *b, int cap) {
    b[0] = 0;
    if (g_last_state == 0) { scat(b, cap, "无记录（本应用尚未做过检查）"); return; }
    scat(b, cap, g_last_time);
    scat(b, cap, " · 版本 ");
    scat(b, cap, g_last_ver[0] ? g_last_ver : "（无）");
    scat(b, cap, " · ");
    scat(b, cap, state_text(g_last_state));
}
static void set_status(const char *s) { scpy(g_status, s, sizeof(g_status)); puts1("FW-STATUS "); puts1(s); puts1("\n"); }

/* ---- self-test (pure logic + real syscalls; host + guest same count) ---- */
static int st_pass, st_total;
static void st_check(int ok, const char *name) {
    st_total++;
    if (ok) st_pass++;
    else { puts1("FW-SELFTEST FAIL "); puts1(name); puts1("\n"); }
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
    /* UPDATE.TXT parsing (same fixtures as software.c) */
    {
        char b[80]; u64 v = 0;
        st_check(kv_u64("size=12345\nsha256=abcdef\nver=6.9-P11-fix99\n", "size", &v) && v == 12345, "kv-size");
        st_check(kv_get("size=12345\nsha256=abcdef\nver=6.9-P11-fix99\n", "sha256", b, sizeof(b)) && seq(b, "abcdef"), "kv-sha");
        st_check(kv_get("size=12345\nsha256=abcdef\nver=6.9-P11-fix99\n", "ver", b, sizeof(b)) && seq(b, "6.9-P11-fix99"), "kv-ver");
        st_check(!kv_get("size=12345\n", "ver", b, sizeof(b)), "kv-missing");
        st_check(!kv_u64("size=abc\n", "size", &v), "kv-badsize");
        st_check(ver_cmp("6.9", "6.9") == 0, "vercmp-eq");
        st_check(ver_cmp("6.9", "6.9-P11-fix99") == 1, "vercmp-diff");
        st_check(ver_cmp("6.9", "") == -1, "vercmp-empty");
    }
    /* channel parsing (/SOFTWARE.CFG, shared with software.c) */
    {
        char b[CHAN_CAP];
        st_check(swcfg_get_channel("update_channel=http://h:8123\n", 29, b, sizeof(b)) && seq(b, "http://h:8123"), "swc-get");
        st_check(!swcfg_get_channel("foo=1\n", 6, b, sizeof(b)), "swc-get-absent");
        st_check(swcfg_get_channel("update_channel=http://h:8123\r\n", 31, b, sizeof(b)) && seq(b, "http://h:8123"), "swc-get-cr");
    }
    /* /FIRMWARE.CFG record parsing */
    {
        char t[32], v[64]; int st = 0;
        st_check(parse_fwcfg("last_check=2026-12-07T02:30:00\nlast_ver=6.9-P11-fix99\nlast_state=2\n", t, sizeof(t), v, sizeof(v), &st)
            && seq(t, "2026-12-07T02:30:00") && seq(v, "6.9-P11-fix99") && st == 2, "fwrec-parse");
        st_check(!parse_fwcfg("", t, sizeof(t), v, sizeof(v), &st), "fwrec-absent");
        st_check(!parse_fwcfg("last_check=2026-12-07T02:30:00\nlast_ver=6.9\nlast_state=5\n", t, sizeof(t), v, sizeof(v), &st), "fwrec-bad-state");
        {
            char ft[32];
            format_time(ft, sizeof(ft));
            /* guest RTC is UTC while the host stub is canned CST: assert
             * the ISO shape, not a fixed wall-clock value. */
            st_check(slen(ft) == 19 && ft[4] == '-' && ft[7] == '-' && ft[10] == 'T'
                && ft[13] == ':' && ft[16] == ':', "fwrec-time");
        }
    }
    /* geometry */
    {
        int inb = 1;
        if (SEC1_Y < 0 || ROW1_Y0 + 4 * 16 + 13 > SEC2_Y) inb = 0;
        if (SEC2_Y < 0 || ROW2_Y0 + 3 * 16 + 13 > SEC3_Y) inb = 0;
        if (SEC3_Y < 0 || BTN_Y + BTN_H > SEC4_Y) inb = 0;
        if (ROW4_Y + 13 > FOOT_Y || FOOT_Y + 14 > CH) inb = 0;
        if (BTN_X < 0 || BTN_X + BTN_W > WW) inb = 0;
        st_check(inb, "geom-bounds");
        st_check(SEC1_Y < SEC2_Y && SEC2_Y < SEC3_Y && SEC3_Y < SEC4_Y && SEC4_Y < FOOT_Y, "geom-sections");
        st_check(in_button(BTN_X + 10, BTN_Y + 10), "geom-btn-hit");
        st_check(!in_button(BTN_X + BTN_W + 10, BTN_Y + 10) && !in_button(BTN_X + 10, BTN_Y + BTN_H + 10), "geom-btn-miss");
    }
    /* subtitle carries the runtime facts */
    {
        char b[200];
        build_subtitle(b, sizeof(b));
        st_check(contains(b, "Alex OS 6.9") && contains(b, "MB"), "subtitle-facts");
    }
    {
        char num[16]; sdec(num, (u64)st_pass);
        puts1("FW-SELFTEST PASS "); puts1(num); puts1("/"); sdec(num, (u64)st_total); puts1(num); puts1("\n");
    }
}

/* ---- negative probe: firmware version files must be unreadable ----
 * Correct register usage (sc3(4,0,path,0) = open path in rdx, flags in rsi).
 * Expected rc < 0 for all three; the markers are the runtime evidence. */
static void probe_reads(void) {
    static const char *paths[3] = {
        "/sys/firmware", "/proc/version", "/EFI/BOOT/BOOTX64.EFI"
    };
    for (int i = 0; i < 3; i++) {
        int fd = file_open_ro(paths[i]);
        char b[160]; int n = 0;
        const char *p = "FW-PROBE "; while (*p) b[n++] = *p++;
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

/* ---- data loading ---- */
static void load_channel(void) {
    char b[512];
    int n = read_file_all("/SOFTWARE.CFG", b, sizeof(b) - 1);
    g_channel_set = 0; g_channel[0] = 0;
    if (n < 0) return;
    b[n] = 0;
    if (swcfg_get_channel(b, n, g_channel, sizeof(g_channel))) g_channel_set = 1;
    puts1("FW-LOAD channel="); puts1(g_channel_set ? g_channel : "(none)"); puts1("\n");
}
static void load_last(void) {
    char b[256];
    int n = read_file_all("/FIRMWARE.CFG", b, sizeof(b) - 1);
    g_last_state = 0; g_last_time[0] = 0; g_last_ver[0] = 0;
    if (n < 0) { puts1("FW-LOAD last=(none)\n"); return; }
    b[n] = 0;
    if (parse_fwcfg(b, g_last_time, sizeof(g_last_time), g_last_ver, sizeof(g_last_ver), &g_last_state)) {
        puts1("FW-LOAD last="); puts1(g_last_time); puts1(" ver="); puts1(g_last_ver); puts1(" state=");
        { char nb[8]; sdec(nb, (u64)g_last_state); puts1(nb); }
        puts1("\n");
    } else {
        g_last_state = 0; g_last_time[0] = 0; g_last_ver[0] = 0;
        puts1("FW-LOAD last=(unparsable)\n");
    }
}
static void save_record(void) {
    sys_time();
    char tstr[32];
    format_time(tstr, sizeof(tstr));
    char out[160];
    int state = g_upd_state < 0 ? 9 : g_upd_state;
    int m = build_fwcfg(out, sizeof(out), tstr, g_upd_ver, state);
    if (write_file_all("/FIRMWARE.CFG", out, m) < 0) {
        puts1("FW-RECORD-SAVE FAIL\n");
        return;
    }
    g_last_state = state;
    scpy(g_last_time, tstr, sizeof(g_last_time));
    scpy(g_last_ver, g_upd_ver, sizeof(g_last_ver));
    puts1("FW-RECORD-SAVED "); puts1(tstr); puts1(" state="); { char nb[8]; sdec(nb, (u64)state); puts1(nb); } puts1("\n");
}

/* check system update: fetch <channel>/UPDATE.TXT, compare ver with uname.
 * Same mechanism as software.c do_check_update; the caller repaints. */
static void do_check_update(void);
static void draw_text(void);
static void do_check_update(void) {
    if (!g_channel_set || !url_ok(g_channel)) { set_status("未设置更新通道：请到「软件和更新」设置"); return; }
    char url[CHAN_CAP + 16];
    if (!join_url(url, sizeof(url), g_channel, "UPDATE.TXT")) { set_status("通道地址过长"); return; }
    set_status("正在检查更新…");
    draw_text();
    int n = sys_http_get(url, g_fetch_buf, 4096);
    if (n < 0) {
        g_upd_state = -1; g_upd_ver[0] = 0; g_upd_sha[0] = 0; g_upd_size = 0;
        scpy(g_result, "检查失败：网络或通道不可达", sizeof(g_result));
        puts1("FW-UPDATE-CHECK FAIL\n");
        save_record();
        set_status("检查更新失败");
        return;
    }
    g_fetch_buf[n] = 0;
    u64 sz = 0;
    kv_u64(g_fetch_buf, "size", &sz);
    kv_get(g_fetch_buf, "sha256", g_upd_sha, sizeof(g_upd_sha));
    if (!kv_get(g_fetch_buf, "ver", g_upd_ver, sizeof(g_upd_ver))) g_upd_ver[0] = 0;
    g_upd_size = sz;
    int c = ver_cmp(g_uname + 64, g_upd_ver);
    if (c == 0) { g_upd_state = 1; scpy(g_result, "已是最新版本", sizeof(g_result)); }
    else if (c == 1) { g_upd_state = 2; scpy(g_result, "有新版本：", sizeof(g_result)); scat(g_result, sizeof(g_result), g_upd_ver); }
    else { g_upd_state = -1; scpy(g_result, "通道无版本信息", sizeof(g_result)); }
    puts1("FW-UPDATE-CHECK ver="); puts1(g_upd_ver); puts1(" size="); { char nb[24]; sdec(nb, g_upd_size); puts1(nb); }
    puts1(" state="); { char nb[8]; sdec(nb, (u64)(g_upd_state < 0 ? 9 : g_upd_state)); puts1(nb); } puts1("\n");
    save_record();
    set_status("检查完成");
}

/* ---- GUI (native syscalls 40/80-84/44; layered drawing) ---- */
#define COL_BG 0x141C26u
#define COL_PANEL 0x1B2530u
#define COL_BTN 0x2E3947u
#define COL_TEXT 0xF2F5F7u
#define COL_DIM 0x9FB6C2u
#define COL_AMBER 0xD4A017u
#define COL_BORDER 0x5B7A99u

static int gwin;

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
    fill_rect(0, 180, WW, 2, COL_BORDER);
    fill_rect(0, 274, WW, 2, COL_BORDER);
    fill_rect(0, 388, WW, 2, COL_BORDER);
    fill_rect(BTN_X, BTN_Y, BTN_W, BTN_H, COL_BTN);
    fill_rect(BTN_X, BTN_Y, BTN_W, 2, COL_BORDER);
    fill_rect(BTN_X, BTN_Y + BTN_H - 2, BTN_W, 2, COL_BORDER);
}
static void draw_text(void) {
    char b[240];
    text2(gwin, 10, 6, 16, COL_TEXT, "固件更新器");
    { char t[64]; t[0] = 0; scat(t, sizeof(t), g_uname); scat(t, sizeof(t), " "); scat(t, sizeof(t), g_uname + 64); scat(t, sizeof(t), " · API "); char nb[8]; sdec(nb, g_api >> 32); scat(t, sizeof(t), nb); text2(gwin, 420, 8, 14, COL_DIM, t); }
    build_subtitle(b, sizeof(b));
    text2(gwin, 10, 28, 13, COL_DIM, b);
    /* section 1: current system version (uname, real) */
    text2(gwin, 10, SEC1_Y, 14, COL_TEXT, "当前系统版本");
    text2(gwin, 14, ROW1_Y0 + 0 * 16, 13, COL_DIM, "系统名称：");
    text2(gwin, 150, ROW1_Y0 + 0 * 16, 13, COL_TEXT, g_uname);
    text2(gwin, 14, ROW1_Y0 + 1 * 16, 13, COL_DIM, "版本：");
    text2(gwin, 150, ROW1_Y0 + 1 * 16, 13, COL_TEXT, g_uname + 64);
    text2(gwin, 14, ROW1_Y0 + 2 * 16, 13, COL_DIM, "版本串：");
    text2(gwin, 150, ROW1_Y0 + 2 * 16, 13, COL_TEXT, g_uname + 96);
    text2(gwin, 14, ROW1_Y0 + 3 * 16, 13, COL_DIM, "架构：");
    text2(gwin, 150, ROW1_Y0 + 3 * 16, 13, COL_TEXT, g_uname + 128);
    text2(gwin, 14, ROW1_Y0 + 4 * 16, 13, COL_DIM, "主机名：");
    text2(gwin, 150, ROW1_Y0 + 4 * 16, 13, COL_TEXT, g_uname + 32);
    /* section 2: firmware version (honest no-data) */
    text2(gwin, 10, SEC2_Y, 14, COL_TEXT, "固件版本");
    text2(gwin, 14, ROW2_Y0 + 0 * 16, 13, COL_DIM, "UEFI / OVMF 固件版本：无数据");
    text2(gwin, 14, ROW2_Y0 + 1 * 16, 13, COL_DIM, "原因：用户态无接口读取 UEFI/SMBIOS 版本");
    text2(gwin, 14, ROW2_Y0 + 2 * 16, 13, COL_DIM, "构建标识（如 P11-fix27）：无数据");
    text2(gwin, 14, ROW2_Y0 + 3 * 16, 13, COL_DIM, "原因：发布标签未写入内核镜像；运行中的内核只知道版本 6.9");
    /* section 3: system update (real channel + real check) */
    text2(gwin, 10, SEC3_Y, 14, COL_TEXT, "系统更新");
    b[0] = 0; scat(b, sizeof(b), "更新通道：");
    scat(b, sizeof(b), g_channel_set ? g_channel : "未设置（请到「软件和更新」设置）");
    text2(gwin, 14, ROW3_Y0 + 0 * 16, 13, COL_DIM, b);
    b[0] = 0; scat(b, sizeof(b), "检查结果："); scat(b, sizeof(b), g_result);
    text2(gwin, 14, ROW3_Y0 + 1 * 16, 13, COL_TEXT, b);
    b[0] = 0;
    if (g_upd_state == 0) {
        scat(b, sizeof(b), "通道版本：（尚未检查）");
    } else {
        char nb[24];
        scat(b, sizeof(b), "通道版本：");
        scat(b, sizeof(b), g_upd_ver[0] ? g_upd_ver : "（无）");
        scat(b, sizeof(b), " · 大小：");
        sdec(nb, g_upd_size); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), " · sha256：");
        if (g_upd_sha[0]) {
            char hx[20]; int i = 0;
            while (i < 16 && g_upd_sha[i]) { hx[i] = g_upd_sha[i]; i++; }
            hx[i] = 0; scat(b, sizeof(b), hx); scat(b, sizeof(b), "...");
        } else scat(b, sizeof(b), "（无）");
    }
    text2(gwin, 14, ROW3_Y0 + 2 * 16, 13, COL_DIM, b);
    text2(gwin, 24, BTN_Y + 5, 13, COL_TEXT, "检查更新（键 1）");
    /* section 4: last check (app-owned record) */
    text2(gwin, 10, SEC4_Y, 14, COL_TEXT, "上次检查");
    build_last_line(b, sizeof(b));
    text2(gwin, 14, ROW4_Y, 13, COL_DIM, b);
    /* footer = status line */
    text2(gwin, 10, FOOT_Y, 14, COL_AMBER, g_status);
}
static void draw_all(void) { draw_rects(); canvas_show(gwin); draw_text(); }

static void on_key(u32 code, u32 mods, int pressed) {
    (void)mods;
    if (!pressed) return;
    if (code == KC_1) { do_check_update(); draw_text(); }
}
static void on_click(int x, int y, int btns) {
    if (btns & 1) {
        if (in_button(x, y)) { do_check_update(); draw_text(); }
    }
}

#ifndef HOST_TEST
void _start(void) {
    puts1("FIRMWARE start\n");
    selftest();
    probe_reads();
    /* explicit state init (never trust .bss on this boot chain) */
    gwin = -1;
    g_channel_set = 0; g_channel[0] = 0;
    g_upd_ver[0] = 0; g_upd_sha[0] = 0; g_upd_size = 0; g_upd_state = 0;
    g_result[0] = 0; g_last_time[0] = 0; g_last_ver[0] = 0; g_last_state = 0;
    g_status[0] = 0;
    mem_set(g_uname, 0, sizeof(g_uname));
    mem_set(g_time, 0, sizeof(g_time));
    mem_set(g_sysinfo, 0, sizeof(g_sysinfo));
    g_api = 0;
    /* re-read runtime facts for the UI (selftest already queried them) */
    sys_uname(); sys_time(); sys_sysinfo(); sys_api();
    scpy(g_result, "（尚未检查）", sizeof(g_result));
    load_channel();
    load_last();
    {
        char b[200];
        build_subtitle(b, sizeof(b));
        puts1("FW-RUNTIME "); puts1(b); puts1("\n");
    }
    set_status("只读页：无固件刷写接口；系统更新走在线更新器");
    int win = gui_open("Firmware", 200, 80, WW, WH);
    if (win < 0) { puts1("FIRMWARE nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("FIRMWARE canvas fail\n");
    draw_all();
    puts1("FIRMWARE-OK window open\n");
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
        const char *p = "FIRMWARE break r=";
        while (*p) b[n++] = *p++;
        char t[12]; sdec(t, (u64)r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("FIRMWARE closed\n");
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
