/* diskusage: Alex OS native disk-usage analyzer, read-only v1
   (second batch item 1, after B-1..B-5).
   Freestanding GUI app on the native int 0x80 syscalls (powerstat
   pattern). Scans the real mounted volume by recursive getdents walk
   (case 23) and aggregates per top-level directory + largest files.
   Honest scope, by source survey (see results/diskusage-report.md):
   - Volume total capacity: NOT reachable from native userland. The
     only capacity source is the synth file /sys/class/block/nvme0n1/
     size (fs_part_sectors, src/fs.c:50), and synth files are opened
     only by the LX openat path (src/process.c:5640); the native
     case-4 open goes straight to vfs_open and fails. /proc/mounts
     (fs type) is LX-only for the same reason. The app still attempts
     both reads (future-proof if the kernel ever exposes them) but
     shows "无数据" when they fail -- it never invents a capacity.
   - Free space: no source anywhere. fs_info.free_bytes is hard-set
     to 0 on every disk mount path (src/fs.c); sysinfo case 22
     total/free are RAM (PMM pages), not disk. Free is "无数据".
     total-minus-walked is NOT shown as free: the walk sums file
     contents only (metadata/inode overhead, deleted-open files and
     cluster slack are invisible to it), so that difference is not
     the true free space. The walked sum is labelled "文件合计",
     never "已用空间".
   - Directory sizes from getdents are ignored for aggregation (a
     directory entry's own size would double-count); a directory's
     total is the sum of the files under it, recursively.
   Read-only: no delete/clean button anywhere (deletion is a later
   version). Startup runs a self-test through the real scan/action
   path with an injected fake fs and prints DISK-SELFTEST. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
/* Host cross-check: syscalls stubbed; serial writes captured. */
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
/* strict decimal parse: -1 on empty / non-digit / overflow guard */
static i64 parse_u64(const char *s) {
    if (!s || !*s) return -1;
    u64 v = 0; int i = 0;
    for (; s[i]; i++) {
        if (s[i] < '0' || s[i] > '9') {
            if (s[i] == '\n' || s[i] == ' ' || s[i] == '\t') break;
            return -1;
        }
        v = v * 10 + (u64)(s[i] - '0');
        if (v > (u64)1 << 62) return -1;
    }
    if (i == 0) return -1;
    return (i64)v;
}
/* human size: "0 B" / "1023 B" / "1 KB" / "1023 KB" / "1.0 MB" / "1.5 MB" */
static void fmt_size(char *d, u64 bytes) {
    int n = 0;
    if (bytes < 1024) { dec_u64(d, bytes); while (d[n]) n++; d[n++] = ' '; d[n++] = 'B'; d[n] = 0; return; }
    if (bytes < (u64)1024 * 1024) {
        dec_u64(d, bytes / 1024); while (d[n]) n++;
        d[n++] = ' '; d[n++] = 'K'; d[n++] = 'B'; d[n] = 0; return;
    }
    {
        u64 mb = bytes / ((u64)1024 * 1024);
        u64 frac = (bytes % ((u64)1024 * 1024)) * 10 / ((u64)1024 * 1024);
        dec_u64(d, mb); while (d[n]) n++;
        d[n++] = '.'; d[n++] = (char)('0' + frac);
        d[n++] = ' '; d[n++] = 'M'; d[n++] = 'B'; d[n] = 0;
    }
}
/* bar width in px for value/max over a 300px track; max==0 -> 0 */
static int bar_w(u64 v, u64 max) {
    if (!max) return 0;
    return (int)(v * 300 / max);
}
static void join_path(char *dst, const char *dir, const char *name) {
    int n = 0;
    while (dir[n] && n < 120) { dst[n] = dir[n]; n++; }
    if (n == 0 || dst[n - 1] != '/') dst[n++] = '/';
    int i = 0;
    while (name[i] && n < 134) { dst[n++] = name[i++]; }
    dst[n] = 0;
}

/* ---- syscall layer: real syscalls, injectable fake fs for self-test ---- */
struct fakefs {
    const char *vol_size;   /* "/sys/class/block/nvme0n1/size" content, NULL = open fails */
    const char *mounts;     /* "/proc/mounts" content, NULL = open fails */
};
static const struct fakefs *inject_fs; /* set only by selftest() */

