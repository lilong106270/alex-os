/* software.c - C-2 软件和更新：接 pkg/商店/更新器的真配置。
 *
 * 真机制（均已从源码核实，见 results/software-report.md §1）：
 *  - pkg 软件源：/var/lib/pkg/REPO（源 URL）＋/var/lib/pkg/INDEX（缓存的
 *    INDEX.TXT）＋/var/lib/pkg/<name>.list（已装）。刷新＝原生 case 45
 *    http_get(<base>/INDEX.TXT) 后写回 INDEX＋REPO，与内核 pkg_update
 *    逐字节同款（它也是 http_get＋写这两个文件）；上限：用户态 http_get
 *    单次 cap 16384，索引超过 16KiB 时刷新会失败并如实报错（终端 pkg
 *    update 的上限是 64KiB）。
 *  - 商店目录：/STORE.CFG 纯文本 http:// URL（默认
 *    http://192.168.101.18:8123/catalog.txt）；store 每启动解析一次，
 *    改后重启生效。刷新目录＝取回 catalog.txt 解析计应用数。
 *  - 签名策略：sigpol= 在 /SYS.CFG，桌面启动时读一次；改写时保留其余
 *    键，改后重启生效。注意：设置中心按内存态全量重写 /SYS.CFG，改后
 *    若在设置中心改任一设置会把本处改动覆盖（报告 §6 写明）。
 *  - 系统更新通道：树内无持久化通道配置；通道 URL 存在应用自有
 *    /SOFTWARE.CFG（update_channel=）。检查＝取 <通道>/UPDATE.TXT，
 *    解析 ver/size/sha256，与 uname 的运行版本比对；安装更新无用户态
 *    接口，只能走终端 `update <url>`，界面明示。槽状态在 ESP 上，
 *    用户态读不到，同样明示。
 *  - 安装/删除软件包无用户态接口：界面明示走终端 pkg install/remove。
 * 分层绘制铁律从第一行代码起执行：fill_rect 进画布 -> canvas_show ->
 * 全部 text2 在合成之后画；expose 只重画文字层、绝不调 canvas_show。
 * 开机自检走真实处理路径，串口打印 SW-SELFTEST。
 */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
