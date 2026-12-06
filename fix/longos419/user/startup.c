/* startup: Alex OS native Startup Applications manager (C-1).
   The REAL autostart mechanism in this system is /USHRC.TXT: ush
   (user/sh.c run_rc) reads at most 1023 bytes at startup, splits on
   '\n', skips empty lines and lines starting with '#', truncates each
   line to 155 chars, and runs them in order via exec_line before the
   first prompt (foreground lines wait unless the line ends with a
   bare `&` token). ush itself starts on demand only (kernel-shell
   `ush` command, or the desktop Terminal / User Shell entry) - it is
   NOT auto-started at desktop boot, so startup items run when the
   terminal opens, not at login. This app says that on screen.
   Model: an enabled item is a plain command line; a disabled item is
   the same line prefixed with "# OFF " (run_rc skips every '#'
   line). All other lines (comments, blanks, over-long commands) are
   preserved verbatim and in order. The serializer always writes
   LF-only: lex_line only treats space/tab as separators, so a CR
   would glue onto the trailing "&" token and break backgrounding
   (verified in user/sh.c: lex_line + the exact streq "&" check).
   Caps mirror run_rc exactly: total file <= 1023 bytes, each managed
   command <= 149 chars (so "# OFF " + cmd stays <= 155).
   "Add app" lists registered disk apps by reading /APPS/<dir>/MANIFEST.TXT
   (same entry resolution as appreg kv_to_entry: absolute entry as-is,
   relative entry under /APPS/<dir>/; native loader only - lx entries
   need a different launch path and are shown but not offered).
   There is NO user-space sync syscall: Save writes the file; the
   kernel shell `sync` command flushes it to disk. The status line
   says so honestly.
   Layered drawing from the first line (logs round rule): all
   fill_rect into the canvas -> canvas_show -> all text2 after the
   composite; expose repaints TEXT ONLY, never canvas_show.
   Startup runs a self-test through the real parse/serialize/toggle/
   add/delete/manifest paths and prints STARTUP-SELFTEST. */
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
static int seq_eq(const char *a, const char *b) {
    for (int i = 0;; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
}
static int seq_ncmp(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
    return 1;
}
static void udec(char *d, int v) {
    char t[12]; int n = 0;
    if (v == 0) { d[0] = '0'; d[1] = 0; return; }
    if (v < 0) { d[0] = '-'; d[1] = 0; udec(d + 1, -v); return; }
    while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
    int i = 0; while (n > 0) d[i++] = t[--n]; d[i] = 0;
}
static void cat_s(char *d, int *n, const char *s) { while (*s) d[(*n)++] = *s++; d[*n] = 0; }
static void cat_i(char *d, int *n, int v) { char t[12]; udec(t, v); cat_s(d, n, t); }
static void scopy(char *d, const char *s, int cap) {
    int i = 0; while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; } d[i] = 0;
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_Z 26
#define KC_1 27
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

/* textedit easc(): keycode (+shift) -> printable char, 0 if none */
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

/* ---- /USHRC.TXT model (mirrors run_rc, user/sh.c) ---- */
#define RC_MAX_BYTES 1023   /* run_rc reads at most 1023 bytes */
#define LINE_MAX 155        /* run_rc truncates each line to 155 */
#define CMD_MAX 149         /* 149 + "# OFF " (6) stays <= LINE_MAX */
#define MAX_ITEMS 32
#define MAX_SEG 96
#define OFF_PREFIX "# OFF "
#define OFF_PREFIX_LEN 6

typedef struct { char cmd[CMD_MAX + 1]; int on; } item_t;
typedef struct { int kind; int idx; int off; int len; } seg_t; /* kind 0=other verbatim (raw+off,len), 1=item (idx) */
static item_t items[MAX_ITEMS];
static int n_items;
static seg_t segs[MAX_SEG];
static int n_segs;
static char raw[RC_MAX_BYTES + 2]; /* +1 for NUL, +1 so a 1024-byte probe never overruns */
static int raw_n;
static int model_readonly; /* too many lines to model safely: refuse save */
static int file_missing;   /* /USHRC.TXT did not exist at load */

static int is_space_tab(char c) { return c == ' ' || c == '\t'; }
/* strip leading spaces/tabs and trailing CR / spaces / tabs.
   Returns the TRUE cleaned length (uncapped, so callers can reject
   over-long lines instead of silently truncating them); copies at
   most cap-1 chars into dst. */
static int clean_line(const char *s, int len, char *dst, int cap) {
    int a = 0; while (a < len && is_space_tab(s[a])) a++;
    int b = len;
    while (b > a && (s[b - 1] == '\r' || is_space_tab(s[b - 1]))) b--;
    int n = b - a;
    if (dst) { int m = n > cap - 1 ? cap - 1 : n; for (int i = 0; i < m; i++) dst[i] = s[a + i]; dst[m] = 0; }
    return n;
}

/* Parse buf[0..n) into items[] + segs[]. Returns 0 ok, -1 model overflow. */
static int parse_rc(const char *buf, int n) {
    n_items = 0; n_segs = 0; model_readonly = 0;
    mem_cpy(raw, buf, (u32)n); raw[n] = 0; raw_n = n;
    int start = 0;
    for (int i = 0; i <= n; i++) {
        if (i == n) {
            if (start >= n) break; /* file ended with \n: no phantom line */
            /* fall through: final unterminated line */
        } else if (buf[i] != '\n') continue;
        {
            int ll = i - start;
            const char *l = buf + start;
            if (n_segs >= MAX_SEG) { model_readonly = 1; return -1; }
            /* blank line: verbatim other segment (kept, incl. its \r) */
            if (ll == 0) { segs[n_segs].kind = 0; segs[n_segs].off = start; segs[n_segs].len = 0; n_segs++; start = i + 1; continue; }
            /* disabled item: line starts with "# OFF " + command */
            if (ll > OFF_PREFIX_LEN && seq_ncmp(l, OFF_PREFIX, OFF_PREFIX_LEN)) {
                char tmp[CMD_MAX + 1];
                int cl = clean_line(l + OFF_PREFIX_LEN, ll - OFF_PREFIX_LEN, tmp, sizeof(tmp));
                if (cl > 0 && cl <= CMD_MAX && n_items < MAX_ITEMS) {
                    scopy(items[n_items].cmd, tmp, sizeof(items[n_items].cmd));
                    items[n_items].on = 0;
                    segs[n_segs].kind = 1; segs[n_segs].idx = n_items; n_items++; n_segs++;
                    start = i + 1; continue;
                }
                /* over-long or table full: fall through to verbatim */
            }
            /* comment line (starts with '#' after optional indent) */
            {
                int a = 0; while (a < ll && is_space_tab(l[a])) a++;
                if (a < ll && l[a] == '#') {
                    segs[n_segs].kind = 0; segs[n_segs].off = start; segs[n_segs].len = ll; n_segs++;
                    start = i + 1; continue;
                }
            }
            /* command line: adopt as a managed item when short enough */
            {
                char tmp[CMD_MAX + 1];
                int cl = clean_line(l, ll, tmp, sizeof(tmp));
                if (cl > 0 && cl <= CMD_MAX && n_items < MAX_ITEMS) {
                    scopy(items[n_items].cmd, tmp, sizeof(items[n_items].cmd));
                    items[n_items].on = 1;
                    segs[n_segs].kind = 1; segs[n_segs].idx = n_items; n_items++; n_segs++;
                } else {
                    /* empty after cleaning (whitespace-only) or too long:
                       keep verbatim so a save never loses user data */
                    segs[n_segs].kind = 0; segs[n_segs].off = start; segs[n_segs].len = ll; n_segs++;
                }
            }
            start = i + 1;
        }
    }
    return 0;
}

/* Serialize the model into out (cap bytes, LF-only, one \n per line).
   Returns byte count, or -1 when the result would exceed RC_MAX_BYTES. */
static int serialize_rc(char *out, int cap) {
    int n = 0;
    for (int s = 0; s < n_segs; s++) {
        if (segs[s].kind == 0) {
            int ll = segs[s].len;
            if (n + ll + 1 > RC_MAX_BYTES) return -1;
            for (int i = 0; i < ll; i++) out[n++] = raw[segs[s].off + i];
            out[n++] = '\n';
        } else {
            item_t *it = &items[segs[s].idx];
            int cl = slen(it->cmd);
            int need = cl + (it->on ? 0 : OFF_PREFIX_LEN) + 1;
            if (n + need > RC_MAX_BYTES) return -1;
            if (!it->on) { for (int i = 0; i < OFF_PREFIX_LEN; i++) out[n++] = OFF_PREFIX[i]; }
            for (int i = 0; i < cl; i++) out[n++] = it->cmd[i];
            out[n++] = '\n';
        }
    }
    if (n >= cap) return -1;
    out[n] = 0;
    return n;
}

static int serialized_bytes(void) {
    char tmp[RC_MAX_BYTES + 1];
    int n = serialize_rc(tmp, sizeof(tmp));
    return n;
}
static int find_item(const char *cmd) {
    for (int i = 0; i < n_items; i++) if (seq_eq(items[i].cmd, cmd)) return i;
    return -1;
}
/* append a new enabled item; 0 ok, -1 bad input, -2 duplicate, -3 full */
static int add_item(const char *cmd) {
    if (!cmd[0] || cmd[0] == '#') return -1;
    if (slen(cmd) > CMD_MAX) return -1;
    if (find_item(cmd) >= 0) return -2;
    if (n_items >= MAX_ITEMS || n_segs >= MAX_SEG) return -3;
    scopy(items[n_items].cmd, cmd, sizeof(items[n_items].cmd));
    items[n_items].on = 1;
    segs[n_segs].kind = 1; segs[n_segs].idx = n_items; n_items++; n_segs++;
    return 0;
}
/* delete item i (also drops its segment, reindexes later segments) */
static void del_item(int i) {
    if (i < 0 || i >= n_items) return;
    for (int s = 0; s < n_segs; s++) {
        if (segs[s].kind == 1 && segs[s].idx == i) {
            for (int t = s; t + 1 < n_segs; t++) segs[t] = segs[t + 1];
            n_segs--; break;
        }
    }
    for (int s = 0; s < n_segs; s++) if (segs[s].kind == 1 && segs[s].idx > i) segs[s].idx--;
    /* freestanding: struct assignment lowers to a memcpy call (no libc);
       copy bytes with the local helper instead (B-4 note) */
    for (int t = i; t + 1 < n_items; t++) mem_cpy(&items[t], &items[t + 1], sizeof(item_t));
    n_items--;
}

/* ---- file I/O (native syscalls; open takes path in rdx, flags in rsi) ---- */
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_open_w(const char *path) { return (int)sc3(4, 0, (u64)path, 0x241); } /* O_WRONLY|O_CREAT|O_TRUNC */
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_write(int fd, const u8 *buf, int len) { return (int)sc3(1, (u64)fd, (u64)buf, (u64)len); }
static void file_close(int fd) { sc1(6, (u64)fd); }
/* read whole file (cap bytes); returns bytes or -1 (missing/unreadable) */
static int read_file_all(const char *path, char *buf, int cap) {
    int fd = file_open_ro(path);
    if (fd < 0) return -1;
    int n = file_read(fd, (u8 *)buf, cap);
    file_close(fd);
    if (n < 0) return -1;
    return n;
}

static int load_rc(void) {
    int n = read_file_all("/USHRC.TXT", raw, RC_MAX_BYTES + 1);
    if (n < 0) { file_missing = 1; raw[0] = 0; raw_n = 0; n_items = 0; n_segs = 0; model_readonly = 0; return 0; }
    file_missing = 0;
    if (n > RC_MAX_BYTES) { /* run_rc would only see the first 1023 bytes;
        refuse to model a file we cannot round-trip exactly */
        model_readonly = 1; n_items = 0; n_segs = 0; raw_n = n; return -1; }
    return parse_rc(raw, n);
}
static int save_rc(void) {
    if (model_readonly) return -2;
    char out[RC_MAX_BYTES + 1];
    int n = serialize_rc(out, sizeof(out));
    if (n < 0) return -1;
    int fd = file_open_w("/USHRC.TXT");
    if (fd < 0) return -3;
    int off = 0;
    while (off < n) {
        int w = file_write(fd, (const u8 *)out + off, n - off);
        if (w <= 0) { file_close(fd); return -4; }
        off += w;
    }
    file_close(fd);
    file_missing = 0;
    return n;
}

/* ---- installed apps: /APPS/<dir>/MANIFEST.TXT (appreg format) ---- */
#define MAX_APPS 16
typedef struct { char name[24]; char title[44]; char entry[128]; int native; } app_t;
static app_t apps[MAX_APPS];
static int n_apps;
/* getdents: case 23 (idx=rcx, path=rdx, out=rsi{name[64],size,is_dir}) */
static int sys_getdents(const char *path, int idx, char *out) {
#ifdef HOST_TEST
    (void)path; (void)idx; (void)out; return -1;
#else
    return (int)sc3(23, (u64)idx, (u64)path, (u64)out);
#endif
}
/* parse one manifest value: key=value lines, '#' comments, CRLF tolerated */
static int kv_get(const char *text, const char *key, char *out, int cap) {
    int kl = slen(key);
    const char *p = text;
    while (*p) {
        const char *eol = p; while (*eol && *eol != '\n') eol++;
        int ll = (int)(eol - p);
        while (ll && (p[ll - 1] == '\r' || p[ll - 1] == ' ' || p[ll - 1] == '\t')) ll--;
        int lead = 0; while (lead < ll && (p[lead] == ' ' || p[lead] == '\t')) lead++;
        if (ll > lead && p[lead] != '#' && ll - lead > kl + 1 && seq_ncmp(p + lead, key, kl) && p[lead + kl] == '=') {
            int v = lead + kl + 1, vn = ll - v;
            if (vn > cap - 1) vn = cap - 1;
            for (int i = 0; i < vn; i++) out[i] = p[v + i];
            out[vn] = 0;
            return 1;
        }
        p = *eol ? eol + 1 : eol;
    }
    return 0;
}
static void scan_apps(void) {
    n_apps = 0;
    char dent[80];
    for (int idx = 0; idx < 64 && n_apps < MAX_APPS; idx++) {
        if (sys_getdents("/APPS", idx, dent) < 0) break;
        char *nm = dent;
        u64 is_dir = *(u64 *)(dent + 72);
        if (!is_dir) continue;
        if ((nm[0] == '.' && nm[1] == 0) || (nm[0] == '.' && nm[1] == '.' && nm[2] == 0)) continue;
        char mp[96]; int mn = 0;
        cat_s(mp, &mn, "/APPS/"); cat_s(mp, &mn, nm); cat_s(mp, &mn, "/MANIFEST.TXT");
        static char mtext[2048];
        int got = read_file_all(mp, mtext, sizeof(mtext) - 1);
        if (got < 0) continue;
        mtext[got] = 0;
        app_t *a = &apps[n_apps];
        if (!kv_get(mtext, "name", a->name, sizeof(a->name))) continue;
        if (!kv_get(mtext, "entry", a->entry, sizeof(a->entry))) continue;
        if (!kv_get(mtext, "title", a->title, sizeof(a->title))) scopy(a->title, a->name, sizeof(a->title));
        char loader[8];
        a->native = 1;
        if (kv_get(mtext, "loader", loader, sizeof(loader)) && !seq_eq(loader, "native")) a->native = 0;
        /* resolve entry the way appreg kv_to_entry does */
        if (a->entry[0] != '/') {
            char full[128]; int fn = 0;
            cat_s(full, &fn, "/APPS/"); cat_s(full, &fn, nm); cat_s(full, &fn, "/"); cat_s(full, &fn, a->entry);
            scopy(a->entry, full, sizeof(a->entry));
        }
        {
            char b[160]; int n = 0;
            cat_s(b, &n, "STARTUP-APP "); cat_i(b, &n, n_apps);
            cat_s(b, &n, " "); cat_s(b, &n, apps[n_apps].title);
            cat_s(b, &n, " "); cat_s(b, &n, apps[n_apps].entry);
            cat_s(b, &n, "\n");
            puts1(b);
        }
        n_apps++;
    }
}

/* ---- self-test (real parse/serialize/toggle/add/delete/manifest paths) ---- */
static int st_pass, st_total;
static void st(const char *name, int ok) {
    st_total++;
    if (ok) st_pass++;
    else { puts1("STARTUP-SELFTEST FAIL "); puts1(name); puts1("\n"); }
}
static int st_eq_str(const char *a, const char *b) { return seq_eq(a, b); }

static void selftest(void) {
    st_pass = 0; st_total = 0;
    char out[RC_MAX_BYTES + 1];
    int n;
    /* 1. empty file */
    st("empty", parse_rc("", 0) == 0 && n_items == 0 && n_segs == 0 && serialize_rc(out, sizeof(out)) == 0);
    /* 2. mixed file round-trips byte-exact */
    {
        const char *f = "# demo rc\n\n/CALC.ELF &\n# OFF /CLOCK2.ELF &\nexport FOO=bar\n";
        /* 3 items: the export line is a command too (leading NAME=value
           is executed by exec_line, so it is a managed item) */
        st("parse-mixed", parse_rc(f, slen(f)) == 0 && n_items == 3 && !model_readonly);
        st("mixed-n0-on", n_items > 0 && items[0].on == 1 && st_eq_str(items[0].cmd, "/CALC.ELF &"));
        st("mixed-n1-off", n_items > 1 && items[1].on == 0 && st_eq_str(items[1].cmd, "/CLOCK2.ELF &"));
        st("mixed-n2-export", n_items > 2 && items[2].on == 1 && st_eq_str(items[2].cmd, "export FOO=bar"));
        n = serialize_rc(out, sizeof(out));
        st("mixed-roundtrip", n == slen(f) && seq_ncmp(out, f, n));
    }
    /* 3. toggle off->on removes the prefix; on->off adds it */
    {
        const char *f = "# OFF /CLOCK2.ELF &\n";
        parse_rc(f, slen(f));
        items[0].on = 1;
        n = serialize_rc(out, sizeof(out));
        st("toggle-on", n == slen("/CLOCK2.ELF &\n") && seq_ncmp(out, "/CLOCK2.ELF &\n", n));
        items[0].on = 0;
        n = serialize_rc(out, sizeof(out));
        st("toggle-off", n == slen(f) && seq_ncmp(out, f, n));
    }
    /* 4. add + dedupe + delete keeps order and other lines */
    {
        const char *f = "# keep me\n/CALC.ELF &\n";
        parse_rc(f, slen(f));
        st("add-ok", add_item("/PAINT.ELF &") == 0 && n_items == 2);
        st("add-dupe", add_item("/PAINT.ELF &") == -2 && n_items == 2);
        st("add-hash", add_item("# nope") == -1);
        st("add-empty", add_item("") == -1);
        del_item(0);
        st("del-order", n_items == 1 && st_eq_str(items[0].cmd, "/PAINT.ELF &"));
        n = serialize_rc(out, sizeof(out));
        st("del-serialize", n == slen("# keep me\n/PAINT.ELF &\n") && seq_ncmp(out, "# keep me\n/PAINT.ELF &\n", n));
    }
    /* 5. budget: exactly 1023 bytes serializes, 1024 refuses */
    {
        char big[1100]; int bn = 0;
        /* many short command lines: 60 x "/A &\n" = 300 (only the
           first 32 are adopted as items, the rest stay verbatim),
           then pad a comment line to reach exactly 1023 total */
        for (int i = 0; i < 60; i++) { big[bn++] = '/'; big[bn++] = 'A'; big[bn++] = ' '; big[bn++] = '&'; big[bn++] = '\n'; }
        big[bn++] = '#';
        while (bn < 1022) big[bn++] = 'x';
        big[bn++] = '\n'; big[bn] = 0;
        st("budget-size", bn == 1023);
        st("budget-parse", parse_rc(big, bn) == 0);
        st("budget-ok", serialize_rc(out, sizeof(out)) == 1023);
        big[bn - 1] = 'y'; big[bn++] = '\n'; big[bn] = 0; /* 1024 bytes */
        st("budget-over-parse", parse_rc(big, bn) == 0);
        st("budget-refuse", serialize_rc(out, sizeof(out)) == -1);
    }
    /* 6. command length caps: 149 ok, 150 rejected at add */
    {
        char c149[160], c150[160];
        for (int i = 0; i < 149; i++) c149[i] = 'a'; c149[149] = 0;
        for (int i = 0; i < 150; i++) c150[i] = 'a'; c150[150] = 0;
        parse_rc("", 0);
        st("len-149", add_item(c149) == 0);
        st("len-150", add_item(c150) == -1);
        /* a 150-char line in an existing file stays verbatim, unadopted */
        char f[200]; int fn = 0;
        for (int i = 0; i < 150; i++) f[fn++] = 'b'; f[fn++] = '\n'; f[fn] = 0;
        parse_rc(f, fn);
        st("long-verbatim", n_items == 0 && n_segs == 1);
        n = serialize_rc(out, sizeof(out));
        st("long-roundtrip", n == fn && seq_ncmp(out, f, n));
    }
    /* 7. CRLF: trailing CR stripped from managed lines, never written back */
    {
        const char *f = "/CALC.ELF &\r\n# OFF /CLOCK2.ELF &\r\n";
        parse_rc(f, slen(f));
        st("crlf-n", n_items == 2);
        st("crlf-cmd", st_eq_str(items[0].cmd, "/CALC.ELF &") && st_eq_str(items[1].cmd, "/CLOCK2.ELF &"));
        n = serialize_rc(out, sizeof(out));
        st("crlf-lf-only", n == slen("/CALC.ELF &\n# OFF /CLOCK2.ELF &\n") && seq_ncmp(out, "/CALC.ELF &\n# OFF /CLOCK2.ELF &\n", n));
    }
    /* 8. leading spaces + trailing spaces are normalized on adopt */
    {
        const char *f = "   /CALC.ELF &   \n";
        parse_rc(f, slen(f));
        st("ws-norm", n_items == 1 && st_eq_str(items[0].cmd, "/CALC.ELF &"));
    }
    /* 9. whitespace-only line stays verbatim; no trailing phantom line */
    {
        const char *f = "/A &\n   \n/B &\n";
        parse_rc(f, slen(f));
        st("ws-line", n_items == 2 && n_segs == 3);
        n = serialize_rc(out, sizeof(out));
        st("ws-roundtrip", n == slen(f) && seq_ncmp(out, f, n));
        const char *g = "/A &\n";
        parse_rc(g, slen(g));
        st("no-phantom", n_segs == 1);
    }
    /* 10. file without trailing newline: last line still parsed */
    {
        const char *f = "/A &";
        parse_rc(f, slen(f));
        st("no-eol", n_items == 1 && st_eq_str(items[0].cmd, "/A &"));
        n = serialize_rc(out, sizeof(out));
        st("no-eol-serialize", n == slen("/A &\n") && seq_ncmp(out, "/A &\n", n));
    }
    /* 11. manifest parsing + entry resolution */
    {
        char v[64];
        const char *m = "# c\nname=Calc\ntitle=Calculator\nentry=/CALC.ELF\nloader=native\n";
        st("kv-name", kv_get(m, "name", v, sizeof(v)) && st_eq_str(v, "Calc"));
        st("kv-title", kv_get(m, "title", v, sizeof(v)) && st_eq_str(v, "Calculator"));
        st("kv-entry", kv_get(m, "entry", v, sizeof(v)) && st_eq_str(v, "/CALC.ELF"));
        st("kv-missing", !kv_get(m, "icon", v, sizeof(v)));
        const char *m2 = "name=Clock2\nentry=CLOCK2.ELF\n";
        char e[128];
        st("kv-rel", kv_get(m2, "entry", e, sizeof(e)) && st_eq_str(e, "CLOCK2.ELF"));
        /* relative resolution (same rule as appreg kv_to_entry) */
        char full[128]; int fn = 0;
        cat_s(full, &fn, "/APPS/"); cat_s(full, &fn, "Clock2"); cat_s(full, &fn, "/"); cat_s(full, &fn, e);
        st("resolve-rel", st_eq_str(full, "/APPS/Clock2/CLOCK2.ELF"));
        const char *m3 = "entry=/X.ELF\n";
        st("kv-no-name", !kv_get(m3, "name", v, sizeof(v)));
    }
    /* 12. serialize of a disabled-only file keeps the marker */
    {
        const char *f = "# OFF /A &\n# OFF /B &\n";
        parse_rc(f, slen(f));
        st("off-only", n_items == 2 && !items[0].on && !items[1].on);
        n = serialize_rc(out, sizeof(out));
        st("off-roundtrip", n == slen(f) && seq_ncmp(out, f, n));
    }
    {
        char b[96]; int n2 = 0;
        const char *p = "STARTUP-SELFTEST ";
        while (*p) b[n2++] = *p++;
        if (st_pass == st_total) {
            cat_s(b, &n2, "PASS "); cat_i(b, &n2, st_pass); cat_s(b, &n2, "/"); cat_i(b, &n2, st_total); cat_s(b, &n2, "\n");
        } else {
            cat_s(b, &n2, "FAIL "); cat_i(b, &n2, st_pass); cat_s(b, &n2, "/"); cat_i(b, &n2, st_total); cat_s(b, &n2, "\n");
        }
        puts1(b);
    }
}

/* ---- GUI (clock2/authenticator/paint pattern) ---- */
#define WW 560
#define WH 480
#define ROW_Y 72
#define ROW_H 28
#define ROWS_VIS 10
#define COL_BG 0x141C26u
#define COL_PANEL 0x1B2530u
#define COL_ROW 0x232C38u
#define COL_ROW_ALT 0x1E2833u
#define COL_SEL 0x2E4A63u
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
static int sel = -1;
static int scroll = 0;
static int picker_open = 0;
static int picker_sel = 0;
static int dirty = 0;
static int field_focus = 0;
static char field_buf[CMD_MAX + 1];
static char status_msg[96];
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
static void set_status(const char *s) { scopy(status_msg, s, sizeof(status_msg)); }

static void print_items(void) {
    for (int i = 0; i < n_items; i++) {
        char b[220]; int n = 0;
        cat_s(b, &n, "STARTUP-ITEM "); cat_i(b, &n, i);
        cat_s(b, &n, items[i].on ? " on " : " off ");
        cat_s(b, &n, items[i].cmd); cat_s(b, &n, "\n");
        puts1(b);
    }
}
static void print_load(void) {
    char b[80]; int n = 0;
    cat_s(b, &n, "STARTUP-LOAD items="); cat_i(b, &n, n_items);
    cat_s(b, &n, " bytes="); cat_i(b, &n, serialized_bytes());
    cat_s(b, &n, " missing="); cat_i(b, &n, file_missing);
    cat_s(b, &n, " readonly="); cat_i(b, &n, model_readonly);
    cat_s(b, &n, "\n");
    puts1(b);
}

static void trunc_cmd(const char *cmd, char *dst, int maxch) {
    int n = slen(cmd);
    if (n <= maxch) { scopy(dst, cmd, maxch + 1); return; }
    for (int i = 0; i < maxch - 3; i++) dst[i] = cmd[i];
    dst[maxch - 3] = '.'; dst[maxch - 2] = '.'; dst[maxch - 1] = '.'; dst[maxch] = 0;
}

static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, COL_BG);
    fill_rect(0, 48, WW, 2, COL_BORDER);
    /* list area */
    fill_rect(8, 68, WW - 16, ROWS_VIS * ROW_H + 8, COL_PANEL);
    if (picker_open) {
        fill_rect(8, 68, WW - 16, ROWS_VIS * ROW_H + 8, COL_PANEL);
    } else {
        for (int r = 0; r < ROWS_VIS; r++) {
            int i = scroll + r;
            if (i >= n_items) break;
            int y = ROW_Y + r * ROW_H;
            fill_rect(12, y, WW - 24, ROW_H - 2, (i == sel) ? COL_SEL : ((r & 1) ? COL_ROW_ALT : COL_ROW));
            fill_rect(12, y + 4, 34, 20, items[i].on ? COL_GREEN : COL_BTN);
            fill_rect(500, y + 4, 40, 20, COL_BTN);
        }
        /* scroll buttons in the header row */
        fill_rect(512, 50, 16, 16, COL_BTN);
        fill_rect(534, 50, 16, 16, COL_BTN);
    }
    /* add row + buttons */
    fill_rect(12, 360, 368, 24, field_focus ? 0x1E3A4Cu : COL_FIELD);
    fill_rect(388, 360, 64, 24, COL_BTN_ON);
    fill_rect(460, 360, 88, 24, COL_BTN);
    /* footer */
    fill_rect(0, 384, WW, 2, COL_BORDER);
    fill_rect(380, 388, 72, 28, dirty ? COL_AMBER : COL_BTN);
    fill_rect(460, 388, 88, 28, COL_BTN);
    if (picker_open) {
        fill_rect(480, 76, 68, 22, COL_BTN);
        for (int r = 0; r < 9 && r < n_apps; r++) {
            int y = 104 + r * 26;
            fill_rect(12, y, WW - 24, 24, (r == picker_sel) ? COL_SEL : ((r & 1) ? COL_ROW_ALT : COL_ROW));
        }
    }
}