/* fake directory tree (injected):
   /            APPS(dir) PICS(dir) SYS.CFG(2048) KERNEL.ELF(1048576)
   /APPS        Calc(dir) README.TXT(512)
   /APPS/Calc   MANIFEST.TXT(128)
   /PICS        t1.png(65536) t2.jpg(131072)
   /D0..D7      nested chain; deep.bin(999999) sits past MAX_DEPTH
   totals: files 6, dirs 3, bytes 1247872, top file KERNEL.ELF */
static int fake_getdents(const char *path, int idx, char *out) {
    if (!inject_fs) return -2;
    struct ent { const char *name; u64 size; int isdir; };
    static const struct ent e_root[] = { { "APPS", 0, 1 }, { "PICS", 0, 1 }, { "SYS.CFG", 2048, 0 }, { "KERNEL.ELF", 1048576, 0 } };
    static const struct ent e_apps[] = { { "Calc", 0, 1 }, { "README.TXT", 512, 0 } };
    static const struct ent e_calc[] = { { "MANIFEST.TXT", 128, 0 } };
    static const struct ent e_pics[] = { { "t1.png", 65536, 0 }, { "t2.jpg", 131072, 0 } };
    static const struct ent e_d1[] = { { "D1", 0, 1 } };
    static const struct ent e_d2[] = { { "D2", 0, 1 } };
    static const struct ent e_d3[] = { { "D3", 0, 1 } };
    static const struct ent e_d4[] = { { "D4", 0, 1 } };
    static const struct ent e_d5[] = { { "D5", 0, 1 } };
    static const struct ent e_d6[] = { { "D6", 0, 1 } };
    static const struct ent e_d7[] = { { "D7", 0, 1 } };
    static const struct ent e_deep[] = { { "deep.bin", 999999, 0 } };
    const struct ent *tab = 0; int n = 0;
    if (seq_eq(path, "/")) { tab = e_root; n = 4; }
    else if (seq_eq(path, "/APPS")) { tab = e_apps; n = 2; }
    else if (seq_eq(path, "/APPS/Calc")) { tab = e_calc; n = 1; }
    else if (seq_eq(path, "/PICS")) { tab = e_pics; n = 2; }
    else if (seq_eq(path, "/D0")) { tab = e_d1; n = 1; }
    else if (seq_eq(path, "/D0/D1")) { tab = e_d2; n = 1; }
    else if (seq_eq(path, "/D0/D1/D2")) { tab = e_d3; n = 1; }
    else if (seq_eq(path, "/D0/D1/D2/D3")) { tab = e_d4; n = 1; }
    else if (seq_eq(path, "/D0/D1/D2/D3/D4")) { tab = e_d5; n = 1; }
    else if (seq_eq(path, "/D0/D1/D2/D3/D4/D5")) { tab = e_d6; n = 1; }
    else if (seq_eq(path, "/D0/D1/D2/D3/D4/D5/D6")) { tab = e_d7; n = 1; }
    else if (seq_eq(path, "/D0/D1/D2/D3/D4/D5/D6/D7")) { tab = e_deep; n = 1; }
    else return -1;
    if (idx < 0 || idx >= n) return -1;
    int i = 0;
    while (tab[idx].name[i] && i < 63) { out[i] = tab[idx].name[i]; i++; }
    for (; i < 64; i++) out[i] = 0;
    *(u64 *)(out + 64) = tab[idx].size;
    *(u64 *)(out + 72) = tab[idx].isdir ? 1 : 0;
    return 0;
}
static int fake_open_read(const char *path, char *buf, int cap) {
    if (!inject_fs) return -2;
    const char *v = 0;
    if (seq_eq(path, "/sys/class/block/nvme0n1/size")) v = inject_fs->vol_size;
    else if (seq_eq(path, "/proc/mounts")) v = inject_fs->mounts;
    if (!v) return -1;
    int n = 0; while (v[n] && n < cap - 1) { buf[n] = v[n]; n++; }
    buf[n] = 0; return n;
}
/* getdents: case 23 (idx=rcx, path=rdx, out=rsi); out = name[64], size@64, is_dir@72 */
static int sys_getdents(const char *path, int idx, char *out) {
    int f = fake_getdents(path, idx, out);
    if (f != -2) return f;
#ifdef HOST_TEST
    return -1;
#else
    return (int)sc3(23, (u64)idx, (u64)path, (u64)out);
#endif
}
/* open: case 4 takes path in rdx, flags in rsi (sc3(4, 0, path, flags)).
   NOTE: powerstat's sys_open_read used sc2(4, path, 0), which puts the
   path in rcx -- the kernel reads rdx, so that call always failed.
   B-5 never exercised the real path in the guest (has_ps was 0), so
   the bug was latent; this app uses the correct register placement. */
