/* Advanced network configuration (C-7) - native desktop app.
 *
 * Recon (all verified in-tree, 2026-12-07):
 * - O38 landed static/DHCP: /NET.CFG, plain text, one key per line
 *   ("ip a.b.c.d" / "mask" / "gw" / "dns", dns line omitted when 0).
 *   Written by ush `net set <ip> <mask> <gw> [dns]` (net_cfg_save,
 *   src/net.c), applied at boot by net_cfg_apply() (src/kernel.c:174,
 *   "manual /NET.CFG beats the boot DHCP result"); `net dhcp` deletes
 *   the file (net_cfg_clear -> vfs_unlink). Boot DHCP runs up to 3
 *   rounds (gaps ~1s/2s/4s); no reply -> static fallback (10.0.2.15
 *   under QEMU user networking). No /NET.CFG == DHCP mode.
 * - DNS: /SYS.CFG `dns=` key, applied once at desktop load
 *   (desktop.c cfg_load -> net_set_dns); Settings network page preset
 *   cycle (O26, desktop.c settings_page==2): 10.0.2.3 / 223.5.5.5 /
 *   8.8.8.8 / 1.1.1.1, click -> net_set_dns + cfg_save (live + saved).
 *   This app cannot call net_set_dns (no userland syscall for it):
 *   DNS edits here write the file only and take effect at the next
 *   desktop load. The Settings page can overwrite them (it rewrites
 *   /SYS.CFG from its in-memory values); the UI says so.
 * - Connectivity: case 67 dns_resolve (name rcx, out_ip rdx -> 0/-1)
 *   and case 45 http_get (cap rcx, url rdx, out rsi), reusing the
 *   /SOFTWARE.CFG update_channel (C-2) to fetch UPDATE.TXT.
 * - What userland CANNOT read (negative probes at startup, rc=-1):
 *   live IP / gateway / netmask / NIC kind (net_my_ip etc. are
 *   kernel-internal; the native syscall table ends at case 84 and
 *   has no network-info item; the Settings network page shows them
 *   because desktop.c is kernel code), /proc/net/dev and
 *   /sys/class/net/eth0/address (synthetic files only serve the LX
 *   open path). DHCP renew (net_dhcp_renew) is kernel-internal, only
 *   ush `net dhcp` triggers it. Wi-Fi: subsystem exists (src/wifi.c
 *   + ath5k, registered at boot) but has no userland interface, and
 *   QEMU q35 has no wireless hardware. VPN / bridging: no subsystem
 *   anywhere in the tree. All of these are shown as honest no-data.
 *
 * Layered drawing (logs rule): fill_rect into canvas -> canvas_show
 * -> text2 on top; expose repaints text only, never canvas_show.
 * Window (200,80) 640x552 (WH+24 rule: client height = WH-24).
 * Explicit state init in _start (never trust .bss on this boot chain).
 */
typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long i64;

#ifdef HOST_TEST
#include <stdio.h>
static char host_out[16000];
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
        o[0] = 2026; o[1] = 12; o[2] = 7; o[3] = 4; o[4] = 30; o[5] = 0;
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
    if (n == 67) return -1; /* dns_resolve: no network in host test */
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
#define KC_A 1
#define KC_Z 26
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_4 30
#define KC_5 31
#define KC_6 32
#define KC_7 33
#define KC_8 34
#define KC_9 35
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_MINUS 42
#define KC_DOT 51

/* ---- runtime queries (native syscalls, verified in src/process.c) ---- */
static char g_uname[160];   /* 5 x 32: sysname, host, release, version, machine */
static u32 g_time[6];       /* y, mo, d, h, mi, s (RTC) */
static u64 g_sysinfo[4];    /* total, free, uptime ticks, procs */
static u64 g_api;           /* (level << 32) | feature bits */
static int sys_uname(void) { return (int)sc2(20, 0, (u64)g_uname); }
static int sys_time(void) { return (int)sc2(21, 0, (u64)g_time); }
static int sys_sysinfo(void) { return (int)sc2(22, (u64)0, (u64)g_sysinfo); }
static int sys_api(void) { g_api = (u64)sc2(28, 0, 0); return 0; }
static u64 sys_clock_ms(void) { return (u64)sc1(56, 0); }

/* ---- file I/O (native syscalls; open takes path in rdx, flags in rsi) ---- */
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_open_w(const char *path) { return (int)sc3(4, 0, (u64)path, 0x241); } /* O_WRONLY|O_CREAT|O_TRUNC */
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_write(int fd, const u8 *buf, int len) { return (int)sc3(1, (u64)fd, (u64)buf, (u64)len); }
static void file_close(int fd) { sc1(6, (u64)fd); }
static int sys_unlink(const char *path) { return (int)sc2(14, 0, (u64)path); } /* case 14, path in rdx */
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
/* dns_resolve: native case 67 (name rcx, out_ip rdx) -> 0/-1 */
static int sys_dns_resolve(const char *name, u32 *out_ip) {
#ifdef HOST_TEST
    (void)name; (void)out_ip; return -1;
#else
    return (int)sc2(67, (u64)name, (u64)out_ip);
#endif
}
/* http_get: native case 45 (cap=rcx, url=rdx, out=rsi); cap<=16384, -1 on fail */
static int sys_http_get(const char *url, char *out, int cap) {
#ifdef HOST_TEST
    (void)url; (void)out; (void)cap; return -1;
#else
    return (int)sc3(45, (u64)cap, (u64)url, (u64)out);
#endif
}

/* ---- parsing helpers (pure logic, host-testable) ---- */
/* IPv4 dotted quad -> 4 octets. Strict: exactly 4 decimal octets,
 * 0..255 each, nothing else (no spaces, no trailing dot). */