static void draw_text(void) {
    text2(gwin, 12, 8, 16, COL_TEXT, "Startup Applications");
    text2(gwin, 12, 30, 12, COL_DIM, "runs when Terminal (ush) starts - /USHRC.TXT");
    {
        char b[64]; int n = 0;
        cat_s(b, &n, "ON  Command      "); cat_i(b, &n, n_items);
        cat_s(b, &n, " items");
        text2(gwin, 12, 52, 12, COL_DIM, b);
    }
    {
        char b[48]; int n = 0;
        cat_i(b, &n, serialized_bytes()); cat_s(b, &n, " / 1023 bytes");
        if (dirty) cat_s(b, &n, " *");
        text2(gwin, 380, 52, 12, dirty ? COL_AMBER : COL_DIM, b);
    }
    if (picker_open) {
        text2(gwin, 516, 52, 12, COL_TEXT, "^");
        text2(gwin, 538, 52, 12, COL_TEXT, "v");
        text2(gwin, 12, 76, 13, COL_TEXT, "Installed apps (native only) - click to add:");
        text2(gwin, 488, 78, 12, COL_TEXT, "Close");
        for (int r = 0; r < 9 && r < n_apps; r++) {
            int y = 104 + r * 26;
            text2(gwin, 20, y + 5, 13, COL_TEXT, apps[r].title);
            char eb[80]; trunc_cmd(apps[r].entry, eb, 34);
            text2(gwin, 240, y + 5, 12, COL_DIM, eb);
        }
        if (n_apps == 0) text2(gwin, 20, 110, 13, COL_DIM, "(no disk apps registered)");
    } else {
        text2(gwin, 516, 52, 12, COL_TEXT, "^");
        text2(gwin, 538, 52, 12, COL_TEXT, "v");
        for (int r = 0; r < ROWS_VIS; r++) {
            int i = scroll + r;
            if (i >= n_items) break;
            int y = ROW_Y + r * ROW_H;
            text2(gwin, 18, y + 8, 12, COL_TEXT, items[i].on ? "ON" : "OFF");
            char cb[64]; trunc_cmd(items[i].cmd, cb, 50);
            text2(gwin, 54, y + 8, 13, items[i].on ? COL_TEXT : COL_DIM, cb);
            text2(gwin, 516, y + 8, 13, COL_TEXT, "x");
        }
        if (n_items == 0) {
            if (file_missing) text2(gwin, 20, 84, 13, COL_DIM, "no /USHRC.TXT yet - add an item, then Save");
            else text2(gwin, 20, 84, 13, COL_DIM, "no startup items - add one below");
        }
    }
    if (field_focus || field_buf[0]) text2(gwin, 18, 366, 13, COL_TEXT, field_buf);
    else text2(gwin, 18, 366, 12, COL_DIM, "type a command, e.g. /CALC.ELF &");
    text2(gwin, 404, 366, 13, COL_TEXT, "Add");
    text2(gwin, 478, 366, 13, COL_TEXT, "Apps...");
    text2(gwin, 12, 392, 12, COL_DIM, status_msg);
    text2(gwin, 398, 396, 13, dirty ? 0x111111u : COL_TEXT, "Save");
    text2(gwin, 478, 396, 13, COL_TEXT, "Reload");
    text2(gwin, 12, 422, 11, COL_DIM, "Runs when ush starts (open Terminal), in order.");
    text2(gwin, 12, 438, 11, COL_DIM, "Foreground items block the prompt - apps get &.");
}