static int sys_open_read(const char *path, char *buf, int cap) {
    int f = fake_open_read(path, buf, cap);
    if (f != -2) return f;
#ifdef HOST_TEST
    return -1;
#else
    int fd = (int)sc3(4, 0, (u64)path, 0); /* open(path, O_RDONLY) */
    if (fd < 0) return -1;
    int n = (int)sc3(5, (u64)fd, (u64)buf, (u64)cap);
    sc1(6, (u64)fd);
    if (n < 0) return -1;
    if (n < cap) buf[n] = 0; else buf[cap - 1] = 0;
    return n;
#endif
}

/* ---- scan state ---- */
#define MAX_DIRS 64
#define MAX_FILES 64
#define MAX_DEPTH 6
#define MAX_TOTAL_ENTRIES 8192
struct dirrow { char name[64]; u64 size; u64 nfiles; };
struct filerow { char path[108]; u64 size; };
struct scanres {
    char root[128];
    int root_ok;
    u64 total_bytes; u64 nfiles; u64 ndirs; u64 nentries;
    int capped; int truncated;
    u64 root_files_size; u64 root_files_n;
    struct dirrow dirs[MAX_DIRS]; int ndirs_top;
    struct filerow files[MAX_FILES]; int nfiles_top;
};
static struct scanres S;
static int scan_count;