static char host_out[16384];
static int host_out_n;
static i64 sc1(u64 n, u64 a) { (void)n; (void)a; return 0; }
static i64 sc2(u64 n, u64 a, u64 b) { (void)n; (void)a; (void)b; return 0; }
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 16000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; }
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
static void mem_set(void *d, int v, u32 n) { u8 *p = (u8 *)d; for (u32 i = 0; i < n; i++) p[i] = (u8)v; }
static void mem_cpy(void *d, const void *s, u32 n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)s; for (u32 i = 0; i < n; i++) a[i] = b[i]; }
static int seqn(const char *a, const char *b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }
static int seq(const char *a, const char *b) { int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static void scpy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int sdec(char *b, u64 v) { char t[20]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } int o = 0; while (n) b[o++] = t[--n]; b[o] = 0; return o; }
static void scat(char *d, int cap, const char *s) { int n = slen(d); int i = 0; while (s[i] && n + 1 < cap) d[n++] = s[i++]; d[n] = 0; }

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
/* getdents: case 23 (idx=rcx, path=rdx, out=rsi{name[64],u64 size,u64 is_dir}) */
static int sys_getdents(const char *path, int idx, char *out) {
#ifdef HOST_TEST
    (void)path; (void)idx; (void)out; return -1;
#else
    return (int)sc3(23, (u64)idx, (u64)path, (u64)out);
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
/* uname: case 20, buf 5x32: [0] name [1] id [2] version [3] long [4] arch */
static void sys_uname(char *buf) {
#ifdef HOST_TEST
    mem_set(buf, 0, 160);
    scpy(buf, "Alex OS", 32); scpy(buf + 32, "alexos", 32); scpy(buf + 64, "6.9", 32);
    scpy(buf + 96, "Alex OS 6.9 graphical", 32); scpy(buf + 128, "x86_64", 32);
#else
    sc3(20, 0, (u64)buf, 0);
#endif
}

/* ---- parsing helpers (pure logic, host-testable) ---- */

/* URL must be http:// (the kernel fetcher is HTTP-only); strip trailing '/' */
static int url_ok(const char *u) {
    if (!u || !u[0]) return 0;
    if (!seqn(u, "http://", 7)) return 0;
    if (slen(u) <= 7) return 0;
    return 1;
}
static void url_strip_slash(char *u) {
    int n = slen(u);
    while (n > 8 && u[n - 1] == '/') u[--n] = 0;
}
/* join base + "/" + leaf (cap); base trailing '/' stripped */
static int join_url(char *out, int cap, const char *base, const char *leaf) {
    int o = 0; while (base[o] && o + 1 < cap) { out[o] = base[o]; o++; }
    while (o > 0 && out[o - 1] == '/') o--;
    if (o + 1 >= cap) return 0;
    out[o++] = '/';
    int i = 0; while (leaf[i] && o + 1 < cap) out[o++] = leaf[i++];
    out[o] = 0; return o > 0;
}
/* split one line: returns pointer just past field idx (0-based) within line */
static const char *field_ptr(const char *p, int idx) {
    for (int f = 0; f < idx; f++) {
        while (*p && *p != ' ' && *p != '\n' && *p != '\r') p++;
        if (*p != ' ') return 0;
        p++;
    }
    return p;
}
static int field_len(const char *p) { int n = 0; while (p[n] && p[n] != ' ' && p[n] != '\n' && p[n] != '\r') n++; return n; }
static int field_copy(char *out, int cap, const char *p, int idx) {
    const char *f = field_ptr(p, idx);
    if (!f) return 0;
    int n = field_len(f);
    if (n + 1 > cap) return 0;
    for (int i = 0; i < n; i++) out[i] = f[i];
    out[n] = 0; return 1;
}
/* count "pkg <name> ..." lines in INDEX.TXT text */
static int index_count(const char *idx) {
    int n = 0; const char *p = idx;
    while (*p) {
        const char *eol = p; while (*eol && *eol != '\n') eol++;
        if (seqn(p, "pkg ", 4)) n++;
        p = (*eol == '\n') ? eol + 1 : eol;
    }
    return n;
}
/* catalog: count non-comment, non-empty lines with >=4 '|' fields (NAME|Title|Desc|URL...) */
static int catalog_count(const char *t) {
    int n = 0; const char *p = t;
    while (*p) {
        const char *eol = p; while (*eol && *eol != '\n') eol++;
        if (p[0] && p[0] != '#') {
            int bars = 0;
            for (const char *q = p; q < eol; q++) if (*q == '|') bars++;
            if (bars >= 3) n++;
        }
        p = (*eol == '\n') ? eol + 1 : eol;
    }
    return n;
}
/* catalog first app name (field 0 of first valid line) */
static int catalog_first_name(const char *t, char *out, int cap) {
    const char *p = t;
    while (*p) {
        const char *eol = p; while (*eol && *eol != '\n') eol++;
        if (p[0] && p[0] != '#') {
            int bars = 0;
            for (const char *q = p; q < eol; q++) if (*q == '|') bars++;
            if (bars >= 3) {
                int n = 0; while (p[n] && p[n] != '|' && p[n] != '\n' && n + 1 < cap) { out[n] = p[n]; n++; }
                out[n] = 0; return 1;
            }
        }
        p = (*eol == '\n') ? eol + 1 : eol;
    }
    out[0] = 0; return 0;
}
/* UPDATE.TXT kv parse: "key=value" or "key value"? update.c parse_kv_* reads
 * "size=123" style lines. Returns 1 if key found. */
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
/* version compare: 0 = equal, 1 = different, -1 = remote empty */
static int ver_cmp(const char *running, const char *remote) {
    if (!remote || !remote[0]) return -1;
    return seq(running, remote) ? 0 : 1;
}
/* /SYS.CFG sigpol edit: replace existing "sigpol=N" line or append it;
 * other lines preserved byte-for-byte. Returns new length or -1. */
static int syscfg_set_sigpol(const char *in, int inlen, int val, char *out, int cap) {
    int o = 0; int done = 0;
    const char *p = in; const char *end = in + inlen;
    while (p < end) {
        const char *eol = p; while (eol < end && *eol != '\n') eol++;
        int ll = (int)(eol - p);
        if (ll > 7 && seqn(p, "sigpol=", 7) && (p[7] == '0' || p[7] == '1')) {
            const char *rep = val ? "sigpol=1" : "sigpol=0";
            int rl = slen(rep);
            if (o + rl + 1 >= cap) return -1;
            for (int i = 0; i < rl; i++) out[o++] = rep[i];
            if (ll > 8 && p[8] == '\r') { if (o + 1 >= cap) return -1; out[o++] = '\r'; }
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
        const char *rep = val ? "sigpol=1\n" : "sigpol=0\n";
        int rl = slen(rep);
        if (o + rl >= cap) return -1;
        for (int i = 0; i < rl; i++) out[o++] = rep[i];
    }
    out[o] = 0; return o;
}
/* read sigpol= from /SYS.CFG text; -1 when absent */
static int syscfg_get_sigpol(const char *in, int inlen) {
    const char *p = in; const char *end = in + inlen;
    while (p < end) {
        const char *eol = p; while (eol < end && *eol != '\n') eol++;
        if ((int)(eol - p) >= 8 && seqn(p, "sigpol=", 7) && (p[7] == '0' || p[7] == '1'))
            return p[7] - '0';
        p = (eol < end) ? eol + 1 : eol;
    }
    return -1;
}
/* /SOFTWARE.CFG: "update_channel=<url>" line */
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
static int swcfg_set_channel(const char *in, int inlen, const char *url, char *out, int cap) {
    const char *key = "update_channel=";
    int kl = slen(key);
    int o = 0; int done = 0;
    const char *p = in; const char *end = in + inlen;
    while (p < end) {
        const char *eol = p; while (eol < end && *eol != '\n') eol++;
        int ll = (int)(eol - p);
        if (ll > kl && seqn(p, key, kl)) {
            if (o + kl + slen(url) + 1 >= cap) return -1;
            for (int i = 0; i < kl; i++) out[o++] = key[i];
            for (int i = 0; url[i]; i++) out[o++] = url[i];
            if (ll > kl && p[ll - 1] == '\r') { if (o + 1 >= cap) return -1; out[o++] = '\r'; }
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
        if (o + kl + slen(url) + 1 >= cap) return -1;
        for (int i = 0; i < kl; i++) out[o++] = key[i];
        for (int i = 0; url[i]; i++) out[o++] = url[i];
        out[o++] = '\n';
    }
    out[o] = 0; return o;
}

/* ---- installed-package list helpers ---- */
static int ends_with(const char *s, const char *suf) {
    int n = slen(s), m = slen(suf);
    if (n < m) return 0;
    return seqn(s + n - m, suf, m);
}
static void list_name(const char *file, char *out, int cap) {
    int n = slen(file) - 5; /* strip ".list" */
    if (n < 0) n = 0;
    if (n + 1 > cap) n = cap - 1;
    for (int i = 0; i < n; i++) out[i] = file[i];
    out[n] = 0;
}

/* ---- self-test (pure logic; host + guest) ---- */
static int st_pass, st_total;
static void st_check(int ok, const char *name) {
    st_total++;
    if (ok) st_pass++;
    else { puts1("SW-SELFTEST FAIL "); puts1(name); puts1("\n"); }
}
static void selftest(void) {
    st_pass = 0; st_total = 0;
    char b[256]; char b2[64]; u64 v;
    /* INDEX.TXT */
    st_check(index_count("") == 0, "idx-empty");
    st_check(index_count("pkg a 1.0 f.apkg 10 aa\npkg b 2.0 g.apkg 20 bb\npkg c 1.0 h.apkg 30 cc\n") == 3, "idx-3");
    st_check(index_count("# comment\n\npkg a 1.0 f.apkg 10 aa\nnote x\n") == 1, "idx-skip");
    st_check(index_count("pkg a 1.0 f.apkg 10 aa\r\npkg b 2.0 g.apkg 20 bb\r\n") == 2, "idx-crlf");
    st_check(field_copy(b, sizeof(b), "pkg calc 1.0 calc.apkg 1234 ab", 1) && seq(b, "calc"), "idx-field-name");
    st_check(field_copy(b, sizeof(b), "pkg calc 1.0 calc.apkg 1234 ab", 2) && seq(b, "1.0"), "idx-field-ver");
    st_check(field_copy(b, sizeof(b), "pkg calc 1.0 calc.apkg 1234 ab", 3) && seq(b, "calc.apkg"), "idx-field-file");
    st_check(field_copy(b, sizeof(b), "pkg calc 1.0 calc.apkg 1234 ab", 5) && seq(b, "ab"), "idx-field-sha");
    st_check(!field_copy(b, sizeof(b), "pkg calc 1.0", 5), "idx-field-missing");
    /* catalog */
    st_check(catalog_count("Calc|Calc|demo|http://h/c.apkg\nClock|Clock|demo|http://h/k.apkg\n") == 2, "cat-2");
    st_check(catalog_count("# c\n\nCalc|Calc|demo|http://h/c.apkg\nbadline\n") == 1, "cat-skip");
    st_check(catalog_count("") == 0, "cat-empty");
    st_check(catalog_first_name("Calc|Calc|demo|http://h/c.apkg\n", b, sizeof(b)) && seq(b, "Calc"), "cat-first");
    st_check(!catalog_first_name("# only\n", b, sizeof(b)), "cat-first-none");
    /* UPDATE.TXT kv */
    st_check(kv_u64("size=12345\nsha256=abcdef\nver=6.9-P11-fix99\n", "size", &v) && v == 12345, "kv-size");
    st_check(kv_get("size=12345\nsha256=abcdef\nver=6.9-P11-fix99\n", "sha256", b, sizeof(b)) && seq(b, "abcdef"), "kv-sha");
    st_check(kv_get("size=12345\nsha256=abcdef\nver=6.9-P11-fix99\n", "ver", b, sizeof(b)) && seq(b, "6.9-P11-fix99"), "kv-ver");
    st_check(!kv_get("size=12345\n", "ver", b, sizeof(b)), "kv-missing");
    st_check(!kv_u64("size=abc\n", "size", &v), "kv-badsize");
    st_check(kv_get("size=12345\r\nver=6.9\r\n", "ver", b, sizeof(b)) && seq(b, "6.9"), "kv-crlf");
    /* version compare */
    st_check(ver_cmp("6.9", "6.9") == 0, "ver-eq");
    st_check(ver_cmp("6.9", "6.9-P11-fix99") == 1, "ver-diff");
    st_check(ver_cmp("6.9", "") == -1, "ver-empty");
    /* /SYS.CFG sigpol edit */
    {
        char out[256]; int n;
        n = syscfg_set_sigpol("theme=1\nsigpol=0\nbg=2\n", 22, 1, out, sizeof(out));
        st_check(n > 0 && seq(out, "theme=1\nsigpol=1\nbg=2\n"), "cfg-replace-1");
        n = syscfg_set_sigpol("theme=1\nsigpol=1\n", 17, 0, out, sizeof(out));
        st_check(n > 0 && seq(out, "theme=1\nsigpol=0\n"), "cfg-replace-0");
        n = syscfg_set_sigpol("theme=1\nbg=2\n", 13, 1, out, sizeof(out));
        st_check(n > 0 && seq(out, "theme=1\nbg=2\nsigpol=1\n"), "cfg-append");
        st_check(syscfg_get_sigpol("theme=1\nsigpol=1\n", 17) == 1, "cfg-get-1");
        st_check(syscfg_get_sigpol("theme=1\n", 8) == -1, "cfg-get-absent");
        n = syscfg_set_sigpol("theme=1\r\nsigpol=0\r\n", 19, 1, out, sizeof(out));
        st_check(n > 0 && seq(out, "theme=1\r\nsigpol=1\r\n"), "cfg-crlf");
    }
    /* /SOFTWARE.CFG channel */
    st_check(swcfg_get_channel("update_channel=http://h:8123\n", 29, b, sizeof(b)) && seq(b, "http://h:8123"), "swc-get");
    st_check(!swcfg_get_channel("foo=1\n", 6, b, sizeof(b)), "swc-get-absent");
    {
        char out[256]; int n;
        n = swcfg_set_channel("update_channel=http://a\n", 25, "http://b:8123", out, sizeof(out));
        st_check(n > 0 && seq(out, "update_channel=http://b:8123\n"), "swc-replace");
        n = swcfg_set_channel("", 0, "http://b:8123", out, sizeof(out));
        st_check(n > 0 && seq(out, "update_channel=http://b:8123\n"), "swc-append");
    }
    /* URL validation */
    st_check(url_ok("http://192.168.101.18:8123"), "url-ok");
    st_check(!url_ok("https://example.com"), "url-https-no");
    st_check(!url_ok(""), "url-empty-no");
    st_check(!url_ok("http://"), "url-bare-no");
    { char u[64]; scpy(u, "http://h:8123///", sizeof(u)); url_strip_slash(u); st_check(seq(u, "http://h:8123"), "url-strip"); }
    st_check(join_url(b, sizeof(b), "http://h:8123", "INDEX.TXT") && seq(b, "http://h:8123/INDEX.TXT"), "url-join");
    st_check(join_url(b, sizeof(b), "http://h:8123/", "INDEX.TXT") && seq(b, "http://h:8123/INDEX.TXT"), "url-join-slash");
    /* installed .list helpers */
    st_check(ends_with("calc.list", ".list"), "list-suffix-yes");
    st_check(!ends_with("INDEX", ".list"), "list-suffix-no");
    list_name("calc.list", b2, sizeof(b2));
    st_check(seq(b2, "calc"), "list-name");
    {
        char num[16]; sdec(num, (u64)st_pass);
        puts1("SW-SELFTEST PASS "); puts1(num); puts1("/"); sdec(num, (u64)st_total); puts1(num); puts1("\n");
    }
}

/* ---- model ---- */
#define REPO_CAP 192
#define URL_CAP 200
#define IDX_CAP 16384
#define CAT_CAP 16384
#define SYS_CAP 1024
#define SWC_CAP 512

static char g_version[32] = "6.9";
static char g_repo[REPO_CAP];
static int g_repo_set;
static int g_idx_count = -1;      /* -1 = no INDEX file */
static int g_inst_count;
static char g_inst_names[16][32];
static char g_store_url[URL_CAP];
static int g_store_custom;        /* 1 = from /STORE.CFG, 0 = compiled default */
static int g_cat_count = -1;      /* -1 = never refreshed this session */
static char g_channel[REPO_CAP];
static int g_channel_set;
static char g_upd_ver[32];
static u64 g_upd_size;
static char g_upd_sha[65];
static int g_upd_state;           /* 0 never, 1 up-to-date, 2 version differs, -1 check failed */
static int g_sigpol = -1;         /* -1 = /SYS.CFG unreadable/absent */
static int g_pubkey_override;
static char g_status[160];
static char g_prev_field[160]; /* last field line drawn (for O(1) keystroke repaint) */
static char g_fetch_buf[IDX_CAP];

static void set_status(const char *s) { scpy(g_status, s, sizeof(g_status)); puts1("SW-STATUS "); puts1(s); puts1("\n"); }

static void load_all(void) {
    char uname_buf[160];
    sys_uname(uname_buf);
    if (uname_buf[64]) scpy(g_version, uname_buf + 64, sizeof(g_version));
    /* pkg repo */
    {
        char b[REPO_CAP + 8];
        int n = read_file_all("/var/lib/pkg/REPO", b, sizeof(b) - 1);
        if (n > 0) {
            b[n] = 0;
            while (n > 0 && (b[n-1] == '\n' || b[n-1] == '\r' || b[n-1] == ' ')) b[--n] = 0;
            if (n > 0) { scpy(g_repo, b, sizeof(g_repo)); g_repo_set = 1; }
        }
        int ni = read_file_all("/var/lib/pkg/INDEX", g_fetch_buf, IDX_CAP - 1);
        if (ni >= 0) { g_fetch_buf[ni] = 0; g_idx_count = index_count(g_fetch_buf); }
        else g_idx_count = -1;
        /* installed: enumerate /var/lib/pkg/ - .list files */
        g_inst_count = 0;
        for (int i = 0; i < 64 && g_inst_count < 16; i++) {
            char dent[80];
            if (sys_getdents("/var/lib/pkg", i, dent) < 0) break;
            if (*(u64 *)(dent + 72)) continue; /* dir */
            if (ends_with(dent, ".list")) {
                list_name(dent, g_inst_names[g_inst_count], 32);
                g_inst_count++;
            }
        }
    }
    /* store catalog url */
    {
        char b[URL_CAP + 8];
        int n = read_file_all("/STORE.CFG", b, sizeof(b) - 1);
        if (n > 0) {
            b[n] = 0;
            while (n > 0 && (b[n-1] == '\n' || b[n-1] == '\r' || b[n-1] == ' ' || b[n-1] == '\t')) b[--n] = 0;
            int st = 0; while (b[st] == ' ' || b[st] == '\t') st++;
            if (n - st >= 8 && seqn(b + st, "http://", 7)) {
                scpy(g_store_url, b + st, sizeof(g_store_url));
                g_store_custom = 1;
            }
        }
        if (!g_store_custom) scpy(g_store_url, "http://192.168.101.18:8123/catalog.txt", sizeof(g_store_url));
    }
    /* update channel (app-owned config) */
    {
        char b[SWC_CAP];
        int n = read_file_all("/SOFTWARE.CFG", b, sizeof(b) - 1);
        if (n > 0) {
            b[n] = 0;
            if (swcfg_get_channel(b, n, g_channel, sizeof(g_channel))) g_channel_set = 1;
        }
    }
    /* sigpol from /SYS.CFG */
    {
        char b[SYS_CAP];
        int n = read_file_all("/SYS.CFG", b, sizeof(b) - 1);
        if (n >= 0) { b[n] = 0; g_sigpol = syscfg_get_sigpol(b, n); }
        else g_sigpol = -1;
    }
    /* publisher key override present? */
    g_pubkey_override = (read_file_all("/PUBKEY.HEX", g_fetch_buf, 64) >= 64);
    /* serial markers for the smoke harness */
    puts1("SW-LOAD repo="); puts1(g_repo_set ? g_repo : "(none)"); puts1("\n");
    { char nb[16]; sdec(nb, (u64)(g_idx_count < 0 ? 0 : g_idx_count)); puts1("SW-LOAD index="); puts1(nb); puts1(" installed="); sdec(nb, (u64)g_inst_count); puts1(nb); puts1("\n"); }
    puts1("SW-LOAD store="); puts1(g_store_url); puts1(g_store_custom ? " custom=1\n" : " custom=0\n");
    puts1("SW-LOAD channel="); puts1(g_channel_set ? g_channel : "(none)"); puts1("\n");
    { char nb[16]; sdec(nb, (u64)(g_sigpol < 0 ? 9 : g_sigpol)); puts1("SW-LOAD sigpol="); puts1(nb); puts1(" pubkey_override="); sdec(nb, (u64)g_pubkey_override); puts1(nb); puts1("\n"); }
    puts1("SW-LOAD version="); puts1(g_version); puts1("\n");
}

/* ---- actions (real mechanisms only) ---- */
#define WW 560
#define WH 480
#define COL_BG 0x141C26u
#define COL_PANEL 0x1B2530u
#define COL_BTN 0x2E3947u
#define COL_BTN_ON 0x3D6B8Eu
#define COL_TEXT 0xF2F5F7u
#define COL_DIM 0x9FB6C2u
#define COL_GREEN 0x2E9E4Fu
#define COL_RED 0xD23B2Eu
#define COL_AMBER 0xD4A017u
#define COL_FIELD 0x0D141Bu
#define COL_BORDER 0x5B7A99u

static int gwin;
static int edit_mode; /* 0 none, 1 repo, 2 store, 3 channel */
static char edit_buf[REPO_CAP];
static char upd_result[128];

static void marker_num(const char *tag, u64 v) {
    char b[160]; int n = 0;
    const char *p = tag; while (*p) b[n++] = *p++;
    char t[20]; sdec(t, v); for (int i = 0; t[i]; i++) b[n++] = t[i];
    b[n++] = '\n'; b[n] = 0; puts1(b);
}

/* refresh pkg source: fetch <repo>/INDEX.TXT, write INDEX + REPO (pkg_update's
 * exact file effects, done from userland) */
static void do_refresh_pkg(void) {
    if (!g_repo_set || !url_ok(g_repo)) { set_status("未设置软件源：先点 改源"); return; }
    char url[REPO_CAP + 16];
    if (!join_url(url, sizeof(url), g_repo, "INDEX.TXT")) { set_status("源地址过长"); return; }
    set_status("正在取回索引…");
    int n = sys_http_get(url, g_fetch_buf, IDX_CAP);
    if (n < 0) { set_status("取回索引失败：网络或源不可达"); puts1("SW-PKG-REFRESH FAIL\n"); return; }
    g_fetch_buf[n] = 0;
    int cnt = index_count(g_fetch_buf);
    if (write_file_all("/var/lib/pkg/INDEX", g_fetch_buf, n) < 0) { set_status("写 /var/lib/pkg/INDEX 失败"); return; }
    if (write_file_all("/var/lib/pkg/REPO", g_repo, slen(g_repo)) < 0) { set_status("写 /var/lib/pkg/REPO 失败"); return; }
    g_idx_count = cnt;
    puts1("SW-PKG-REFRESH count="); marker_num("", (u64)cnt);
    set_status("软件源已刷新");
}
/* refresh store catalog: fetch the catalog URL, count apps (read-only check) */
static void do_refresh_catalog(void) {
    int n = sys_http_get(g_store_url, g_fetch_buf, CAT_CAP);
    if (n < 0) { set_status("取回目录失败：网络或源不可达"); puts1("SW-STORE-REFRESH FAIL\n"); return; }
    g_fetch_buf[n] = 0;
    int cnt = catalog_count(g_fetch_buf);
    g_cat_count = cnt;
    char first[32];
    catalog_first_name(g_fetch_buf, first, sizeof(first));
    puts1("SW-STORE-REFRESH count="); { char nb[16]; sdec(nb, (u64)cnt); puts1(nb); }
    puts1(" first="); puts1(first); puts1("\n");
    set_status("商店目录已刷新");
}
/* check system update: fetch <channel>/UPDATE.TXT, compare ver with uname */
static void do_check_update(void) {
    if (!g_channel_set || !url_ok(g_channel)) { set_status("未设置更新通道：先点 改通道"); return; }
    char url[REPO_CAP + 16];
    if (!join_url(url, sizeof(url), g_channel, "UPDATE.TXT")) { set_status("通道地址过长"); return; }
    set_status("正在检查更新…");
    int n = sys_http_get(url, g_fetch_buf, 4096);
    if (n < 0) { g_upd_state = -1; scpy(upd_result, "检查失败：网络或通道不可达", sizeof(upd_result)); puts1("SW-UPDATE-CHECK FAIL\n"); set_status("检查更新失败"); return; }
    g_fetch_buf[n] = 0;
    u64 sz = 0;
    kv_u64(g_fetch_buf, "size", &sz);
    kv_get(g_fetch_buf, "sha256", g_upd_sha, sizeof(g_upd_sha));
    if (!kv_get(g_fetch_buf, "ver", g_upd_ver, sizeof(g_upd_ver))) g_upd_ver[0] = 0;
    g_upd_size = sz;
    int c = ver_cmp(g_version, g_upd_ver);
    if (c == 0) { g_upd_state = 1; scpy(upd_result, "已是最新版本", sizeof(upd_result)); }
    else if (c == 1) { g_upd_state = 2; scpy(upd_result, "有新版本：", sizeof(upd_result)); scat(upd_result, sizeof(upd_result), g_upd_ver); }
    else { g_upd_state = -1; scpy(upd_result, "通道无版本信息", sizeof(upd_result)); }
    puts1("SW-UPDATE-CHECK ver="); puts1(g_upd_ver); puts1(" size="); { char nb[24]; sdec(nb, g_upd_size); puts1(nb); }
    puts1(" state="); { char nb[8]; sdec(nb, (u64)(g_upd_state < 0 ? 9 : g_upd_state)); puts1(nb); } puts1("\n");
    set_status("检查完成");
}
/* toggle sigpol in /SYS.CFG (preserving other keys); takes effect after reboot */
static void do_toggle_sigpol(void) {
    if (g_sigpol < 0) {
        /* no /SYS.CFG yet: create one holding only the policy line (all
         * other keys keep their defaults on next boot) */
        int w = write_file_all("/SYS.CFG", "sigpol=1\n", 9);
        if (w < 0) { set_status("写 /SYS.CFG 失败"); return; }
        g_sigpol = 1;
    } else {
        char cur[SYS_CAP];
        int n = read_file_all("/SYS.CFG", cur, sizeof(cur) - 1);
        if (n < 0) { set_status("读 /SYS.CFG 失败"); return; }
        if (n >= SYS_CAP - 1) { set_status("/SYS.CFG 过大，拒绝改写"); return; }
        cur[n] = 0;
        char out[SYS_CAP + 16];
        int m = syscfg_set_sigpol(cur, n, g_sigpol ? 0 : 1, out, sizeof(out));
        if (m < 0) { set_status("改写 /SYS.CFG 失败"); return; }
        if (write_file_all("/SYS.CFG", out, m) < 0) { set_status("写 /SYS.CFG 失败"); return; }
        g_sigpol = g_sigpol ? 0 : 1;
    }
    puts1("SW-SIGPOL val="); { char nb[8]; sdec(nb, (u64)g_sigpol); puts1(nb); } puts1("\n");
    set_status("签名策略已改，重启后生效");
}
static void apply_edit(void) {
    if (!url_ok(edit_buf)) { set_status("地址须以 http:// 开头"); return; }
    url_strip_slash(edit_buf);
    if (edit_mode == 1) {
        scpy(g_repo, edit_buf, sizeof(g_repo));
        g_repo_set = 1;
        do_refresh_pkg();
    } else if (edit_mode == 2) {
        char out[URL_CAP + 2];
        int n = slen(edit_buf);
        for (int i = 0; i < n; i++) out[i] = edit_buf[i];
        out[n++] = '\n'; out[n] = 0;
        if (write_file_all("/STORE.CFG", out, n) < 0) { set_status("写 /STORE.CFG 失败"); return; }
        scpy(g_store_url, edit_buf, sizeof(g_store_url));
        g_store_custom = 1;
        g_cat_count = -1;
        puts1("SW-STORE-SAVED "); puts1(g_store_url); puts1("\n");
        set_status("目录地址已保存，重启后生效");
    } else if (edit_mode == 3) {
        char out[SWC_CAP];
        int m;
        /* preserve any other lines already in /SOFTWARE.CFG */
        char cur[SWC_CAP];
        int n = read_file_all("/SOFTWARE.CFG", cur, sizeof(cur) - 1);
        if (n > 0) {
            cur[n] = 0;
            m = swcfg_set_channel(cur, n, edit_buf, out, sizeof(out));
        } else {
            m = swcfg_set_channel("", 0, edit_buf, out, sizeof(out));
        }
        if (m < 0) { set_status("保存通道失败"); return; }
        if (write_file_all("/SOFTWARE.CFG", out, m) < 0) { set_status("写 /SOFTWARE.CFG 失败"); return; }
        scpy(g_channel, edit_buf, sizeof(g_channel));
        g_channel_set = 1;
        g_upd_state = 0; upd_result[0] = 0;
        puts1("SW-CHANNEL-SAVED "); puts1(g_channel); puts1("\n");
        set_status("更新通道已保存");
    }
    edit_mode = 0; edit_buf[0] = 0;
}

/* ---- GUI (native syscalls 40/80-84/44; layered drawing) ---- */
static u32 band[WW * 16];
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

static void fill_rect(int x, int y, int w, int h, u32 color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > WW) w = WW - x;
    if (y + h > WH) h = WH - y;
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
/* truncate an ASCII URL with "..." (URLs are ASCII, no UTF-8 split risk) */
static void trunc_url(const char *u, char *dst, int maxch) {
    int n = slen(u);
    if (n <= maxch) { scpy(dst, u, maxch + 1); return; }
    for (int i = 0; i < maxch - 3; i++) dst[i] = u[i];
    dst[maxch - 3] = '.'; dst[maxch - 2] = '.'; dst[maxch - 1] = '.'; dst[maxch] = 0;
}

/* layout (content coords; window (330,80) 560x480, content 456 high) */
#define BTN_REFRESH_PKG_X 10
#define BTN_Y1 80
#define BTN_W 140
#define BTN_H 24
#define BTN_EDIT_X 160
#define BTN_EDIT_W 70

static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, COL_BG);
    fill_rect(0, 24, WW, 2, COL_BORDER);
    fill_rect(0, 110, WW, 2, COL_BORDER);
    fill_rect(0, 196, WW, 2, COL_BORDER);
    fill_rect(0, 282, WW, 2, COL_BORDER);
    fill_rect(0, 350, WW, 2, COL_BORDER);
    /* buttons */
    fill_rect(BTN_REFRESH_PKG_X, BTN_Y1, BTN_W, BTN_H, COL_BTN_ON);
    fill_rect(BTN_EDIT_X, BTN_Y1, BTN_EDIT_W, BTN_H, COL_BTN);
    fill_rect(10, 166, BTN_W, BTN_H, COL_BTN_ON);
    fill_rect(160, 166, BTN_EDIT_W, BTN_H, COL_BTN);
    fill_rect(10, 252, BTN_W, BTN_H, COL_BTN_ON);
    fill_rect(160, 252, BTN_EDIT_W, BTN_H, COL_BTN);
    fill_rect(10, 320, 170, BTN_H, COL_BTN_ON);
    /* edit field */
    fill_rect(10, 362, 540, 24, edit_mode ? 0x1E3A4Cu : COL_FIELD);
}
static void build_field_line(char *b, int cap);
static void draw_text(void) {
    char b[160];
    text2(gwin, 10, 6, 16, COL_TEXT, "软件和更新");
    b[0] = 0; scat(b, sizeof(b), "当前版本：Alex OS ");
    scat(b, sizeof(b), g_version);
    text2(gwin, 200, 8, 14, COL_DIM, b);
    /* section A: pkg source */
    text2(gwin, 10, 28, 15, COL_TEXT, "软件源 (pkg)");
    b[0] = 0; scat(b, sizeof(b), "源：");
    if (g_repo_set) { char t[56]; trunc_url(g_repo, t, 52); scat(b, sizeof(b), t); }
    else scat(b, sizeof(b), "（未设置）");
    text2(gwin, 10, 46, 14, COL_DIM, b);
    b[0] = 0; scat(b, sizeof(b), "索引：");
    if (g_idx_count >= 0) { char nb[16]; sdec(nb, (u64)g_idx_count); scat(b, sizeof(b), nb); scat(b, sizeof(b), " 个软件包"); }
    else scat(b, sizeof(b), "无缓存（先刷新）");
    scat(b, sizeof(b), " · 已装 ");
    { char nb[16]; sdec(nb, (u64)g_inst_count); scat(b, sizeof(b), nb); scat(b, sizeof(b), " 个"); }
    text2(gwin, 10, 64, 14, COL_DIM, b);
    text2(gwin, 22, 86, 14, COL_TEXT, "刷新软件源");
    text2(gwin, 172, 86, 14, COL_TEXT, "改源");
    /* section B: store catalog */
    text2(gwin, 10, 114, 15, COL_TEXT, "商店目录");
    b[0] = 0; scat(b, sizeof(b), "目录：");
    { char t[56]; trunc_url(g_store_url, t, 50); scat(b, sizeof(b), t); }
    if (!g_store_custom) scat(b, sizeof(b), "（默认）");
    text2(gwin, 10, 132, 14, COL_DIM, b);
    b[0] = 0; scat(b, sizeof(b), "应用：");
    if (g_cat_count >= 0) { char nb[16]; sdec(nb, (u64)g_cat_count); scat(b, sizeof(b), nb); scat(b, sizeof(b), " 个"); }
    else scat(b, sizeof(b), "未刷新");
    text2(gwin, 10, 150, 14, COL_DIM, b);
    text2(gwin, 22, 172, 14, COL_TEXT, "刷新目录");
    text2(gwin, 172, 172, 14, COL_TEXT, "改目录");
    /* section C: system update */
    text2(gwin, 10, 200, 15, COL_TEXT, "系统更新");
    b[0] = 0; scat(b, sizeof(b), "通道：");
    if (g_channel_set) { char t[56]; trunc_url(g_channel, t, 50); scat(b, sizeof(b), t); }
    else scat(b, sizeof(b), "（未设置）");
    text2(gwin, 10, 218, 14, COL_DIM, b);
    b[0] = 0; scat(b, sizeof(b), "检查：");
    if (g_upd_state == 0) scat(b, sizeof(b), "未检查");
    else if (g_upd_state == 1) scat(b, sizeof(b), "已是最新版本");
    else if (g_upd_state == 2) { scat(b, sizeof(b), "有新版本 "); scat(b, sizeof(b), g_upd_ver); }
    else scat(b, sizeof(b), upd_result);
    text2(gwin, 10, 236, 14, COL_DIM, b);
    text2(gwin, 22, 258, 14, COL_TEXT, "检查更新");
    text2(gwin, 172, 258, 14, COL_TEXT, "改通道");
    /* section D: signature policy */
    text2(gwin, 10, 286, 15, COL_TEXT, "签名策略");
    b[0] = 0; scat(b, sizeof(b), "签名：");
    if (g_sigpol < 0) scat(b, sizeof(b), "未知（无 /SYS.CFG）");
    else scat(b, sizeof(b), g_sigpol ? "仅限已签" : "允许无签");
    scat(b, sizeof(b), " · 重启后生效");
    if (g_pubkey_override) scat(b, sizeof(b), " · 密钥已被 /PUBKEY.HEX 覆盖");
    text2(gwin, 10, 304, 14, COL_DIM, b);
    text2(gwin, 22, 326, 14, COL_TEXT, "切换签名策略");
    /* edit field */
    if (edit_mode) {
        build_field_line(b, sizeof(b));
        text2(gwin, 16, 368, 14, COL_TEXT, b);
        scpy(g_prev_field, b, sizeof(g_prev_field));
    } else {
        text2(gwin, 16, 368, 14, COL_DIM, "点 改源 / 改目录 / 改通道 后在此输入新地址，回车确认");
        g_prev_field[0] = 0;
    }
    /* status + honest notes */
    text2(gwin, 10, 394, 14, COL_AMBER, g_status);
    text2(gwin, 10, 414, 13, COL_DIM, "安装/删除软件包：终端 pkg install/remove");
    text2(gwin, 10, 432, 13, COL_DIM, "安装系统更新：终端 update <通道地址>；槽状态：终端 update");
}
static void build_field_line(char *b, int cap) {
    b[0] = 0;
    scat(b, cap, edit_mode == 1 ? "改源：" : edit_mode == 2 ? "改目录：" : "改通道：");
    scat(b, cap, edit_buf);
    scat(b, cap, "_");
}
/* O(1) keystroke repaint: erase the previously drawn field line by
 * redrawing it in the field background colour, then draw the new line.
 * text2 has a transparent background, so a bare redraw would leave ghost
 * glyphs on backspace; the erase pass repaints the old glyphs in bg
 * colour (solid glyph cores blend to exactly the bg colour). */
static void draw_field_line(void) {
    char b[160];
    if (g_prev_field[0]) text2(gwin, 16, 368, 14, 0x1E3A4Cu, g_prev_field);
    build_field_line(b, sizeof(b));
    text2(gwin, 16, 368, 14, COL_TEXT, b);
    scpy(g_prev_field, b, sizeof(g_prev_field));
}
static void draw_all(void) { draw_rects(); canvas_show(gwin); draw_text(); }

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
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_TAB 40
#define KC_SPACE 41
#define KC_MINUS 42
#define KC_EQUAL 43
#define KC_LBRACKET 44
#define KC_RBRACKET 45
#define KC_BACKSLASH 46
#define KC_SEMICOLON 47
#define KC_APOSTROPHE 48
#define KC_GRAVE 49
#define KC_COMMA 50
#define KC_DOT 51
#define KC_SLASH 52
#define KC_UP 69
#define KC_DOWN 68
#define KC_DELETE 70
#define KC_HOME 71
#define KC_END 72
#define KC_PAGEUP 73
#define KC_PAGEDOWN 74

static char easc(u8 code, u8 mods) {
    int sh = (mods & 0x22) != 0;
    if (code >= KC_A && code <= KC_Z) { char c = (char)('a' + (code - KC_A)); return sh ? (char)(c - 32) : c; }
    if (code >= KC_1 && code <= KC_1 + 8) return sh ? "!@#$%^&*("[code - KC_1] : (char)('1' + (code - KC_1));
    if (code == KC_0) return sh ? ')' : '0';
    if (code == KC_SPACE) return ' ';
    if (code == KC_MINUS) return sh ? '_' : '-';
    if (code == KC_EQUAL) return sh ? '+' : '=';
    if (code == KC_LBRACKET) return sh ? '{' : '[';
    if (code == KC_RBRACKET) return sh ? '}' : ']';
    if (code == KC_BACKSLASH) return sh ? '|' : '\\';
    if (code == KC_SEMICOLON) return sh ? ':' : ';';
    if (code == KC_APOSTROPHE) return sh ? '"' : '\'';
    if (code == KC_GRAVE) return sh ? '~' : '`';
    if (code == KC_COMMA) return sh ? '<' : ',';
    if (code == KC_DOT) return sh ? '>' : '.';
    if (code == KC_SLASH) return sh ? '?' : '/';
    return 0;
}

static void start_edit(int mode) {
    edit_mode = mode;
    if (mode == 1) scpy(edit_buf, g_repo_set ? g_repo : "http://", sizeof(edit_buf));
    else if (mode == 2) scpy(edit_buf, g_store_url, sizeof(edit_buf));
    else if (mode == 3) scpy(edit_buf, g_channel_set ? g_channel : "http://", sizeof(edit_buf));
    set_status("输入新地址，回车确认，Esc 取消");
}
static void on_click(int x, int y) {
    if (in_rect(x, y, 10, 80, 140, 24)) { do_refresh_pkg(); draw_all(); return; }
    if (in_rect(x, y, 160, 80, 70, 24)) { start_edit(1); draw_all(); return; }
    if (in_rect(x, y, 10, 166, 140, 24)) { do_refresh_catalog(); draw_all(); return; }
    if (in_rect(x, y, 160, 166, 70, 24)) { start_edit(2); draw_all(); return; }
    if (in_rect(x, y, 10, 252, 140, 24)) { do_check_update(); draw_all(); return; }
    if (in_rect(x, y, 160, 252, 70, 24)) { start_edit(3); draw_all(); return; }
    if (in_rect(x, y, 10, 320, 170, 24)) { do_toggle_sigpol(); draw_all(); return; }
    if (in_rect(x, y, 10, 362, 540, 24)) { if (!edit_mode) set_status("先点 改源 / 改目录 / 改通道"); draw_all(); return; }
}
static void on_key(u32 code, u32 mods) {
    if (code == KC_ESC) {
        if (edit_mode) { edit_mode = 0; edit_buf[0] = 0; set_status("已取消编辑"); }
        return;
    }
    if (!edit_mode) {
        if (code == KC_1) do_refresh_pkg();
        else if (code == KC_2) start_edit(1);
        else if (code == KC_3) do_refresh_catalog();
        else if (code == KC_4) start_edit(2);
        else if (code == KC_5) do_check_update();
        else if (code == KC_6) start_edit(3);
        else if (code == KC_7) do_toggle_sigpol();
        return;
    }
    if (code == KC_ENTER) { apply_edit(); return; }
    if (code == KC_BACKSPACE) {
        int n = slen(edit_buf);
        if (n > 0) edit_buf[n - 1] = 0;
        return;
    }
    {
        char c = easc((u8)code, (u8)mods);
        if (c) {
            int n = slen(edit_buf);
            if (n + 1 < (int)sizeof(edit_buf)) { edit_buf[n] = c; edit_buf[n + 1] = 0; }
        }
    }
}

#ifndef HOST_TEST
void _start(void) {
    puts1("SOFTWARE start\n");
    selftest();
    /* explicit state init (never trust .bss on this boot chain) */
    gwin = -1; edit_mode = 0; edit_buf[0] = 0; upd_result[0] = 0;
    g_repo[0] = 0; g_repo_set = 0; g_idx_count = -1; g_inst_count = 0;
    g_store_url[0] = 0; g_store_custom = 0; g_cat_count = -1;
    g_channel[0] = 0; g_channel_set = 0; g_upd_ver[0] = 0; g_upd_size = 0; g_upd_sha[0] = 0;
    g_upd_state = 0; g_sigpol = -1; g_pubkey_override = 0; g_status[0] = 0;
    load_all();
    set_status("已加载真实配置");
    int win = gui_open("Software", 330, 80, WW, WH);
    if (win < 0) { puts1("SOFTWARE nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("SOFTWARE canvas fail\n");
    draw_all();
    puts1("SOFTWARE-OK window open\n");
    u32 ev[4];
    int r = 0;
    for (;;) {
        r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        if (r == 4) {
            int ex = (int)ev[1], ey = (int)ev[2];
            int btns = (int)ev[3] & 1;
            if (btns) on_click(ex, ey);
        } else if (r == 3 && ev[1] == 1) {
            /* r2/r3 lesson: a full redraw per key cannot keep up with
             * sustained typing (each draw_text is ~20 vector-font text2
             * calls; ~2 s per redraw in TCG); the input ring overflows
             * and drops the oldest keys, so a typed URL lands mangled
             * (r2/r3: prefill + typed-suffix). While already editing,
             * repaint only the field line (erase + redraw, 2 text2
             * calls); any mode change still gets a full redraw. */
            int was_editing = edit_mode;
            on_key(ev[3], ev[2]);
            if (edit_mode && was_editing) draw_field_line();
            else draw_all();
        } else if (r == 1) {
            draw_text();
        }
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "SOFTWARE break r=";
        while (*p) b[n++] = *p++;
        char t[12]; sdec(t, (u64)r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("SOFTWARE closed\n");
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