static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

static void do_save(void) {
    if (model_readonly) { set_status("too many lines - read-only, not saved"); puts1("STARTUP-SAVE-ERR readonly\n"); return; }
    int n = save_rc();
    if (n < 0) {
        if (n == -1) { set_status("too big: over 1023 bytes, not saved"); puts1("STARTUP-SAVE-ERR too-big\n"); }
        else { set_status("save failed"); puts1("STARTUP-SAVE-ERR write\n"); }
        return;
    }
    dirty = 0;
    set_status("saved - flush with `sync` in the shell before power-off");
    char b[64]; int m = 0;
    cat_s(b, &m, "STARTUP-SAVED bytes="); cat_i(b, &m, n);
    cat_s(b, &m, " items="); cat_i(b, &m, n_items); cat_s(b, &m, "\n");
    puts1(b);
}
static void do_reload(void) {
    load_rc();
    scan_apps();
    dirty = 0; sel = -1; scroll = 0; picker_open = 0; field_focus = 0;
    set_status(file_missing ? "no /USHRC.TXT" : "reloaded");
    print_load();
    print_items();
}
static void do_add_field(void) {
    if (!field_buf[0]) { set_status("type a command first"); return; }
    int r = add_item(field_buf);
    if (r == 0) {
        dirty = 1;
        char b[200]; int n = 0;
        cat_s(b, &n, "STARTUP-ADD "); cat_s(b, &n, field_buf); cat_s(b, &n, "\n");
        puts1(b);
        field_buf[0] = 0; field_focus = 0;
        set_status("added - press Save to write /USHRC.TXT");
        if (n_items - 1 >= scroll + ROWS_VIS) scroll = n_items - ROWS_VIS;
        if (scroll < 0) scroll = 0;
        sel = n_items - 1;
    } else if (r == -2) set_status("already listed");
    else if (r == -1) set_status("bad command (empty, # or over 149 chars)");
    else set_status("list full");
}
static void do_add_app(int ai) {
    if (ai < 0 || ai >= n_apps) return;
    if (!apps[ai].native) { set_status("lx app - needs a different launch path"); return; }
    char cmd[160]; int n = 0;
    cat_s(cmd, &n, apps[ai].entry); cat_s(cmd, &n, " &");
    int r = add_item(cmd);
    if (r == 0) {
        dirty = 1;
        char b[200]; int m = 0;
        cat_s(b, &m, "STARTUP-ADD "); cat_s(b, &m, cmd); cat_s(b, &m, "\n");
        puts1(b);
        set_status("added - press Save to write /USHRC.TXT");
        picker_open = 0;
        if (n_items - 1 >= scroll + ROWS_VIS) scroll = n_items - ROWS_VIS;
        if (scroll < 0) scroll = 0;
        sel = n_items - 1;
    } else if (r == -2) set_status("already listed");
    else set_status("list full");
}
static void do_toggle(int i) {
    if (i < 0 || i >= n_items) return;
    items[i].on = !items[i].on;
    dirty = 1;
    char b[64]; int n = 0;
    cat_s(b, &n, "STARTUP-TOGGLE i="); cat_i(b, &n, i);
    cat_s(b, &n, " on="); cat_i(b, &n, items[i].on); cat_s(b, &n, "\n");
    puts1(b);
    set_status(items[i].on ? "enabled - press Save" : "disabled - press Save");
}
static void do_delete(int i) {
    if (i < 0 || i >= n_items) return;
    char b[64]; int n = 0;
    cat_s(b, &n, "STARTUP-DEL i="); cat_i(b, &n, i); cat_s(b, &n, "\n");
    puts1(b);
    del_item(i);
    dirty = 1;
    if (sel >= n_items) sel = n_items - 1;
    if (scroll > 0 && scroll + ROWS_VIS > n_items) scroll = n_items - ROWS_VIS;
    if (scroll < 0) scroll = 0;
    set_status("deleted - press Save");
}
static void clamp_scroll(void) {
    if (scroll < 0) scroll = 0;
    int max = n_items - ROWS_VIS;
    if (max < 0) max = 0;
    if (scroll > max) scroll = max;
}
static void ensure_visible(int i) {
    if (i < scroll) scroll = i;
    if (i >= scroll + ROWS_VIS) scroll = i - ROWS_VIS + 1;
    clamp_scroll();
}