static int dirs_add(const char *name) {
    if (S.ndirs_top >= MAX_DIRS) { S.truncated = 1; return -1; }
    int k = S.ndirs_top++;
    int i = 0;
    while (name[i] && i < 63) { S.dirs[k].name[i] = name[i]; i++; }
    S.dirs[k].name[i] = 0;
    S.dirs[k].size = 0; S.dirs[k].nfiles = 0;
    return k;
}
static void files_add(const char *dir, const char *name, u64 size) {
    /* keep top MAX_FILES by size, sorted desc at scan end */
    if (S.nfiles_top < MAX_FILES) {
        int k = S.nfiles_top++;
        join_path(S.files[k].path, dir, name);
        S.files[k].size = size;
        return;
    }
    int worst = 0;
    for (int k = 1; k < S.nfiles_top; k++) if (S.files[k].size < S.files[worst].size) worst = k;
    if (size > S.files[worst].size) {
        join_path(S.files[worst].path, dir, name);
        S.files[worst].size = size;
    }
}
static void walk_rec(const char *path, int depth, int slot) {
    char ent[80];
    for (int idx = 0; idx < 1024; idx++) {
        if (S.nentries >= MAX_TOTAL_ENTRIES) { S.capped = 1; return; }
        if (sys_getdents(path, idx, ent) != 0) break;
        if (seq_eq(ent, ".") || seq_eq(ent, "..")) continue;
        u64 sz = *(u64 *)(ent + 64);
        int isdir = *(u64 *)(ent + 72) != 0;
        S.nentries++;
        if (isdir) {
            S.ndirs++;
            int nslot = slot;
            if (depth == 0) nslot = dirs_add(ent);
            if (depth + 1 <= MAX_DEPTH) {
                char child[140];
                join_path(child, path, ent);
                walk_rec(child, depth + 1, nslot);
            } else {
                S.capped = 1;
            }
        } else {
            S.nfiles++;
            S.total_bytes += sz;
            if (slot >= 0) { S.dirs[slot].size += sz; S.dirs[slot].nfiles++; }
            else { S.root_files_size += sz; S.root_files_n++; }
            files_add(path, ent, sz);
        }
    }
}
static void sort_rows(void) {
    for (int i = 1; i < S.ndirs_top; i++) {
        struct dirrow t = S.dirs[i]; int j = i - 1;
        while (j >= 0 && S.dirs[j].size < t.size) { S.dirs[j + 1] = S.dirs[j]; j--; }
        S.dirs[j + 1] = t;
    }
    for (int i = 1; i < S.nfiles_top; i++) {
        struct filerow t = S.files[i]; int j = i - 1;
        while (j >= 0 && S.files[j].size < t.size) { S.files[j + 1] = S.files[j]; j--; }
        S.files[j + 1] = t;
    }
}
/* quiet=1 suppresses DISK-SCAN lines (self-test runs); returns 1 if root readable */
static int run_scan(const char *root, int quiet) {
    S.root[0] = 0;
    { int i = 0; while (root[i] && i < 127) { S.root[i] = root[i]; i++; } S.root[i] = 0; }
    S.total_bytes = 0; S.nfiles = 0; S.ndirs = 0; S.nentries = 0;
    S.capped = 0; S.truncated = 0; S.root_files_size = 0; S.root_files_n = 0;
    S.ndirs_top = 0; S.nfiles_top = 0;
    char probe[80];
    S.root_ok = (sys_getdents(root, 0, probe) == 0);
    if (S.root_ok) walk_rec(root, 0, -1);
    sort_rows();
    scan_count++;
    if (!quiet) {
        char b[240]; int n = 0; const char *p = "DISK-SCAN root=";
        while (*p) b[n++] = *p++;
        { int i = 0; while (S.root[i]) b[n++] = S.root[i++]; }
        p = " files="; while (*p) b[n++] = *p++;
        dec_u64(b + n, S.nfiles); while (b[n]) n++;
        p = " dirs="; while (*p) b[n++] = *p++;
        dec_u64(b + n, S.ndirs); while (b[n]) n++;
        p = " used="; while (*p) b[n++] = *p++;
        dec_u64(b + n, S.total_bytes); while (b[n]) n++;
        p = " capped="; while (*p) b[n++] = *p++;
        b[n++] = (char)('0' + S.capped);
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
        for (int k = 0; k < S.ndirs_top; k++) {
            int m = 0; p = "DISK-DIR "; while (*p) b[m++] = *p++;
            { int i = 0; while (S.dirs[k].name[i]) b[m++] = S.dirs[k].name[i++]; }
            b[m++] = '=';
            dec_u64(b + m, S.dirs[k].size); while (b[m]) m++;
            b[m++] = '\n'; b[m] = 0;
            puts1(b);
        }
        for (int k = 0; k < S.nfiles_top; k++) {
            int m = 0; p = "DISK-FILE "; while (*p) b[m++] = *p++;
            { int i = 0; while (S.files[k].path[i]) b[m++] = S.files[k].path[i++]; }
            b[m++] = '=';
            dec_u64(b + m, S.files[k].size); while (b[m]) m++;
            b[m++] = '\n'; b[m] = 0;
            puts1(b);
        }
    }
    return S.root_ok;
}