static int parse_ipv4(const char *s, u8 out[4]) {
    if (!s || !s[0]) return 0;
    int oct = 0, val = 0, digits = 0;
    for (int i = 0; ; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            val = val * 10 + (c - '0');
            if (val > 255) return 0;
            digits++;
            if (digits > 3) return 0;
        } else if (c == '.' || c == 0) {
            if (!digits) return 0;
            out[oct++] = (u8)val;
            if (oct > 4) return 0;
            if (c == 0) break;
            val = 0; digits = 0;
        } else return 0;
    }
    return oct == 4;
}
static void format_ipv4(char *out, const u8 ip[4]) {
    int o = 0;
    for (int k = 0; k < 4; k++) {
        char t[8]; sdec(t, ip[k]);
        for (int i = 0; t[i]; i++) out[o++] = t[i];
        if (k < 3) out[o++] = '.';
    }
    out[o] = 0;
}
/* "key=value" line lookup (value up to \n or \r). Returns 1 if found. */
static int kv_get(const char *in, const char *key, char *out, int cap) {
    int kn = slen(key);
    const char *p = in;
    while (*p) {
        if (seqn(p, key, kn) && p[kn] == '=') {
            const char *v = p + kn + 1;
            int i = 0;
            while (v[i] && v[i] != '\n' && v[i] != '\r' && i < cap - 1) { out[i] = v[i]; i++; }
            out[i] = 0;
            return 1;
        }
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    out[0] = 0;
    return 0;
}
static int kv_u64(const char *in, const char *key, u64 *out) {
    char b[24];
    if (!kv_get(in, key, b, sizeof(b)) || !b[0]) return 0;
    u64 v = 0;
    for (int i = 0; b[i]; i++) {
        if (b[i] < '0' || b[i] > '9') return 0;
        v = v * 10 + (u64)(b[i] - '0');
    }
    *out = v;
    return 1;
}
/* /SOFTWARE.CFG channel: same "update_channel=<url>" line as software.c */
static int swcfg_get_channel(const char *in, int inlen, char *out, int cap) {
    (void)inlen;
    return kv_get(in, "update_channel", out, cap);
}
static int join_url(char *out, int cap, const char *base, const char *leaf) {
    int o = 0; while (base[o] && o + 1 < cap) { out[o] = base[o]; o++; }
    if (o > 0 && out[o - 1] == '/') o--;
    if (o + 1 + slen(leaf) >= cap) return 0;
    out[o++] = '/';
    int i = 0; while (leaf[i]) out[o++] = leaf[i++];
    out[o] = 0; return 1;
}
/* "key value" line lookup (space-separated, the /NET.CFG dialect). */
static int kv_sp_get(const char *in, const char *key, char *out, int cap) {
    int kn = slen(key);
    const char *p = in;
    while (*p) {
        if (seqn(p, key, kn) && p[kn] == ' ') {
            const char *v = p + kn + 1;
            int i = 0;
            while (v[i] && v[i] != '\n' && v[i] != '\r' && i < cap - 1) { out[i] = v[i]; i++; }
            out[i] = 0;
            return 1;
        }
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    out[0] = 0;
    return 0;
}
/* /NET.CFG parse: keys "ip", "mask", "gw", "dns" (one per line, like
 * net_cfg_apply in src/net.c: tolerates \r, spaces, unknown lines). */
static int parse_netcfg(const char *in, char *ip, int ipcap, char *mask, int maskcap,
                        char *gw, int gwcap, char *dns, int dnscap) {
    ip[0] = 0; mask[0] = 0; gw[0] = 0; dns[0] = 0;
    if (!kv_sp_get(in, "ip", ip, ipcap) || !ip[0]) return 0;
    kv_sp_get(in, "mask", mask, maskcap);
    kv_sp_get(in, "gw", gw, gwcap);
    kv_sp_get(in, "dns", dns, dnscap);
    return 1;
}
/* /NET.CFG build: byte-identical to net_cfg_save (src/net.c): the dns
 * line is omitted when dns is empty. */
static int build_netcfg(char *out, int cap, const char *ip, const char *mask,
                        const char *gw, const char *dns) {
    out[0] = 0;
    scat(out, cap, "ip "); scat(out, cap, ip); scat(out, cap, "\n");
    scat(out, cap, "mask "); scat(out, cap, mask); scat(out, cap, "\n");
    scat(out, cap, "gw "); scat(out, cap, gw); scat(out, cap, "\n");
    if (dns && dns[0]) { scat(out, cap, "dns "); scat(out, cap, dns); scat(out, cap, "\n"); }
    return slen(out);
}
/* /SYS.CFG string key get/set (preserves other keys; appends if absent;
 * keeps the line ending of the replaced line). */
static int syscfg_get_str(const char *in, const char *key, char *out, int cap) {
    return kv_get(in, key, out, cap);
}
static int syscfg_set_str(const char *in, int inlen, const char *key, const char *val,
                          char *out, int cap) {
    int kn = slen(key);
    int p = 0, found = 0;
    out[0] = 0;
    while (p < inlen && in[p]) {
        int ls = p;
        while (p < inlen && in[p] != '\n') p++;
        int le = p; /* end of line content (excl \n) */
        if (le > ls && in[le - 1] == '\r') le--;
        if (le - ls > kn && seqn(in + ls, key, kn) && in[ls + kn] == '=') {
            /* replace this line, keep its ending (\r\n or \n) */
            found = 1;
            if (slen(out) + kn + 1 + slen(val) + 2 >= cap) return -1;
            scat(out, cap, key); scat(out, cap, "="); scat(out, cap, val);
            if (le < p && in[le] == '\r') scat(out, cap, "\r");
            scat(out, cap, "\n");
        } else {
            if (slen(out) + (p - ls) + 1 >= cap) return -1;
            int n = slen(out);
            for (int i = ls; i < p; i++) out[n++] = in[i];
            out[n] = 0;
            scat(out, cap, "\n");
        }
        if (p < inlen && in[p] == '\n') p++;
    }
    if (!found) {
        if (slen(out) + kn + 1 + slen(val) + 1 >= cap) return -1;
        scat(out, cap, key); scat(out, cap, "="); scat(out, cap, val); scat(out, cap, "\n");
    }
    return slen(out);
}
/* /NETWORK.CFG test record: last_check/last_host/last_dns/last_http/last_ver */
static int build_netrec(char *out, int cap, const char *tstr, const char *host,
                        const char *dns, int http_bytes, const char *ver) {
    out[0] = 0;
    scat(out, cap, "last_check="); scat(out, cap, tstr); scat(out, cap, "\n");
    scat(out, cap, "last_host="); scat(out, cap, host); scat(out, cap, "\n");
    scat(out, cap, "last_dns="); scat(out, cap, dns); scat(out, cap, "\n");
    scat(out, cap, "last_http=");
    if (http_bytes < 0) scat(out, cap, "-1");
    else { char nb[16]; sdec(nb, (u64)http_bytes); scat(out, cap, nb); }
    scat(out, cap, "\n");
    scat(out, cap, "last_ver="); scat(out, cap, ver); scat(out, cap, "\n");
    return slen(out);
}
static int parse_netrec(const char *in, char *tstr, int tcap, char *host, int hcap,
                        char *dns, int dcap, int *http_bytes, char *ver, int vcap) {
    tstr[0] = 0; host[0] = 0; dns[0] = 0; ver[0] = 0; *http_bytes = -1;
    if (!kv_get(in, "last_check", tstr, tcap) || !tstr[0]) return 0;
    kv_get(in, "last_host", host, hcap);
    kv_get(in, "last_dns", dns, dcap);
    u64 hb = 0;
    if (kv_u64(in, "last_http", &hb)) *http_bytes = (int)hb;
    kv_get(in, "last_ver", ver, vcap);
    return 1;
}
static void format_time(char *out, int cap) {
    /* g_time: y, mo, d, h, mi, s -> "YYYY-MM-DDTHH:MM:SS" */
    char nb[8];
    out[0] = 0;
    sdec(nb, g_time[0]); scat(out, cap, nb); scat(out, cap, "-");
    if (g_time[1] < 10) scat(out, cap, "0");
    sdec(nb, g_time[1]); scat(out, cap, nb); scat(out, cap, "-");
    if (g_time[2] < 10) scat(out, cap, "0");
    sdec(nb, g_time[2]); scat(out, cap, nb); scat(out, cap, "T");
    if (g_time[3] < 10) scat(out, cap, "0");
    sdec(nb, g_time[3]); scat(out, cap, nb); scat(out, cap, ":");
    if (g_time[4] < 10) scat(out, cap, "0");
    sdec(nb, g_time[4]); scat(out, cap, nb); scat(out, cap, ":");
    if (g_time[5] < 10) scat(out, cap, "0");
    sdec(nb, g_time[5]); scat(out, cap, nb);
}

/* ---- state ---- */
#define IP_CAP 20
#define CHAN_CAP 192
static int g_manual;            /* /NET.CFG present */
static char g_net_ip[IP_CAP], g_net_mask[IP_CAP], g_net_gw[IP_CAP], g_net_dns[IP_CAP];
static char g_dns_cfg[IP_CAP];  /* /SYS.CFG dns= */
static int g_dns_set;
static char g_channel[CHAN_CAP];
static int g_channel_set;
static char g_dns_test[96];     /* DNS test result line */
static char g_http_test[96];    /* HTTP test result line */
static char g_last_time[32], g_last_host[64], g_last_dns[IP_CAP], g_last_ver[64];
static int g_last_http;         /* bytes, -1 = failed/none */
static int g_last_state;        /* 0 none, 1 tested */
static char g_status[160];
static char g_fetch_buf[4096];
/* edit buffers (field values being typed) */
static char e_ip[IP_CAP], e_mask[IP_CAP], e_gw[IP_CAP], e_sdns[IP_CAP];
static char e_dns[IP_CAP], e_host[64];
static int edit_mode;           /* 0 none, 1 ip, 2 mask, 3 gw, 4 sdns, 5 dns, 6 host */
static char edit_snap[64];      /* pre-edit snapshot for ESC cancel */

static void set_status(const char *s) { scpy(g_status, s, sizeof(g_status)); puts1("NET-STATUS "); puts1(s); puts1("\n"); }

/* ---- data loading ---- */
static void load_netcfg(void) {
    char b[256];
    int n = read_file_all("/NET.CFG", b, sizeof(b) - 1);
    g_manual = 0; g_net_ip[0] = 0; g_net_mask[0] = 0; g_net_gw[0] = 0; g_net_dns[0] = 0;
    if (n < 0) { puts1("NET-LOAD mode=dhcp\n"); return; }
    b[n] = 0;
    if (parse_netcfg(b, g_net_ip, sizeof(g_net_ip), g_net_mask, sizeof(g_net_mask),
                     g_net_gw, sizeof(g_net_gw), g_net_dns, sizeof(g_net_dns))) {
        g_manual = 1;
        puts1("NET-LOAD mode=manual ip="); puts1(g_net_ip);
        puts1(" mask="); puts1(g_net_mask);
        puts1(" gw="); puts1(g_net_gw);
        puts1(" dns="); puts1(g_net_dns[0] ? g_net_dns : "(none)"); puts1("\n");
    } else {
        puts1("NET-LOAD mode=dhcp (/NET.CFG unparsable, no ip)\n");
    }
}
static void load_dns(void) {
    char b[512];
    int n = read_file_all("/SYS.CFG", b, sizeof(b) - 1);
    g_dns_set = 0; g_dns_cfg[0] = 0;
    if (n < 0) { puts1("NET-LOAD dns=(none)\n"); return; }
    b[n] = 0;
    if (syscfg_get_str(b, "dns", g_dns_cfg, sizeof(g_dns_cfg)) && g_dns_cfg[0]) {
        g_dns_set = 1;
        puts1("NET-LOAD dns="); puts1(g_dns_cfg); puts1("\n");
    } else {
        puts1("NET-LOAD dns=(none)\n");
    }
}
static void load_channel(void) {
    char b[512];
    int n = read_file_all("/SOFTWARE.CFG", b, sizeof(b) - 1);
    g_channel_set = 0; g_channel[0] = 0;
    if (n < 0) { puts1("NET-LOAD channel=(none)\n"); return; }
    b[n] = 0;
    if (swcfg_get_channel(b, n, g_channel, sizeof(g_channel))) g_channel_set = 1;
    puts1("NET-LOAD channel="); puts1(g_channel_set ? g_channel : "(none)"); puts1("\n");
}
static void load_last(void) {
    char b[256];
    int n = read_file_all("/NETWORK.CFG", b, sizeof(b) - 1);
    g_last_state = 0; g_last_time[0] = 0; g_last_host[0] = 0; g_last_dns[0] = 0;
    g_last_ver[0] = 0; g_last_http = -1;
    if (n < 0) { puts1("NET-LOAD last=(none)\n"); return; }
    b[n] = 0;
    if (parse_netrec(b, g_last_time, sizeof(g_last_time), g_last_host, sizeof(g_last_host),
                     g_last_dns, sizeof(g_last_dns), &g_last_http,
                     g_last_ver, sizeof(g_last_ver))) {
        g_last_state = 1;
        /* derive the displayed test results from the record */
        if (seq(g_last_dns, "fail")) scpy(g_dns_test, "失败 rc=-1", sizeof(g_dns_test));
        else if (g_last_dns[0]) {
            g_dns_test[0] = 0; scat(g_dns_test, sizeof(g_dns_test), "成功：");
            scat(g_dns_test, sizeof(g_dns_test), g_last_dns);
        } else scpy(g_dns_test, "（无记录）", sizeof(g_dns_test));
        if (g_last_http < 0) scpy(g_http_test, "失败", sizeof(g_http_test));
        else {
            g_http_test[0] = 0;
            { char nb[16]; sdec(nb, (u64)g_last_http); scat(g_http_test, sizeof(g_http_test), nb); }
            scat(g_http_test, sizeof(g_http_test), " 字节");
            if (g_last_ver[0]) { scat(g_http_test, sizeof(g_http_test), " ver="); scat(g_http_test, sizeof(g_http_test), g_last_ver); }
        }
        puts1("NET-LOAD last="); puts1(g_last_time);
        puts1(" host="); puts1(g_last_host);
        puts1(" dns="); puts1(g_last_dns);
        puts1(" http="); { char nb[16]; sdec(nb, (u64)(g_last_http < 0 ? 9999 : g_last_http)); puts1(nb); }
        puts1("\n");
    } else {
        puts1("NET-LOAD last=(unparsable)\n");
    }
}
static void init_edit_bufs(void) {
    /* Static fields: from /NET.CFG when present, else honest input
     * defaults for a new manual config (QEMU user-net conventions,
     * editable - they are defaults, not read values). */
    if (g_manual) {
        scpy(e_ip, g_net_ip, sizeof(e_ip));
        scpy(e_mask, g_net_mask, sizeof(e_mask));
        scpy(e_gw, g_net_gw, sizeof(e_gw));
        scpy(e_sdns, g_net_dns, sizeof(e_sdns));
    } else {
        e_ip[0] = 0;
        scpy(e_mask, "255.255.255.0", sizeof(e_mask));
        scpy(e_gw, "10.0.2.2", sizeof(e_gw));
        e_sdns[0] = 0;
    }
    scpy(e_dns, g_dns_cfg, sizeof(e_dns));
    scpy(e_host, "example.com", sizeof(e_host));
    edit_mode = 0;
}

/* ---- actions ---- */
static void save_record(void) {
    sys_time();
    char tstr[32];
    format_time(tstr, sizeof(tstr));
    char out[256];
    int m = build_netrec(out, sizeof(out), tstr, e_host, g_last_dns, g_last_http, g_last_ver);
    if (write_file_all("/NETWORK.CFG", out, m) < 0) {
        puts1("NET-RECORD-SAVE FAIL\n");
        return;
    }
    scpy(g_last_time, tstr, sizeof(g_last_time));
    scpy(g_last_host, e_host, sizeof(g_last_host));
    g_last_state = 1;
    puts1("NET-RECORD-SAVED "); puts1(tstr); puts1("\n");
}
/* Save the static config to /NET.CFG (byte-identical to net_cfg_save).
 * Takes effect at next boot; `net set` in a terminal applies it live. */
static void do_save_static(void) {
    u8 a[4], b[4], c[4], d[4];
    if (!parse_ipv4(e_ip, a) || !parse_ipv4(e_mask, b) || !parse_ipv4(e_gw, c)
        || (e_sdns[0] && !parse_ipv4(e_sdns, d))) {
        puts1("NET-STATIC-SAVE FAIL bad-ip\n");
        set_status("地址格式不对：须为 a.b.c.d");
        return;
    }
    char out[96];
    int m = build_netcfg(out, sizeof(out), e_ip, e_mask, e_gw, e_sdns);
    if (write_file_all("/NET.CFG", out, m) < 0) {
        puts1("NET-STATIC-SAVE FAIL write\n");
        set_status("写 /NET.CFG 失败");
        return;
    }
    scpy(g_net_ip, e_ip, sizeof(g_net_ip));
    scpy(g_net_mask, e_mask, sizeof(g_net_mask));
    scpy(g_net_gw, e_gw, sizeof(g_net_gw));
    scpy(g_net_dns, e_sdns, sizeof(g_net_dns));
    g_manual = 1;
    puts1("NET-STATIC-SAVED ip="); puts1(e_ip); puts1("\n");
    set_status("静态配置已保存，下次启动生效");
}
/* Restore DHCP: delete /NET.CFG (net_cfg_clear equivalent). */
static void do_restore_dhcp(void) {
    int rc = sys_unlink("/NET.CFG");
    g_manual = 0; g_net_ip[0] = 0; g_net_mask[0] = 0; g_net_gw[0] = 0; g_net_dns[0] = 0;
    init_edit_bufs();
    puts1("NET-DHCP-RESTORED rc="); { char nb[16]; if (rc < 0) { nb[0] = '-'; sdec(nb + 1, (u64)(-(long)rc)); } else sdec(nb, (u64)rc); puts1(nb); } puts1("\n");
    set_status("已恢复 DHCP，下次启动生效");
}
/* Write /SYS.CFG dns=<val> (preserving other keys). Returns 1 on success. */
static int save_dns_cfg(const char *val) {
    char cur[512];
    int n = read_file_all("/SYS.CFG", cur, sizeof(cur) - 1);
    char out[528];
    int m;
    if (n > 0) {
        cur[n] = 0;
        m = syscfg_set_str(cur, n, "dns", val, out, sizeof(out));
    } else {
        m = syscfg_set_str("", 0, "dns", val, out, sizeof(out));
    }
    if (m < 0) return 0;
    if (write_file_all("/SYS.CFG", out, m) < 0) return 0;
    scpy(g_dns_cfg, val, sizeof(g_dns_cfg));
    g_dns_set = 1;
    scpy(e_dns, val, sizeof(e_dns));
    return 1;
}
/* DNS preset cycle (same 4 presets + order as the Settings page, O26). */
static void do_dns_preset(void) {
    static const char *presets[4] = { "10.0.2.3", "223.5.5.5", "8.8.8.8", "1.1.1.1" };
    int idx = -1;
    for (int i = 0; i < 4; i++) if (seq(g_dns_cfg, presets[i])) { idx = i; break; }
    const char *nx = presets[(idx + 1) % 4];
    if (!save_dns_cfg(nx)) {
        puts1("NET-DNS-SAVE FAIL\n");
        set_status("写 /SYS.CFG 失败");
        return;
    }
    puts1("NET-DNS-SAVED "); puts1(nx); puts1("\n");
    set_status("DNS 已保存，桌面启动时应用");
}
static void do_dns_custom(void) {
    u8 a[4];
    if (!parse_ipv4(e_dns, a)) {
        puts1("NET-DNS-SAVE FAIL bad-ip\n");
        set_status("DNS 须为 a.b.c.d");
        return;
    }
    if (!save_dns_cfg(e_dns)) {
        puts1("NET-DNS-SAVE FAIL\n");
        set_status("写 /SYS.CFG 失败");
        return;
    }
    puts1("NET-DNS-SAVED "); puts1(e_dns); puts1("\n");
    set_status("DNS 已保存，桌面启动时应用");
}
/* Connectivity test: DNS resolve the host, then HTTP-fetch
 * <channel>/UPDATE.TXT (same mechanism as firmware.c). The DNS leg is
 * expected to fail inside the local TCG smoke rig (the sandbox blocks
 * guest UDP, so slirp answers ICMP net-unreachable); the result is
 * reported honestly and is NOT a smoke gate - only the HTTP leg is. */
static void do_test(void);
static void draw_text(void);
static void do_test(void) {
    if (!g_channel_set) { set_status("未设置更新通道：请到「软件和更新」设置"); return; }
    set_status("正在测试…");
    draw_text();
    /* DNS leg */
    u32 rip = 0;
    int rc = sys_dns_resolve(e_host, &rip);
    if (rc == 0) {
        /* u32 is NET_IP order (first octet in the top byte), same as
         * net_format_ip in src/net.c: part 3 (>>24) prints first. */
        u8 oct[4] = { (u8)((rip >> 24) & 0xff), (u8)((rip >> 16) & 0xff), (u8)((rip >> 8) & 0xff), (u8)(rip & 0xff) };
        char ipb[IP_CAP];
        format_ipv4(ipb, oct);
        scpy(g_last_dns, ipb, sizeof(g_last_dns));
        g_dns_test[0] = 0; scat(g_dns_test, sizeof(g_dns_test), "成功："); scat(g_dns_test, sizeof(g_dns_test), ipb);
    } else {
        scpy(g_last_dns, "fail", sizeof(g_last_dns));
        scpy(g_dns_test, "失败 rc=-1", sizeof(g_dns_test));
    }
    puts1("NET-DNS-TEST host="); puts1(e_host);
    puts1(" rc="); { char nb[16]; if (rc < 0) { nb[0] = '-'; sdec(nb + 1, (u64)(-(long)rc)); } else sdec(nb, (u64)rc); puts1(nb); }
    puts1(" ip="); puts1(g_last_dns); puts1("\n");
    /* HTTP leg */
    char url[CHAN_CAP + 16];
    if (!join_url(url, sizeof(url), g_channel, "UPDATE.TXT")) {
        scpy(g_http_test, "失败：通道地址过长", sizeof(g_http_test));
        g_last_http = -1; g_last_ver[0] = 0;
        puts1("NET-HTTP-TEST FAIL url-too-long\n");
        save_record();
        set_status("测试完成（见结果）");
        return;
    }
    int n = sys_http_get(url, g_fetch_buf, 4096);
    if (n < 0) {
        g_last_http = -1; g_last_ver[0] = 0;
        scpy(g_http_test, "失败：网络或通道不可达", sizeof(g_http_test));
        puts1("NET-HTTP-TEST FAIL\n");
    } else {
        g_fetch_buf[n] = 0;
        g_last_http = n;
        if (!kv_get(g_fetch_buf, "ver", g_last_ver, sizeof(g_last_ver))) g_last_ver[0] = 0;
        g_http_test[0] = 0;
        { char nb[16]; sdec(nb, (u64)n); scat(g_http_test, sizeof(g_http_test), nb); }
        scat(g_http_test, sizeof(g_http_test), " 字节");
        if (g_last_ver[0]) { scat(g_http_test, sizeof(g_http_test), " ver="); scat(g_http_test, sizeof(g_http_test), g_last_ver); }
        puts1("NET-HTTP-TEST bytes="); { char nb[16]; sdec(nb, (u64)n); puts1(nb); }
        puts1(" ver="); puts1(g_last_ver[0] ? g_last_ver : "(none)"); puts1("\n");
    }
    save_record();
    set_status("测试完成（见结果）");
}

/* ---- layout (single source of truth for UI + self-test) ---- */
#define WW 640
#define WH 552
#define CH 528 /* content height = window height - 24 */
#define SEC1_Y 54
#define ROW1_Y0 74
#define DIV2_Y 156
#define SEC2_Y 162
#define ROW2_Y0 182
#define BTN2_Y 248
#define BTN_H 24
#define BTN2A_X 10
#define BTN2A_W 120
#define BTN2B_X 140
#define BTN2B_W 120
#define DIV3_Y 278
#define SEC3_Y 284
#define ROW3_Y0 304
#define BTN3_Y 338
#define BTN3A_X 10
#define BTN3A_W 140
#define BTN3B_X 160
#define BTN3B_W 100
#define DIV4_Y 368
#define SEC4_Y 374
#define ROW4_Y0 394
#define BTN4_Y 428
#define BTN4_X 10
#define BTN4_W 140
#define DIV5_Y 458
#define SEC5_Y 464
#define ROW5_Y0 484
#define FOOT_Y 514

static int in_button2(int x, int y, int which) {
    if (which == 2) return x >= BTN2A_X && x < BTN2A_X + BTN2A_W && y >= BTN2_Y && y < BTN2_Y + BTN_H;
    return 0;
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

/* ---- self-test (pure logic + real syscalls; host + guest same count) ---- */
static int st_pass, st_total;
static void st_check(int ok, const char *name) {
    st_total++;
    if (ok) st_pass++;
    else { puts1("NET-SELFTEST FAIL "); puts1(name); puts1("\n"); }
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
    /* IPv4 parse/format */
    {
        u8 o[4]; char b[IP_CAP];
        st_check(parse_ipv4("10.0.2.99", o) && o[0] == 10 && o[1] == 0 && o[2] == 2 && o[3] == 99, "ip-ok");
        st_check(parse_ipv4("0.0.0.0", o) && o[0] == 0 && o[3] == 0, "ip-0");
        st_check(parse_ipv4("255.255.255.255", o) && o[0] == 255, "ip-255");
        st_check(!parse_ipv4("10.0.2.256", o), "ip-256-fail");
        st_check(!parse_ipv4("10.0.2", o), "ip-short-fail");
        st_check(!parse_ipv4("a.b.c.d", o), "ip-alpha-fail");
        st_check(!parse_ipv4("", o), "ip-empty-fail");
        st_check(!parse_ipv4("10.0.2.99 ", o), "ip-trail-fail");
        st_check(!parse_ipv4(" 10.0.2.99", o), "ip-lead-fail");
        st_check(!parse_ipv4("10.0.2.99.1", o), "ip-5oct-fail");
        st_check(parse_ipv4("192.168.101.25", o), "ip-rt-in");
        format_ipv4(b, o);
        st_check(seq(b, "192.168.101.25"), "fmt-rt");
        { u8 z[4] = {0, 0, 0, 0}; format_ipv4(b, z); st_check(seq(b, "0.0.0.0"), "fmt-0"); }
    }
    /* /NET.CFG parse (net_cfg_apply semantics) */
    {
        char ip[IP_CAP], mk[IP_CAP], gw[IP_CAP], dn[IP_CAP];
        st_check(parse_netcfg("ip 10.0.2.99\nmask 255.255.255.0\ngw 10.0.2.2\ndns 10.0.2.3\n", ip, sizeof(ip), mk, sizeof(mk), gw, sizeof(gw), dn, sizeof(dn))
            && seq(ip, "10.0.2.99") && seq(mk, "255.255.255.0") && seq(gw, "10.0.2.2") && seq(dn, "10.0.2.3"), "ncfg-full");
        st_check(parse_netcfg("ip 10.0.2.99\nmask 255.255.255.0\ngw 10.0.2.2\n", ip, sizeof(ip), mk, sizeof(mk), gw, sizeof(gw), dn, sizeof(dn))
            && seq(ip, "10.0.2.99") && !dn[0], "ncfg-nodns");
        st_check(parse_netcfg("ip 10.0.2.99\r\nmask 255.255.255.0\r\ngw 10.0.2.2\r\n", ip, sizeof(ip), mk, sizeof(mk), gw, sizeof(gw), dn, sizeof(dn))
            && seq(ip, "10.0.2.99"), "ncfg-crlf");
        st_check(parse_netcfg("junk line\nip 10.0.2.99\nmask 255.255.255.0\ngw 10.0.2.2\n", ip, sizeof(ip), mk, sizeof(mk), gw, sizeof(gw), dn, sizeof(dn))
            && seq(ip, "10.0.2.99"), "ncfg-badline");
        st_check(!parse_netcfg("mask 255.255.255.0\ngw 10.0.2.2\n", ip, sizeof(ip), mk, sizeof(mk), gw, sizeof(gw), dn, sizeof(dn)), "ncfg-noip");
        st_check(!parse_netcfg("", ip, sizeof(ip), mk, sizeof(mk), gw, sizeof(gw), dn, sizeof(dn)), "ncfg-empty");
    }
    /* /NET.CFG build (byte-identical to net_cfg_save) */
    {
        char out[96];
        st_check(build_netcfg(out, sizeof(out), "10.0.2.99", "255.255.255.0", "10.0.2.2", "10.0.2.3") > 0
            && seq(out, "ip 10.0.2.99\nmask 255.255.255.0\ngw 10.0.2.2\ndns 10.0.2.3\n"), "nbuild-full");
        st_check(build_netcfg(out, sizeof(out), "10.0.2.99", "255.255.255.0", "10.0.2.2", "") > 0
            && seq(out, "ip 10.0.2.99\nmask 255.255.255.0\ngw 10.0.2.2\n"), "nbuild-nodns");
    }
    /* /SYS.CFG dns get/set */
    {
        char b[IP_CAP], out[64];
        st_check(syscfg_get_str("dns=8.8.8.8\nbg=1\n", "dns", b, sizeof(b)) && seq(b, "8.8.8.8"), "sys-get");
        st_check(syscfg_set_str("dns=8.8.8.8\nbg=1\n", 17, "dns", "1.1.1.1", out, sizeof(out)) > 0 && seq(out, "dns=1.1.1.1\nbg=1\n"), "sys-replace");
        st_check(syscfg_set_str("bg=1\n", 5, "dns", "1.1.1.1", out, sizeof(out)) > 0 && seq(out, "bg=1\ndns=1.1.1.1\n"), "sys-append");
        st_check(syscfg_set_str("dns=8.8.8.8\r\nbg=1\r\n", 19, "dns", "1.1.1.1", out, sizeof(out)) > 0 && seq(out, "dns=1.1.1.1\r\nbg=1\r\n"), "sys-crlf");
        st_check(!syscfg_get_str("bg=1\n", "dns", b, sizeof(b)), "sys-absent");
    }
    /* /SOFTWARE.CFG channel */
    {
        char b[CHAN_CAP];
        st_check(swcfg_get_channel("update_channel=http://h:8123\n", 29, b, sizeof(b)) && seq(b, "http://h:8123"), "swc-get");
        st_check(!swcfg_get_channel("foo=1\n", 6, b, sizeof(b)), "swc-get-absent");
        st_check(swcfg_get_channel("update_channel=http://h:8123\r\n", 31, b, sizeof(b)) && seq(b, "http://h:8123"), "swc-get-cr");
    }
    /* /NETWORK.CFG record */
    {
        char t[32], h[64], d[IP_CAP], v[64]; int hb = -1;
        st_check(parse_netrec("last_check=2026-12-07T04:30:00\nlast_host=example.com\nlast_dns=fail\nlast_http=-1\nlast_ver=\n", t, sizeof(t), h, sizeof(h), d, sizeof(d), &hb, v, sizeof(v))
            && seq(t, "2026-12-07T04:30:00") && seq(h, "example.com") && seq(d, "fail"), "rec-parse");
        st_check(!parse_netrec("", t, sizeof(t), h, sizeof(h), d, sizeof(d), &hb, v, sizeof(v)), "rec-absent");
        {
            char out[256];
            st_check(build_netrec(out, sizeof(out), "2026-12-07T04:30:00", "example.com", "93.184.216.34", 64, "6.9") > 0
                && seq(out, "last_check=2026-12-07T04:30:00\nlast_host=example.com\nlast_dns=93.184.216.34\nlast_http=64\nlast_ver=6.9\n"), "rec-build");
        }
        {
            char ft[32];
            format_time(ft, sizeof(ft));
            st_check(slen(ft) == 19 && ft[4] == '-' && ft[7] == '-' && ft[10] == 'T'
                && ft[13] == ':' && ft[16] == ':', "rec-time");
        }
    }
    /* geometry */
    {
        int inb = 1;
        if (SEC1_Y < 0 || ROW1_Y0 + 4 * 16 + 13 > DIV2_Y) inb = 0;
        if (SEC2_Y < 0 || ROW2_Y0 + 3 * 16 + 13 > BTN2_Y || BTN2_Y + BTN_H > DIV3_Y) inb = 0;
        if (SEC3_Y < 0 || ROW3_Y0 + 1 * 16 + 13 > BTN3_Y || BTN3_Y + BTN_H > DIV4_Y) inb = 0;
        if (SEC4_Y < 0 || ROW4_Y0 + 1 * 16 + 13 > BTN4_Y || BTN4_Y + BTN_H > DIV5_Y) inb = 0;
        if (SEC5_Y < 0 || ROW5_Y0 + 1 * 16 + 13 > FOOT_Y || FOOT_Y + 14 > CH) inb = 0;
        if (BTN2A_X < 0 || BTN2A_X + BTN2A_W > WW || BTN2B_X + BTN2B_W > WW) inb = 0;
        if (BTN3A_X < 0 || BTN3A_X + BTN3A_W > WW || BTN3B_X + BTN3B_W > WW) inb = 0;
        if (BTN4_X < 0 || BTN4_X + BTN4_W > WW) inb = 0;
        st_check(inb, "geom-bounds");
        st_check(SEC1_Y < SEC2_Y && SEC2_Y < SEC3_Y && SEC3_Y < SEC4_Y && SEC4_Y < SEC5_Y && SEC5_Y < FOOT_Y, "geom-sections");
        st_check(in_button2(BTN2A_X + 10, BTN2_Y + 10, 2), "geom-btn-hit");
        st_check(!in_button2(BTN2A_X + BTN2A_W + 10, BTN2_Y + 10, 2) && !in_button2(BTN2A_X + 10, BTN2_Y + BTN_H + 10, 2), "geom-btn-miss");
    }
    /* subtitle carries the runtime facts */
    {
        char b[200];
        build_subtitle(b, sizeof(b));
        st_check(contains(b, "Alex OS 6.9") && contains(b, "MB"), "subtitle-facts");
    }
    {
        char num[16]; sdec(num, (u64)st_pass);
        puts1("NET-SELFTEST PASS "); puts1(num); puts1("/"); sdec(num, (u64)st_total); puts1(num); puts1("\n");
    }
}

/* ---- negative probes + real file round-trip (guest only) ----
 * Correct register usage (sc3(4,0,path,0) = open path in rdx, flags
 * in rsi). Live network facts must be unreadable from a native app;
 * the file round-trip proves write/read/unlink work on the real path. */
static void probe_reads(void) {
    static const char *paths[2] = {
        "/proc/net/dev", "/sys/class/net/eth0/address"
    };
    for (int i = 0; i < 2; i++) {
        int fd = file_open_ro(paths[i]);
        char b[160]; int n = 0;
        const char *p = "NET-PROBE "; while (*p) b[n++] = *p++;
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
    /* file round-trip on the real path: write, read back, compare, unlink */
    const char *tmp = "/NET-SELFTEST.TMP";
    int ok = 0;
    if (write_file_all(tmp, "ok\n", 3) == 3) {
        char rb[8];
        int n = read_file_all(tmp, rb, sizeof(rb) - 1);
        if (n == 3) { rb[n] = 0; ok = seq(rb, "ok\n"); }
        if (sys_unlink(tmp) == 0) {
            int fd = file_open_ro(tmp);
            if (fd >= 0) { ok = 0; file_close(fd); }
        } else ok = 0;
    }
    puts1(ok ? "NET-PROBE-FILE ok\n" : "NET-PROBE-FILE FAIL\n");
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
static int in_rect(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static void draw_rects(void) {
    fill_rect(0, 0, WW, CH, COL_BG);
    fill_rect(0, 48, WW, 2, COL_BORDER);
    fill_rect(0, DIV2_Y, WW, 2, COL_BORDER);
    fill_rect(0, DIV3_Y, WW, 2, COL_BORDER);
    fill_rect(0, DIV4_Y, WW, 2, COL_BORDER);
    fill_rect(0, DIV5_Y, WW, 2, COL_BORDER);
    fill_rect(BTN2A_X, BTN2_Y, BTN2A_W, BTN_H, COL_BTN);
    fill_rect(BTN2A_X, BTN2_Y, BTN2A_W, 2, COL_BORDER);
    fill_rect(BTN2A_X, BTN2_Y + BTN_H - 2, BTN2A_W, 2, COL_BORDER);
    fill_rect(BTN2B_X, BTN2_Y, BTN2B_W, BTN_H, COL_BTN);
    fill_rect(BTN2B_X, BTN2_Y, BTN2B_W, 2, COL_BORDER);
    fill_rect(BTN2B_X, BTN2_Y + BTN_H - 2, BTN2B_W, 2, COL_BORDER);
    fill_rect(BTN3A_X, BTN3_Y, BTN3A_W, BTN_H, COL_BTN);
    fill_rect(BTN3A_X, BTN3_Y, BTN3A_W, 2, COL_BORDER);
    fill_rect(BTN3A_X, BTN3_Y + BTN_H - 2, BTN3A_W, 2, COL_BORDER);
    fill_rect(BTN3B_X, BTN3_Y, BTN3B_W, BTN_H, COL_BTN);
    fill_rect(BTN3B_X, BTN3_Y, BTN3B_W, 2, COL_BORDER);
    fill_rect(BTN3B_X, BTN3_Y + BTN_H - 2, BTN3B_W, 2, COL_BORDER);
    fill_rect(BTN4_X, BTN4_Y, BTN4_W, BTN_H, COL_BTN);
    fill_rect(BTN4_X, BTN4_Y, BTN4_W, 2, COL_BORDER);
    fill_rect(BTN4_X, BTN4_Y + BTN_H - 2, BTN4_W, 2, COL_BORDER);
}
/* Build one static-field row (fields 1-4) for display / field-line redraw. */
static void build_field_line(int f, char *b, int cap) {
    b[0] = 0;
    const char *label = "";
    const char *val = "";
    if (f == 1) { label = "IP 地址："; val = e_ip; }
    else if (f == 2) { label = "子网掩码："; val = e_mask; }
    else if (f == 3) { label = "网关："; val = e_gw; }
    else if (f == 4) { label = "静态 DNS："; val = e_sdns; }
    scat(b, cap, label);
    scat(b, cap, val);
    if (edit_mode == f) scat(b, cap, "_");
}
static void draw_text(void) {
    char b[240];
    text2(gwin, 10, 6, 16, COL_TEXT, "高级网络配置");
    { char t[64]; t[0] = 0; scat(t, sizeof(t), g_uname); scat(t, sizeof(t), " "); scat(t, sizeof(t), g_uname + 64); scat(t, sizeof(t), " · API "); char nb[8]; sdec(nb, g_api >> 32); scat(t, sizeof(t), nb); text2(gwin, 420, 8, 14, COL_DIM, t); }
    build_subtitle(b, sizeof(b));
    text2(gwin, 10, 28, 13, COL_DIM, b);
    /* section 1: current state (real config files + honest no-data) */
    text2(gwin, 10, SEC1_Y, 14, COL_TEXT, "当前状态");
    text2(gwin, 14, ROW1_Y0 + 0 * 16, 13, COL_DIM, "模式：");
    text2(gwin, 150, ROW1_Y0 + 0 * 16, 13, COL_TEXT, g_manual ? "手动静态（/NET.CFG）" : "DHCP 自动");
    text2(gwin, 14, ROW1_Y0 + 1 * 16, 13, COL_DIM, "静态地址：");
    b[0] = 0;
    if (g_manual) {
        scat(b, sizeof(b), g_net_ip); scat(b, sizeof(b), " / "); scat(b, sizeof(b), g_net_mask);
        scat(b, sizeof(b), " / "); scat(b, sizeof(b), g_net_gw);
        if (g_net_dns[0]) { scat(b, sizeof(b), " / "); scat(b, sizeof(b), g_net_dns); }
    } else scat(b, sizeof(b), "（无静态文件，启动时 DHCP）");
    text2(gwin, 150, ROW1_Y0 + 1 * 16, 13, COL_TEXT, b);
    text2(gwin, 14, ROW1_Y0 + 2 * 16, 13, COL_DIM, "已配置 DNS：");
    b[0] = 0;
    if (g_dns_set) { scat(b, sizeof(b), g_dns_cfg); scat(b, sizeof(b), "（/SYS.CFG，桌面启动时应用）"); }
    else scat(b, sizeof(b), "（未设置）");
    text2(gwin, 150, ROW1_Y0 + 2 * 16, 13, COL_TEXT, b);
    text2(gwin, 14, ROW1_Y0 + 3 * 16, 13, COL_DIM, "实时地址：");
    text2(gwin, 150, ROW1_Y0 + 3 * 16, 13, COL_TEXT, "无数据（用户态无接口；见设置中心网络页）");
    text2(gwin, 14, ROW1_Y0 + 4 * 16, 13, COL_DIM, "后端：");
    text2(gwin, 150, ROW1_Y0 + 4 * 16, 13, COL_TEXT, "rtl8139 / e1000 / virtio-net 逐一试探，当前读不到");
    /* section 2: static address edit (writes /NET.CFG) */
    text2(gwin, 10, SEC2_Y, 14, COL_TEXT, "静态地址（写 /NET.CFG，下次启动生效）");
    for (int f = 1; f <= 4; f++) {
        build_field_line(f, b, sizeof(b));
        text2(gwin, 14, ROW2_Y0 + (f - 1) * 16, 13, COL_TEXT, b);
    }
    text2(gwin, BTN2A_X + 14, BTN2_Y + 5, 13, COL_TEXT, "保存静态（键 5）");
    text2(gwin, BTN2B_X + 14, BTN2_Y + 5, 13, COL_TEXT, "恢复 DHCP（键 6）");
    /* section 3: DNS (writes /SYS.CFG dns=) */
    text2(gwin, 10, SEC3_Y, 14, COL_TEXT, "DNS（写 /SYS.CFG dns=，桌面启动时应用）");
    text2(gwin, 14, ROW3_Y0 + 0 * 16, 13, COL_DIM, "已配置 DNS：");
    b[0] = 0;
    scat(b, sizeof(b), g_dns_set ? g_dns_cfg : "（未设置）");
    if (edit_mode == 5) { b[0] = 0; scat(b, sizeof(b), e_dns); scat(b, sizeof(b), "_"); }
    text2(gwin, 150, ROW3_Y0 + 0 * 16, 13, COL_TEXT, b);
    text2(gwin, 14, ROW3_Y0 + 1 * 16, 13, COL_DIM, "预设：");
    text2(gwin, 150, ROW3_Y0 + 1 * 16, 13, COL_TEXT, "10.0.2.3 / 223.5.5.5 / 8.8.8.8 / 1.1.1.1");
    text2(gwin, BTN3A_X + 14, BTN3_Y + 5, 13, COL_TEXT, "DNS 预设循环（键 7）");
    text2(gwin, BTN3B_X + 14, BTN3_Y + 5, 13, COL_TEXT, "编辑 DNS（键 8）");
    /* section 4: connectivity test */
    b[0] = 0;
    scat(b, sizeof(b), "连通性测试");
    if (g_channel_set) { scat(b, sizeof(b), "（通道："); scat(b, sizeof(b), g_channel); scat(b, sizeof(b), "）"); }
    else scat(b, sizeof(b), "（未设置更新通道）");
    text2(gwin, 10, SEC4_Y, 14, COL_TEXT, b);
    text2(gwin, 14, ROW4_Y0 + 0 * 16, 13, COL_DIM, "DNS 解析：");
    b[0] = 0;
    if (edit_mode == 6) { scat(b, sizeof(b), e_host); scat(b, sizeof(b), "_"); }
    else {
        scat(b, sizeof(b), g_last_state ? g_last_host : e_host); scat(b, sizeof(b), " → ");
        scat(b, sizeof(b), g_last_state ? g_dns_test : "尚未测试");
    }
    text2(gwin, 150, ROW4_Y0 + 0 * 16, 13, COL_TEXT, b);
    text2(gwin, 14, ROW4_Y0 + 1 * 16, 13, COL_DIM, "HTTP 检查：");
    text2(gwin, 150, ROW4_Y0 + 1 * 16, 13, COL_TEXT, g_last_state ? g_http_test : "尚未测试");
    text2(gwin, BTN4_X + 14, BTN4_Y + 5, 13, COL_TEXT, "连通性测试（键 9）");
    /* section 5: subsystems that do not exist (honest no-data) */
    text2(gwin, 10, SEC5_Y, 14, COL_TEXT, "无子系统项");
    text2(gwin, 14, ROW5_Y0 + 0 * 16, 13, COL_DIM, "Wi-Fi：子系统存在，无用户态接口；QEMU 无无线网卡");
    text2(gwin, 14, ROW5_Y0 + 1 * 16, 13, COL_DIM, "VPN / 桥接：全树无子系统，不做");
    /* footer = status line */
    text2(gwin, 10, FOOT_Y, 14, COL_AMBER, g_status);
}
static void draw_all(void) { draw_rects(); canvas_show(gwin); draw_text(); }
/* While editing, repaint only the edited line (erase the previous text
 * in the background color, then draw the new one). Same idiom as
 * software.c draw_field_line: a full redraw per key cannot keep up
 * with sustained typing in TCG. */
static char g_prev_line[96];
static int g_prev_x, g_prev_y;
static void draw_field_line(void) {
    char b[96];
    int x = 14, y = ROW2_Y0;
    if (edit_mode >= 1 && edit_mode <= 4) {
        build_field_line(edit_mode, b, sizeof(b));
        y = ROW2_Y0 + (edit_mode - 1) * 16;
    } else if (edit_mode == 5) {
        b[0] = 0; scat(b, sizeof(b), e_dns); scat(b, sizeof(b), "_");
        x = 150; y = ROW3_Y0;
    } else if (edit_mode == 6) {
        b[0] = 0; scat(b, sizeof(b), e_host); scat(b, sizeof(b), "_");
        x = 150; y = ROW4_Y0;
    } else return;
    if (g_prev_line[0]) text2(gwin, g_prev_x, g_prev_y, 13, COL_BG, g_prev_line);
    text2(gwin, x, y, 13, COL_TEXT, b);
    scpy(g_prev_line, b, sizeof(g_prev_line));
    g_prev_x = x; g_prev_y = y;
}

/* Redraw ownership: on_key / start_edit / cancel_edit only mutate state;
 * the event loop (keys) and on_click (mouse) own all repainting, exactly
 * like software.c: while editing, repaint only the field line. */
static int g_redraw_all; /* set when the status line changed mid-edit */
static void start_edit(int f) {
    if (f == 1) scpy(edit_snap, e_ip, sizeof(edit_snap));
    else if (f == 2) scpy(edit_snap, e_mask, sizeof(edit_snap));
    else if (f == 3) scpy(edit_snap, e_gw, sizeof(edit_snap));
    else if (f == 4) scpy(edit_snap, e_sdns, sizeof(edit_snap));
    else if (f == 5) scpy(edit_snap, e_dns, sizeof(edit_snap));
    else if (f == 6) scpy(edit_snap, e_host, sizeof(edit_snap));
    edit_mode = f;
    g_prev_line[0] = 0;
}
static void cancel_edit(void) {
    if (edit_mode == 1) scpy(e_ip, edit_snap, sizeof(e_ip));
    else if (edit_mode == 2) scpy(e_mask, edit_snap, sizeof(e_mask));
    else if (edit_mode == 3) scpy(e_gw, edit_snap, sizeof(e_gw));
    else if (edit_mode == 4) scpy(e_sdns, edit_snap, sizeof(e_sdns));
    else if (edit_mode == 5) scpy(e_dns, edit_snap, sizeof(e_dns));
    else if (edit_mode == 6) scpy(e_host, edit_snap, sizeof(e_host));
    edit_mode = 0;
    g_prev_line[0] = 0;
    set_status("已取消编辑");
}
static char *edit_buf(void) {
    if (edit_mode == 1) return e_ip;
    if (edit_mode == 2) return e_mask;
    if (edit_mode == 3) return e_gw;
    if (edit_mode == 4) return e_sdns;
    if (edit_mode == 5) return e_dns;
    return e_host;
}
static int edit_cap(void) {
    if (edit_mode == 6) return (int)sizeof(e_host);
    return IP_CAP;
}
static void type_char(char c) {
    char *buf = edit_buf();
    int cap = edit_cap();
    int n = slen(buf);
    if (n + 1 < cap) { buf[n] = c; buf[n + 1] = 0; }
}
static void on_key(u32 code, u32 mods, int pressed) {
    if (!pressed) return;
    if (edit_mode) {
        if (code == KC_ESC) { cancel_edit(); return; }
        if (code == KC_ENTER) {
            if (edit_mode == 5) {
                u8 a[4];
                if (!parse_ipv4(e_dns, a)) { set_status("DNS 须为 a.b.c.d"); g_redraw_all = 1; return; }
                do_dns_custom();
            }
            edit_mode = 0;
            g_prev_line[0] = 0;
            return;
        }
        if (code == KC_BACKSPACE) {
            char *buf = edit_buf();
            int n = slen(buf);
            if (n > 0) buf[n - 1] = 0;
            return;
        }
        /* typeable: digits + dot for IP fields; host also takes
         * letters and hyphen. Uppercase is folded to lowercase. */
        char c = 0;
        if (code >= KC_A && code <= KC_Z) c = (char)('a' + code - KC_A);
        else if (code >= KC_1 && code <= KC_1 + 8) c = (char)('1' + code - KC_1);
        else if (code == KC_0) c = '0';
        else if (code == KC_DOT) c = '.';
        else if (code == KC_MINUS && edit_mode == 6) c = '-';
        if (c && (edit_mode == 6 || !(c >= 'a' && c <= 'z'))) type_char(c);
        (void)mods;
        return;
    }
    if (code == KC_1) start_edit(1);
    else if (code == KC_2) start_edit(2);
    else if (code == KC_3) start_edit(3);
    else if (code == KC_4) start_edit(4);
    else if (code == KC_5) do_save_static();
    else if (code == KC_6) do_restore_dhcp();
    else if (code == KC_7) do_dns_preset();
    else if (code == KC_8) start_edit(5);
    else if (code == KC_9) do_test();
    else if (code == KC_0) start_edit(6);
}
static void on_click(int x, int y, int btns) {
    if (!(btns & 1)) return;
    if (in_rect(x, y, BTN2A_X, BTN2_Y, BTN2A_W, BTN_H)) { do_save_static(); draw_all(); return; }
    if (in_rect(x, y, BTN2B_X, BTN2_Y, BTN2B_W, BTN_H)) { do_restore_dhcp(); draw_all(); return; }
    if (in_rect(x, y, BTN3A_X, BTN3_Y, BTN3A_W, BTN_H)) { do_dns_preset(); draw_all(); return; }
    if (in_rect(x, y, BTN3B_X, BTN3_Y, BTN3B_W, BTN_H)) { start_edit(5); return; }
    if (in_rect(x, y, BTN4_X, BTN4_Y, BTN4_W, BTN_H)) { do_test(); draw_all(); return; }
    if (x >= 10 && x < 630) {
        for (int f = 1; f <= 4; f++) {
            if (y >= ROW2_Y0 + (f - 1) * 16 && y < ROW2_Y0 + f * 16) { start_edit(f); draw_all(); return; }
        }
        if (y >= ROW3_Y0 && y < ROW3_Y0 + 16) { start_edit(5); draw_all(); return; }
        if (y >= ROW4_Y0 && y < ROW4_Y0 + 16) { start_edit(6); draw_all(); return; }
    }
}

#ifndef HOST_TEST
void _start(void) {
    puts1("NETWORK start\n");
    selftest();
    probe_reads();
    /* explicit state init (never trust .bss on this boot chain) */
    gwin = -1;
    g_manual = 0; g_net_ip[0] = 0; g_net_mask[0] = 0; g_net_gw[0] = 0; g_net_dns[0] = 0;
    g_dns_cfg[0] = 0; g_dns_set = 0;
    g_channel[0] = 0; g_channel_set = 0;
    g_dns_test[0] = 0; g_http_test[0] = 0;
    g_last_time[0] = 0; g_last_host[0] = 0; g_last_dns[0] = 0; g_last_ver[0] = 0;
    g_last_http = -1; g_last_state = 0;
    g_status[0] = 0;
    e_ip[0] = 0; e_mask[0] = 0; e_gw[0] = 0; e_sdns[0] = 0; e_dns[0] = 0; e_host[0] = 0;
    edit_mode = 0; edit_snap[0] = 0; g_redraw_all = 0;
    g_prev_line[0] = 0; g_prev_x = 0; g_prev_y = 0;
    mem_set(g_uname, 0, sizeof(g_uname));
    mem_set(g_time, 0, sizeof(g_time));
    mem_set(g_sysinfo, 0, sizeof(g_sysinfo));
    g_api = 0;
    /* re-read runtime facts for the UI (selftest already queried them) */
    sys_uname(); sys_time(); sys_sysinfo(); sys_api();
    load_netcfg();
    load_dns();
    load_channel();
    load_last();
    init_edit_bufs();
    {
        char b[200];
        build_subtitle(b, sizeof(b));
        puts1("NET-RUNTIME "); puts1(b); puts1("\n");
    }
    set_status("静态改动下次启动生效；DNS 改动桌面启动时应用");
    int win = gui_open("Network", 200, 80, WW, WH);
    if (win < 0) { puts1("NETWORK nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("NETWORK canvas fail\n");
    draw_all();
    puts1("NETWORK-OK window open\n");
    u32 ev[4];
    int r = 0;
    for (;;) {
        r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        if (r == 4) {
            int ex = (int)ev[1], ey = (int)ev[2];
            int btns = (int)ev[3];
            on_click(ex, ey, btns);
        } else if (r == 3 && ev[1] == 1) {
            /* while already editing, repaint only the field line;
             * a full redraw per key cannot keep up with typing. */
            int was_editing = edit_mode;
            on_key(ev[3], ev[2], 1);
            if (edit_mode && was_editing && !g_redraw_all) draw_field_line();
            else draw_all();
            g_redraw_all = 0;
        } else if (r == 1) {
            draw_text();
        }
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "NETWORK break r=";
        while (*p) b[n++] = *p++;
        char t[12]; sdec(t, (u64)r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("NETWORK closed\n");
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