static void on_key(u32 code, u32 mods) {
    int ctrl = (mods & 0x11) != 0;
    if (picker_open) {
        if (code == KC_ESC) { picker_open = 0; return; }
        if (code == KC_UP) { if (picker_sel > 0) picker_sel--; return; }
        if (code == KC_DOWN) { if (picker_sel < n_apps - 1) picker_sel++; return; }
        if (code == KC_ENTER) { do_add_app(picker_sel); return; }
        return;
    }
    if (field_focus) {
        if (code == KC_ENTER) { do_add_field(); return; }
        if (code == KC_ESC) { field_focus = 0; return; }
        if (code == KC_BACKSPACE) { int n = slen(field_buf); if (n) field_buf[n - 1] = 0; return; }
        if (!ctrl) {
            char c = easc((u8)code, (u8)mods);
            if (c) { int n = slen(field_buf); if (n < CMD_MAX) { field_buf[n] = c; field_buf[n + 1] = 0; } }
        }
        return;
    }
    if (code == KC_UP) { if (sel > 0) { sel--; ensure_visible(sel); } return; }
    if (code == KC_DOWN) { if (sel < n_items - 1) { sel++; ensure_visible(sel); } return; }
    if (code == KC_HOME) { sel = 0; ensure_visible(sel); return; }
    if (code == KC_END) { sel = n_items - 1; ensure_visible(sel); return; }
    if (code == KC_PAGEUP) { scroll -= ROWS_VIS; clamp_scroll(); return; }
    if (code == KC_PAGEDOWN) { scroll += ROWS_VIS; clamp_scroll(); return; }
    if (code == KC_SPACE) { if (sel >= 0) do_toggle(sel); return; }
    if (code == KC_DELETE) { if (sel >= 0) do_delete(sel); return; }
}