/* ---- volume probe: capacity + fs type (both LX-only; native reads fail) ---- */
struct vol {
    int cap_ok; u64 cap_bytes; /* sectors*512 from /sys/.../size */
    int fs_ok; char fs[16];    /* type token from /proc/mounts line 1 */
};
static struct vol V;
static void parse_mounts(const char *buf, char *fs_out) {
    /* first line: "/dev/root / ext2 rw,relatime 0 0" -> 3rd token */
    int i = 0, tok = 0, start = -1;
    while (buf[i] && buf[i] != '\n') {
        if (buf[i] == ' ') { tok++; start = -1; i++; continue; }
        if (start < 0) { start = i; if (tok == 2) break; }
        i++;
    }
    if (tok != 2 || start < 0) { fs_out[0] = 0; return; }
    int n = 0;
    while (buf[start + n] && buf[start + n] != ' ' && buf[start + n] != '\n' && n < 15) {
        fs_out[n] = buf[start + n]; n++;
    }
    fs_out[n] = 0;
}
static void probe_volume(void) {
    char buf[256];
    V.cap_ok = 0; V.cap_bytes = 0; V.fs_ok = 0; V.fs[0] = 0;
    if (sys_open_read("/sys/class/block/nvme0n1/size", buf, (int)sizeof(buf)) >= 0) {
        i64 sec = parse_u64(buf);
        if (sec > 0) { V.cap_ok = 1; V.cap_bytes = (u64)sec * 512; }
    }
    if (sys_open_read("/proc/mounts", buf, (int)sizeof(buf)) >= 0) {
        parse_mounts(buf, V.fs);
        if (V.fs[0]) V.fs_ok = 1;
    }
    {
        char b[160]; int n = 0; const char *p = "DISK-VOL fstype=";
        while (*p) b[n++] = *p++;
        if (V.fs_ok) { int i = 0; while (V.fs[i]) b[n++] = V.fs[i++]; }
        else { p = "unknown"; while (*p) b[n++] = *p++; }
        p = " cap="; while (*p) b[n++] = *p++;
        if (V.cap_ok) { dec_u64(b + n, V.cap_bytes); while (b[n]) n++; }
        else { p = "nodata"; while (*p) b[n++] = *p++; }
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
}

/* ---- actions ---- */
#define A_SCAN 1
#define A_PATH_CHAR 2
#define A_PATH_BACKSPACE 3
#define A_PATH_ENTER 4
static char path_buf[128] = "/";
static int want_close;
static void do_action(int kind, int param) {
    if (kind == A_SCAN) {
        probe_volume();
        run_scan(path_buf, 0);
        char r[32]; int n = 0; const char *p = "DISK-REFRESH n=";
        while (*p) r[n++] = *p++;
        dec_u64(r + n, (u64)scan_count); while (r[n]) n++;
        r[n++] = '\n'; r[n] = 0;
        puts1(r);
    } else if (kind == A_PATH_CHAR) {
        int n = slen(path_buf);
        if (n < 120) { path_buf[n] = (char)param; path_buf[n + 1] = 0; }
    } else if (kind == A_PATH_BACKSPACE) {
        int n = slen(path_buf);
        if (n > 0) path_buf[n - 1] = 0;
    } else if (kind == A_PATH_ENTER) {
        do_action(A_SCAN, 0);
    }
}

/* ---- GUI (powerstat pattern: canvas fill_rect + text2) ---- */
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

#define WW 640
#define WH 600
static u32 band[WW * 16];
static int gwin;
static void fill_rect(int x, int y, int w, int h, u32 color) {
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(gwin, x, y + yy, w, bh, band);
    }
}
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
/* per-char pixel width, same model as text_w (CJK lead byte = size,
   UTF-8 continuation byte = 0, Latin = size*3/5+1) */
static int char_w(unsigned char c, int size) {
    if (c < 0x80) return size * 3 / 5 + 1;
    if ((c & 0xC0) != 0x80) return size;
    return 0;
}
/* truncate a name to fit maxw px at size: head + ".." */
static void trunc_name(char *d, const char *s, int maxw, int size) {
    int n = 0, w = 0;
    while (s[n]) {
        int cw = char_w((unsigned char)s[n], size);
        if (w + cw > maxw) break;
        d[n] = s[n]; n++; w += cw;
    }
    d[n] = 0;
    if (s[n]) { d[n++] = '.'; d[n++] = '.'; d[n] = 0; }
}
/* tail of a long path: "..." + last chars fitting maxw */
static void tail_path(char *d, const char *s, int maxw, int size) {
    int len = slen(s);
    if (text_w(s, size) <= maxw) { int i = 0; while (s[i]) { d[i] = s[i]; i++; } d[i] = 0; return; }
    d[0] = '.'; d[1] = '.'; d[2] = '.';
    int w = char_w('.', size) * 3;
    int i = len;
    while (i > 0) {
        int cw = char_w((unsigned char)s[i - 1], size);
        if (w + cw > maxw) break;
        i--;
        w += cw;
    }
    /* never start mid-character: back up to the lead byte */
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    int n = 3;
    while (s[i]) d[n++] = s[i++];
    d[n] = 0;
}

#define COL_BG 0x1a222c
#define COL_PANEL 0x2b3644
#define COL_BARBG 0x0d141b
#define COL_BAR 0x2f7fc1
#define COL_TXT 0xffffff
#define COL_DIM 0x9fb6c2

#define N_DIR_ROWS 8
#define N_FILE_ROWS 6
static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, COL_BG);
    /* volume panel */
    fill_rect(8, 56, WW - 16, 92, COL_PANEL);
    /* directory table bars */
    if (S.root_ok) {
        int rows = S.ndirs_top < N_DIR_ROWS ? S.ndirs_top : N_DIR_ROWS;
        u64 mx = rows > 0 ? S.dirs[0].size : 0;
        for (int k = 0; k < rows; k++) {
            int y = 178 + k * 24;
            fill_rect(230, y + 3, 300, 12, COL_BARBG);
            int bw = bar_w(S.dirs[k].size, mx);
            if (bw > 0) fill_rect(230, y + 3, bw, 12, COL_BAR);
        }
        if (S.root_files_n > 0) {
            int y = 178 + rows * 24;
            fill_rect(230, y + 3, 300, 12, COL_BARBG);
            int bw = bar_w(S.root_files_size, mx);
            if (bw > 0) fill_rect(230, y + 3, bw, 12, COL_BAR);
        }
    }
    /* path row */
    fill_rect(70, 530, 420, 28, COL_PANEL);
    fill_rect(500, 530, 120, 28, COL_PANEL);
}
static void draw_text(void) {
    char b[220];
    text2(gwin, 8, 8, 24, COL_TXT, "磁盘占用分析器");
    text2(gwin, 8, 38, 14, COL_DIM, "Disk Usage - read-only · 只读版");
    text2(gwin, 16, 64, 16, COL_TXT, "卷 /");
    {
        int n = 0; const char *p = "文件系统：";
        while (*p) b[n++] = *p++;
        p = V.fs_ok ? V.fs : "无数据"; while (*p) b[n++] = *p++;
        p = " · 总容量："; while (*p) b[n++] = *p++;
        if (V.cap_ok) { char t[32]; fmt_size(t, V.cap_bytes); int i = 0; while (t[i]) b[n++] = t[i++]; }
        else { p = "无数据"; while (*p) b[n++] = *p++; }
        p = " · 可用空间：无数据"; while (*p) b[n++] = *p++;
        b[n] = 0;
        text2(gwin, 16, 86, 16, COL_TXT, b);
    }
    {
        int n = 0; const char *p = "文件合计：";
        while (*p) b[n++] = *p++;
        char t[32]; fmt_size(t, S.total_bytes); int i = 0; while (t[i]) b[n++] = t[i++];
        p = "（扫描统计 · "; while (*p) b[n++] = *p++;
        dec_u64(b + n, S.nfiles); while (b[n]) n++;
        p = " 个文件 · "; while (*p) b[n++] = *p++;
        dec_u64(b + n, S.ndirs); while (b[n]) n++;
        p = " 个目录）"; while (*p) b[n++] = *p++;
        b[n] = 0;
        text2(gwin, 16, 108, 16, COL_TXT, b);
    }
    text2(gwin, 16, 130, 14, COL_DIM, "注：卷容量/空闲无原生查询接口（/sys 仅 LX 可读），不编数字");
    /* directory table */
    text2(gwin, 8, 158, 16, COL_DIM, "目录占用（按大小排序）");
    if (!S.root_ok) {
        text2(gwin, 16, 178, 16, COL_TXT, "无法读取该路径");
    } else {
        int rows = S.ndirs_top < N_DIR_ROWS ? S.ndirs_top : N_DIR_ROWS;
        u64 mx = rows > 0 ? S.dirs[0].size : 0;
        for (int k = 0; k < rows; k++) {
            int y = 178 + k * 24;
            char nm[40];
            trunc_name(nm, S.dirs[k].name, 200, 16);
            text2(gwin, 16, y, 16, COL_TXT, nm);
            char t[32]; fmt_size(t, S.dirs[k].size);
            text2(gwin, 540, y, 16, COL_TXT, t);
        }
        if (S.root_files_n > 0) {
            int y = 178 + rows * 24;
            text2(gwin, 16, y, 16, COL_TXT, "（本目录文件）");
            char t[32]; fmt_size(t, S.root_files_size);
            text2(gwin, 540, y, 16, COL_TXT, t);
        }
        if (S.capped) {
            int cy = 178 + rows * 24 + (S.root_files_n > 0 ? 24 : 0);
            text2(gwin, 16, cy, 14, COL_DIM, "…已达扫描上限，部分内容未计入");
        }
    }
    /* largest files */
    text2(gwin, 8, 382, 16, COL_DIM, "最大文件");
    {
        int rows = S.nfiles_top < N_FILE_ROWS ? S.nfiles_top : N_FILE_ROWS;
        for (int k = 0; k < rows; k++) {
            int y = 402 + k * 20;
            /* tp must hold tail_path's worst case: "..." + 45 latin
               chars at 480px/size-16 + NUL = 49 bytes. tp[48] wrote
               d[48] one byte past the end, zeroing the low byte of
               the loop bound `rows` on the stack; clang emits the
               loop as k != rows, so rows 6 -> 0 made k run away to
               434 and fault reading S.files[k].size past .lbss
               (2026-12-06 reverify round, #PF cr2=...14048). */
            char tp[64];
            tail_path(tp, S.files[k].path, 480, 16);
            text2(gwin, 16, y, 16, COL_TXT, tp);
            char t[32]; fmt_size(t, S.files[k].size);
            text2(gwin, 540, y, 16, COL_TXT, t);
        }
    }
    /* path row + footer */
    text2(gwin, 16, 536, 16, COL_TXT, "路径：");
    text2(gwin, 78, 536, 16, COL_TXT, path_buf);
    text_c(500, 536, 120, 16, COL_TXT, "扫描");
    text2(gwin, 8, 566, 14, COL_DIM, "回车扫描 · Esc 关闭 · 只读：不删除任何文件");
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- hit testing ---- */
static int hit(int mx, int my, int *kind, int *param) {
    if (mx >= 500 && mx < 620 && my >= 530 && my < 558) { *kind = A_SCAN; *param = 0; return 1; }
    return 0;
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_R 18
#define KC_1 27
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_SPACE 41
#define KC_MINUS 42
#define KC_DOT 51
#define KC_SLASH 52
static void on_key(u32 code, u32 mods) {
    if (code == KC_ENTER) { do_action(A_PATH_ENTER, 0); return; }
    if (code == KC_BACKSPACE) { do_action(A_PATH_BACKSPACE, 0); return; }
    if (code == KC_ESC) { want_close = 1; return; }
    /* NOTE: no R shortcut -- 'r' is a path character; rescan is via
       Enter or the 扫描 button. (An earlier draft bound R to rescan,
       which made any path containing 'r' untypeable.) */
    if (code == KC_SLASH) { do_action(A_PATH_CHAR, '/'); return; }
    if (code == KC_DOT) { do_action(A_PATH_CHAR, '.'); return; }
    if (code == KC_SPACE) { do_action(A_PATH_CHAR, ' '); return; }
    if (code == KC_MINUS) { do_action(A_PATH_CHAR, (mods & 2) ? '_' : '-'); return; }
    if (code >= KC_A && code <= KC_A + 25) {
        do_action(A_PATH_CHAR, (mods & 2) ? (int)('A' + code - KC_A) : (int)('a' + code - KC_A));
        return;
    }
    if (code >= KC_1 && code <= KC_1 + 8) { do_action(A_PATH_CHAR, (int)('1' + code - KC_1)); return; }
    if (code == KC_0) { do_action(A_PATH_CHAR, '0'); return; }
}

/* ---- self-test: drives scan/volume exactly like input ---- */
static int st_total, st_pass;
static void st_fail(const char *name) {
    char b[64]; int n = 0;
    const char *p = "DISK-SELFTEST FAIL "; while (*p) b[n++] = *p++;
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
    fmt_size(b, 0); st_ok("fmt-0", seq_eq(b, "0 B"));
    fmt_size(b, 1023); st_ok("fmt-1023", seq_eq(b, "1023 B"));
    fmt_size(b, 1024); st_ok("fmt-1k", seq_eq(b, "1 KB"));
    fmt_size(b, 1536); st_ok("fmt-1536", seq_eq(b, "1 KB"));
    fmt_size(b, 1048575); st_ok("fmt-1m-1", seq_eq(b, "1023 KB"));
    fmt_size(b, 1048576); st_ok("fmt-1m", seq_eq(b, "1.0 MB"));
    fmt_size(b, 1572864); st_ok("fmt-1.5m", seq_eq(b, "1.5 MB"));
    fmt_size(b, 402653184); st_ok("fmt-384m", seq_eq(b, "384.0 MB"));
    /* bar math */
    st_ok("bar-0", bar_w(0, 100) == 0);
    st_ok("bar-half", bar_w(50, 100) == 150);
    st_ok("bar-full", bar_w(100, 100) == 300);
    st_ok("bar-nomax", bar_w(5, 0) == 0);
    /* path join */
    join_path(b, "/", "APPS"); st_ok("join-root", seq_eq(b, "/APPS"));
    join_path(b, "/APPS", "x"); st_ok("join-sub", seq_eq(b, "/APPS/x"));
    /* volume parse */
    st_ok("parse-sec", parse_u64("123456\n") == 123456);
    st_ok("parse-bad", parse_u64("abc\n") == -1);
    st_ok("parse-empty", parse_u64("") == -1);
    { char fs[16]; parse_mounts("/dev/root / ext2 rw,relatime 0 0\nproc /proc proc rw,relatime 0 0\n", fs); st_ok("mounts-ext2", seq_eq(fs, "ext2")); }
    { char fs[16]; parse_mounts("", fs); st_ok("mounts-empty", fs[0] == 0); }
    /* injected fake fs: scan + volume */
    {
        static struct fakefs ff = { "123456\n", "/dev/root / ext2 rw,relatime 0 0\nproc /proc proc rw,relatime 0 0\n" };
        inject_fs = &ff;
        probe_volume();
        st_ok("vol-cap", V.cap_ok == 1 && V.cap_bytes == (u64)123456 * 512);
        st_ok("vol-fs", V.fs_ok == 1 && seq_eq(V.fs, "ext2"));
        int ok = run_scan("/", 1);
        st_ok("scan-root-ok", ok == 1);
        st_ok("scan-total", S.total_bytes == 1247872);
        st_ok("scan-nfiles", S.nfiles == 6);
        st_ok("scan-ndirs", S.ndirs == 3);
        st_ok("scan-pics", S.dirs[0].size == 196608 && seq_eq(S.dirs[0].name, "PICS"));
        st_ok("scan-apps", S.dirs[1].size == 640 && seq_eq(S.dirs[1].name, "APPS"));
        st_ok("scan-rootfiles", S.root_files_size == 1050624 && S.root_files_n == 2);
        st_ok("scan-topfile", S.files[0].size == 1048576 && contains(S.files[0].path, "KERNEL.ELF"));
        st_ok("scan-notcapped", S.capped == 0);
        /* depth cap: /D0 chain file sits past MAX_DEPTH */
        int c0 = scan_count;
        run_scan("/D0", 1);
        st_ok("scan-depth-cap", S.capped == 1 && S.total_bytes == 0 && S.nfiles == 0);
        st_ok("scan-count", scan_count == c0 + 1);
        /* volume absent: open fails -> nodata, never fabricated */
        static struct fakefs fn = { 0, 0 };
        inject_fs = &fn;
        probe_volume();
        st_ok("vol-nodata", V.cap_ok == 0 && V.fs_ok == 0);
    }
    inject_fs = 0;
    /* restore real state for the window (B-3 lesson: selftest must
       leave the app in startup state) */
    path_buf[0] = '/'; path_buf[1] = 0;
    probe_volume();
    run_scan("/", 0);
    /* summary line, one write */
    char s[48]; int n = 0;
    const char *pre = "DISK-SELFTEST ";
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
    puts1("DISK start\n");
    selftest();
    int win = gui_open("DiskUsage", 320, 50, WW, WH + 24);
    if (win < 0) { puts1("DISK nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("DISK canvas fail\n");
    draw_all();
    puts1("DISK-OK window open\n");
    u32 ev[4];
    for (;;) {
        int r = evwait(win, ev, 0);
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
           expose is safe. No ticking data here. */
        if (acted) draw_all();
        else if (r == 1) draw_text();
    }
    gui_close(win);
    puts1("DISK closed\n");
    sc1(0, 0);
    for (;;) { }
}
#else
int main(void) {
    selftest();
    __builtin_printf("%s", host_out);
    return 0;
}
#endif