static void on_click(int ex, int ey) {
    if (picker_open) {
        if (in_rect(ex, ey, 480, 76, 68, 22)) { picker_open = 0; draw_all(); return; }
        for (int r = 0; r < 9 && r < n_apps; r++) {
            int y = 104 + r * 26;
            if (in_rect(ex, ey, 12, y, WW - 24, 24)) { picker_sel = r; do_add_app(r); draw_all(); return; }
        }
        picker_open = 0; draw_all(); return;
    }
    /* row area */
    for (int r = 0; r < ROWS_VIS; r++) {
        int i = scroll + r;
        if (i >= n_items) break;
        int y = ROW_Y + r * ROW_H;
        if (in_rect(ex, ey, 12, y + 4, 34, 20)) { sel = i; do_toggle(i); draw_all(); return; }
        if (in_rect(ex, ey, 500, y + 4, 40, 20)) { sel = i; do_delete(i); draw_all(); return; }
        if (in_rect(ex, ey, 12, y, WW - 24, ROW_H - 2)) { sel = i; draw_all(); return; }
    }
    if (in_rect(ex, ey, 512, 50, 16, 16)) { scroll--; clamp_scroll(); draw_all(); return; }
    if (in_rect(ex, ey, 534, 50, 16, 16)) { scroll++; clamp_scroll(); draw_all(); return; }
    if (in_rect(ex, ey, 12, 360, 368, 24)) { field_focus = 1; draw_all(); return; }
    if (in_rect(ex, ey, 388, 360, 64, 24)) { do_add_field(); draw_all(); return; }
    if (in_rect(ex, ey, 460, 360, 88, 24)) {
        picker_open = 1; picker_sel = 0; field_focus = 0; draw_all(); return;
    }
    if (in_rect(ex, ey, 380, 388, 72, 28)) { do_save(); draw_all(); return; }
    if (in_rect(ex, ey, 460, 388, 88, 28)) { do_reload(); draw_all(); return; }
    field_focus = 0;
}

#ifndef HOST_TEST
void _start(void) {
    puts1("STARTUP start\n");
    selftest();
    /* explicit state init (never trust .bss on this boot chain) */
    sel = -1; scroll = 0; picker_open = 0; picker_sel = 0; dirty = 0;
    field_focus = 0; field_buf[0] = 0; status_msg[0] = 0;
    load_rc();
    scan_apps();
    set_status(file_missing ? "no /USHRC.TXT - add an item, then Save"
                            : (model_readonly ? "too many lines - read-only" : "loaded /USHRC.TXT"));
    print_load();
    print_items();
    int win = gui_open("Startup", 330, 80, WW, WH);
    if (win < 0) { puts1("STARTUP nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("STARTUP canvas fail\n");
    draw_all();
    puts1("STARTUP-OK window open\n");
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
            on_key(ev[3], ev[2]);
            draw_all();
        } else if (r == 1) {
            draw_text();
        }
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "STARTUP break r=";
        while (*p) b[n++] = *p++;
        char t[12]; udec(t, r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("STARTUP closed\n");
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
