/* logs: Alex OS native log viewer (second batch, item 3). Freestanding
   GUI app on the native int 0x80 GUI syscalls (clock2/passkeys pattern).
   Reads the REAL system log file /var/log/syslog (kernel syslog sink,
   o95: datagrams to /dev/log are appended verbatim to that file on the
   ext2 volume). Level comes from the syslog <pri> prefix (severity =
   pri & 7); lines without a <pri> prefix are OTHER (unclassified).
   The kernel klog ring (32 KiB serial output) is NOT readable from
   user space today (desktop sysmon reads it in-kernel only); adding a
   native case for it is a small kernel change queued for mainline
   coordination after fix28 seals - the status line says so honestly,
   no fake kernel-log lines are ever shown. If /var/log/syslog does
   not exist yet (no syslog traffic since boot) the app shows an
   honest "no log file" state instead of inventing rows.
   View-only: Clear only clears the in-memory view, never the file.
   Startup runs a self-test through the real parse/filter/search path
   on in-memory vectors and prints LOGS-SELFTEST on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
/* Host cross-check: syscalls stubbed; serial writes captured. File
   reads fail in host mode (no guest fs), so load_file reports NOFILE
   and the self-test covers parse/filter/search on vectors only. */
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
static void puts1(const char *s) { sc3(1, 1, (u64)s, (u64)slen(s)); }
static int seq_eq(const char *a, const char *b) {
    for (int i = 0;; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
}
static int seq_ncmp(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
    return 1;
}
static const char *str_find(const char *hay, const char *ndl) {
    if (!*ndl) return hay;
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        while (ndl[j] && hay[i + j] == ndl[j]) j++;
        if (!ndl[j]) return hay + i;
    }
    return 0;
}
/* case-insensitive search: keyboard input arrives lowercased (shift is
   not tracked by the key path), while log lines are usually UPPER -
   a log viewer that misses its own markers on case would be a bug. */
static char lower1(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static const char *str_ifind(const char *hay, const char *ndl) {
    if (!*ndl) return hay;
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        while (ndl[j] && lower1(hay[i + j]) == lower1(ndl[j])) j++;
        if (!ndl[j]) return hay + i;
    }
    return 0;
}
static void udec(char *d, int v) {
    char t[12]; int tn = 0;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0; while (tn) d[n++] = t[--tn];
    d[n] = 0;
}

/* ---- log model ---- */
/* groups: 0 ALL, 1 ERROR (sev 0-3), 2 WARN (4), 3 INFO (5-6), 4 DEBUG (7), 5 OTHER (no <pri>) */
#define LV_OTHER (-1)
#define MAX_LINES 256
#define LINE_CAP 112
#define READ_CAP 16384
struct line { int sev; char text[LINE_CAP]; };
static struct line lines[MAX_LINES];
static int nlines;
static int group_cnt[6];          /* per-group counts over all lines (idx 1..5; 0 = ALL = nlines) */
static int file_missing;          /* /var/log/syslog did not open */
static int view_cleared;          /* clear-view active: list hidden until refresh */

static int parse_pri(const char *s, int *sev_out) {
    /* "<digits>" at line start -> severity = pri & 7. Returns 1 if found. */
    if (s[0] != '<') return 0;
    int i = 1, pri = 0, ndig = 0;
    while (s[i] >= '0' && s[i] <= '9') { pri = pri * 10 + (s[i] - '0'); i++; ndig++; }
    if (!ndig || s[i] != '>') return 0;
    *sev_out = pri & 7;
    return 1;
}
static int group_of(int sev) {
    if (sev < 0) return 5;
    if (sev <= 3) return 1;
    if (sev == 4) return 2;
    if (sev <= 6) return 3;
    return 4;
}
static const char *group_name(int g) {
    switch (g) {
    case 0: return "ALL";
    case 1: return "ERROR";
    case 2: return "WARN";
    case 3: return "INFO";
    case 4: return "DEBUG";
    default: return "OTHER";
    }
}
static u32 group_color(int g) {
    switch (g) {
    case 1: return 0xc0392b;
    case 2: return 0xd4a017;
    case 3: return 0x1f7a4d;
    case 4: return 0x5b7a99;
    case 5: return 0x8a97a3;
    default: return 0x9fb6c2;
    }
}

/* Split raw bytes into lines. Lines longer than LINE_CAP-1 are cut
   (the tail is dropped, the line is still counted once). */
static int ingest(const char *buf, int n) {
    nlines = 0;
    for (int i = 0; i < 6; i++) group_cnt[i] = 0;
    int i = 0;
    while (i < n && nlines < MAX_LINES) {
        int j = i;
        while (j < n && buf[j] != '\n' && buf[j] != '\r') j++;
        int len = j - i;
        if (len > 0) {
            struct line *L = &lines[nlines];
            int cp = len < LINE_CAP - 1 ? len : LINE_CAP - 1;
            for (int k = 0; k < cp; k++) L->text[k] = buf[i + k];
            L->text[cp] = 0;
            int sev;
            L->sev = parse_pri(L->text, &sev) ? sev : LV_OTHER;
            group_cnt[group_of(L->sev)]++;
            nlines++;
        }
        i = j + 1;
        while (i < n && (buf[i] == '\n' || buf[i] == '\r')) i++;
    }
    group_cnt[0] = nlines;
    return nlines;
}

/* ---- file access (native open/read: path in rdx, flags in rsi) ---- */
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_close(int fd) { return (int)sc1(6, (u64)fd); }

static char read_buf[READ_CAP];
/* s91: kernel klog ring via native case 29, appended after syslog lines */
static char klog_buf[8192];
static int klog_lines;
static void load_klog(void) {
    klog_lines = 0;
    int n = (int)sc2(29, (u64)klog_buf, sizeof(klog_buf));
    if (n <= 0) return;
    int i = 0;
    while (i < n && nlines < MAX_LINES) {
        int j = i;
        while (j < n && klog_buf[j] != '\n' && klog_buf[j] != '\r') j++;
        int len = j - i;
        if (len > 0) {
            struct line *L = &lines[nlines];
            const char *pfx = "[klog] ";
            int cp = 0;
            while (pfx[cp] && cp < LINE_CAP - 1) { L->text[cp] = pfx[cp]; cp++; }
            int take = len < LINE_CAP - 1 - cp ? len : LINE_CAP - 1 - cp;
            for (int k = 0; k < take; k++) L->text[cp + k] = klog_buf[i + k];
            L->text[cp + take] = 0;
            L->sev = LV_OTHER;
            group_cnt[5]++; nlines++; klog_lines++;
        }
        i = j + 1;
        while (i < n && (klog_buf[i] == '\n' || klog_buf[i] == '\r')) i++;
    }
    group_cnt[0] = nlines;
    char b[48]; int m = 0; const char *p = "LOGS-KLOG n=";
    while (*p) b[m++] = *p++;
    char t[12]; udec(t, klog_lines); for (int k = 0; t[k]; k++) b[m++] = t[k];
    b[m++] = '\n'; b[m] = 0; puts1(b);
}
static int load_file(void) {
    /* returns bytes loaded, or -1 when the file does not exist */
    int fd = file_open_ro("/var/log/syslog");
    if (fd < 0) { file_missing = 1; nlines = 0; for (int i = 0; i < 6; i++) group_cnt[i] = 0; load_klog(); return -1; }
    file_missing = 0;
    int got = 0;
    for (;;) {
        int n = file_read(fd, (u8 *)read_buf + got, READ_CAP - got);
        if (n <= 0) break;
        got += n;
        if (got >= READ_CAP) break;
    }
    file_close(fd);
    view_cleared = 0;
    ingest(read_buf, got);
    load_klog();
    return got;
}
static void print_load(void) {
    char b[128]; int n = 0;
    const char *p;
    if (file_missing) { puts1("LOGS-LOAD NOFILE\n"); return; }
    p = "LOGS-LOAD n="; while (*p) b[n++] = *p++;
    char t[12]; udec(t, nlines); for (int i = 0; t[i]; i++) b[n++] = t[i];
    p = " err="; while (*p) b[n++] = *p++;
    udec(t, group_cnt[1]); for (int i = 0; t[i]; i++) b[n++] = t[i];
    p = " warn="; while (*p) b[n++] = *p++;
    udec(t, group_cnt[2]); for (int i = 0; t[i]; i++) b[n++] = t[i];
    p = " info="; while (*p) b[n++] = *p++;
    udec(t, group_cnt[3]); for (int i = 0; t[i]; i++) b[n++] = t[i];
    p = " dbg="; while (*p) b[n++] = *p++;
    udec(t, group_cnt[4]); for (int i = 0; t[i]; i++) b[n++] = t[i];
    p = " other="; while (*p) b[n++] = *p++;
    udec(t, group_cnt[5]); for (int i = 0; t[i]; i++) b[n++] = t[i];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
    if (nlines > 0) {
        /* first line, for harness diagnosis of the real on-disk format */
        char h[80]; int m = 0;
        p = "LOGS-HEAD "; while (*p) h[m++] = *p++;
        for (int i = 0; lines[0].text[i] && m < 76; i++) h[m++] = lines[0].text[i];
        h[m++] = '\n'; h[m] = 0;
        puts1(h);
    }
}

/* ---- view state ---- */
static int filt = 0;              /* active group filter */
static int scroll;                /* first visible row index (in filtered view) */
static int tail_on = 1;           /* pin to newest on refresh */
static int search_focus;          /* search field has keyboard focus */
static char query[48];
static int qlen;
#define ROWS 14

static int visible_count(void) {
    if (view_cleared || file_missing) return 0;
    if (!qlen && filt == 0) return nlines;
    int c = 0;
    for (int i = 0; i < nlines; i++) {
        if (filt && group_of(lines[i].sev) != filt) continue;
        if (qlen && !str_ifind(lines[i].text, query)) continue;
        c++;
    }
    return c;
}
/* index of the k-th visible line in lines[] */
static int visible_at(int k) {
    int c = -1;
    for (int i = 0; i < nlines; i++) {
        if (filt && group_of(lines[i].sev) != filt) continue;
        if (qlen && !str_ifind(lines[i].text, query)) continue;
        c++;
        if (c == k) return i;
    }
    return -1;
}
static void clamp_scroll(void) {
    int vc = visible_count();
    int maxs = vc > ROWS ? vc - ROWS : 0;
    if (scroll > maxs) scroll = maxs;
    if (scroll < 0) scroll = 0;
}
static void pin_tail(void) {
    int vc = visible_count();
    scroll = vc > ROWS ? vc - ROWS : 0;
}
static void print_filter(void) {
    char b[64]; int n = 0;
    const char *p = "LOGS-FILTER ";
    while (*p) b[n++] = *p++;
    const char *g = group_name(filt);
    while (*g) b[n++] = *g++;
    p = " n="; while (*p) b[n++] = *p++;
    char t[12]; udec(t, visible_count()); for (int i = 0; t[i]; i++) b[n++] = t[i];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void print_search(void) {
    char b[64]; int n = 0;
    const char *p = "LOGS-SEARCH n=";
    while (*p) b[n++] = *p++;
    char t[12]; udec(t, visible_count()); for (int i = 0; t[i]; i++) b[n++] = t[i];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}

/* ---- actions: every input path funnels through here ---- */
#define A_FILTER 1    /* param group 0..5 */
#define A_REFRESH 2
#define A_TAIL 3
#define A_CLEAR 4
#define A_SCROLL 5    /* param delta */
#define A_SCROLL_HOME 6
#define A_SCROLL_END 7
#define A_SEARCH_FOCUS 8
#define A_SEARCH_CHAR 9   /* param ascii */
#define A_SEARCH_BS 10
#define A_SEARCH_APPLY 11
#define A_SEARCH_ESC 12

static void do_action(int kind, int param) {
    switch (kind) {
    case A_FILTER:
        if (param >= 0 && param < 6) {
            filt = param;
            if (tail_on) pin_tail(); else { scroll = 0; clamp_scroll(); }
            print_filter();
        }
        break;
    case A_REFRESH:
        load_file();
        print_load();
        if (tail_on) pin_tail(); else clamp_scroll();
        break;
    case A_TAIL:
        tail_on = !tail_on;
        puts1(tail_on ? "LOGS-TAIL on\n" : "LOGS-TAIL off\n");
        if (tail_on) pin_tail();
        break;
    case A_CLEAR:
        view_cleared = 1;
        scroll = 0;
        puts1("LOGS-CLEAR\n");
        break;
    case A_SCROLL:
        scroll += param;
        clamp_scroll();
        {
            char b[32]; int n = 0;
            const char *p = "LOGS-SCROLL pos=";
            while (*p) b[n++] = *p++;
            char t[12]; udec(t, scroll); for (int i = 0; t[i]; i++) b[n++] = t[i];
            b[n++] = '\n'; b[n] = 0;
            puts1(b);
        }
        break;
    case A_SCROLL_HOME:
        scroll = 0;
        puts1("LOGS-SCROLL pos=0\n");
        break;
    case A_SCROLL_END:
        pin_tail();
        {
            char b[32]; int n = 0;
            const char *p = "LOGS-SCROLL pos=";
            while (*p) b[n++] = *p++;
            char t[12]; udec(t, scroll); for (int i = 0; t[i]; i++) b[n++] = t[i];
            b[n++] = '\n'; b[n] = 0;
            puts1(b);
        }
        break;
    case A_SEARCH_FOCUS:
        search_focus = 1;
        break;
    case A_SEARCH_CHAR:
        if (qlen < 47 && param >= 32 && param < 127) { query[qlen++] = (char)param; query[qlen] = 0; }
        break;
    case A_SEARCH_BS:
        if (qlen > 0) query[--qlen] = 0;
        break;
    case A_SEARCH_APPLY:
        search_focus = 0;
        if (tail_on) pin_tail(); else { scroll = 0; clamp_scroll(); }
        print_search();
        break;
    case A_SEARCH_ESC:
        search_focus = 0;
        break;
    default:
        break;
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
static u64 clock_ms(void) { return (u64)sc1(56, 0); }

/* Window 560x500 at (340,100): close button lands at x~874..892, well
   clear of the row-0 desktop icon rect (x>=968) - the WM hit-order
   pitfall found in the passkeys round (wide window at x=400). */
#define WW 560
#define WH 500
#define LIST_Y 108
#define LIST_H (ROWS * 22)
#define FOOT_Y 428
#define BTN_Y 452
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

/* Two-layer paint (text2/canvas_show split - this is the fix for the
   blank-text bug found in smoke round 1):
   - fill_rect writes into the kernel-owned canvas copy (survives
     render_all); text2 draws DIRECTLY to the framebuffer.
   - canvas_show -> render_all -> render_window composites the canvas
     copy over the content area, WIPING every text2 pixel, and sets
     ev_expose. So text drawn before canvas_show is always lost, and
     any later render_all (focus change, mouse, another app's show)
     wipes it again.
   - Correct order: rects -> canvas_show -> text. And on expose
     (r==1) repaint TEXT ONLY - never canvas_show, which would
     re-trigger render_all and a new expose (the B-3/B-4 loop).
   Clock2 only looked fine because it redraws every second; B-4
   Authenticator's final screenshot shows the same blank window. */
static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, 0x1a222c);
    for (int g = 0; g < 6; g++)
        fill_rect(12 + g * 88, 36, 82, 28, g == filt ? group_color(g) : 0x2b3644);
    fill_rect(12, 72, WW - 24, 28, search_focus ? 0x27435c : 0x232e3a);
    fill_rect(12, LIST_Y, WW - 24, LIST_H, 0x11181f);
    if (!file_missing && !view_cleared && visible_count() > 0) {
        for (int r = 0; r < ROWS; r++) {
            int li = visible_at(scroll + r);
            if (li < 0) break;
            fill_rect(14, LIST_Y + r * 22 + 3, 52, 16, group_color(group_of(lines[li].sev)));
        }
    }
    struct { int kind, x, w; } btns[] = {
        { A_REFRESH, 12, 130 },
        { A_TAIL, 154, 150 },
        { A_CLEAR, 316, 140 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++)
        fill_rect(btns[i].x, BTN_Y, btns[i].w, 32, btns[i].kind == A_TAIL && tail_on ? 0x1f7a4d : 0x2b3644);
}
static void draw_text(void) {
    if (gwin <= 0) return;
    /* header */
    text2(gwin, 12, 8, 16, 0xffffff, "Logs - /var/log/syslog");
    {
        char st[64]; int n = 0;
        const char *p;
        if (file_missing) p = "no log file";
        else if (view_cleared) p = "view cleared";
        else { p = "lines: "; while (*p) st[n++] = *p++; char t[12]; udec(t, nlines); for (int i = 0; t[i]; i++) st[n++] = t[i]; st[n] = 0; p = 0; }
        if (p) { while (*p) st[n++] = *p++; st[n] = 0; }
        text2(gwin, WW - 12 - text_w(st, 14), 10, 14, 0x9fb6c2, st);
    }
    /* filter chips */
    for (int g = 0; g < 6; g++) {
        int x = 12 + g * 88;
        char lab[24]; int n = 0;
        const char *gn = group_name(g);
        while (*gn) lab[n++] = *gn++;
        lab[n++] = ' ';
        lab[n++] = '(';
        char t[12]; udec(t, g == 0 ? nlines : group_cnt[g]);
        for (int i = 0; t[i]; i++) lab[n++] = t[i];
        lab[n++] = ')'; lab[n] = 0;
        text2(gwin, x + 6, 42, 14, 0xffffff, lab);
    }
    /* search field */
    {
        char sb[64]; int n = 0;
        const char *p = "Search: ";
        while (*p) sb[n++] = *p++;
        for (int i = 0; i < qlen; i++) sb[n++] = query[i];
        if (search_focus) sb[n++] = '_';
        sb[n] = 0;
        text2(gwin, 18, 78, 14, 0xffffff, sb);
    }
    /* list */
    if (file_missing) {
        text2(gwin, 18, LIST_Y + 10, 14, 0xd4a017, "No log file: /var/log/syslog not found");
        text2(gwin, 18, LIST_Y + 32, 14, 0x9fb6c2, "(no syslog traffic since boot - press R after");
        text2(gwin, 18, LIST_Y + 54, 14, 0x9fb6c2, " a program sends to /dev/log)");
    } else if (view_cleared) {
        text2(gwin, 18, LIST_Y + 10, 14, 0x9fb6c2, "View cleared - file untouched (R to reload)");
    } else if (visible_count() == 0) {
        text2(gwin, 18, LIST_Y + 10, 14, 0x9fb6c2, "No matching lines");
    } else {
        for (int r = 0; r < ROWS; r++) {
            int li = visible_at(scroll + r);
            if (li < 0) break;
            int y = LIST_Y + r * 22;
            int g = group_of(lines[li].sev);
            text2(gwin, 18, y + 4, 12, 0xffffff, group_name(g));
            /* line text, truncated to fit */
            char tb[80]; int n = 0;
            const char *s = lines[li].text;
            while (s[n] && n < 72) { tb[n] = s[n]; n++; }
            tb[n] = 0;
            text2(gwin, 74, y + 3, 13, 0xd7dee5, tb);
        }
    }
    /* footer: klog note (honest: not readable from user space yet) */
    text2(gwin, 12, FOOT_Y, 13, 0x9fb6c2, "Kernel log: klog ring via syscall 29 ([klog] rows)");
    /* buttons */
    struct { const char *l; int kind, x, w; } btns[] = {
        { "Refresh (R)", A_REFRESH, 12, 130 },
        { tail_on ? "Tail: ON (T)" : "Tail: OFF (T)", A_TAIL, 154, 150 },
        { "Clear view (C)", A_CLEAR, 316, 140 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++)
        text2(gwin, btns[i].x + 8, BTN_Y + 8, 14, 0xffffff, btns[i].l);
}
static void draw_all(void) {
    if (gwin <= 0) return;
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- hit testing (content coords) ---- */
static int hit(int mx, int my, int *kind, int *param) {
    if (my >= 36 && my < 64) {
        for (int g = 0; g < 6; g++) {
            int x = 12 + g * 88;
            if (mx >= x && mx < x + 82) { *kind = A_FILTER; *param = g; return 1; }
        }
        return 0;
    }
    if (my >= 72 && my < 100) { *kind = A_SEARCH_FOCUS; *param = 0; return 1; }
    if (my >= BTN_Y && my < BTN_Y + 32) {
        if (mx >= 12 && mx < 142) { *kind = A_REFRESH; *param = 0; return 1; }
        if (mx >= 154 && mx < 304) { *kind = A_TAIL; *param = 0; return 1; }
        if (mx >= 316 && mx < 456) { *kind = A_CLEAR; *param = 0; return 1; }
        return 0;
    }
    return 0;
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_C 3
#define KC_D 4
#define KC_E 5
#define KC_F 6
#define KC_I 9
#define KC_L 12
#define KC_O 15
#define KC_R 18
#define KC_S 19
#define KC_T 20
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_4 30
#define KC_5 31
#define KC_6 32
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_SPACE 41
#define KC_SLASH 52
#define KC_DOWN 68
#define KC_UP 69
#define KC_HOME 71
#define KC_END 72
#define KC_PGUP 73
#define KC_PGDN 74

static void on_key(u32 code, u32 mods) {
    (void)mods;
    if (search_focus) {
        if (code == KC_ENTER) { do_action(A_SEARCH_APPLY, 0); return; }
        if (code == KC_ESC) { do_action(A_SEARCH_ESC, 0); return; }
        if (code == KC_BACKSPACE) { do_action(A_SEARCH_BS, 0); return; }
        if (code >= KC_A && code <= KC_A + 25) { do_action(A_SEARCH_CHAR, (int)('a' + code - KC_A)); return; }
        if (code >= KC_1 && code <= KC_1 + 8) { do_action(A_SEARCH_CHAR, (int)('1' + code - KC_1)); return; }
        if (code == KC_0) { do_action(A_SEARCH_CHAR, '0'); return; }
        if (code == KC_SPACE) { do_action(A_SEARCH_CHAR, ' '); return; }
        if (code == KC_SLASH) { do_action(A_SEARCH_CHAR, '/'); return; }
        return;
    }
    if (code == KC_SLASH) { do_action(A_SEARCH_FOCUS, 0); return; }
    if (code >= KC_1 && code <= KC_6) { do_action(A_FILTER, (int)(code - KC_1)); return; }
    if (code == KC_R) { do_action(A_REFRESH, 0); return; }
    if (code == KC_T) { do_action(A_TAIL, 0); return; }
    if (code == KC_C) { do_action(A_CLEAR, 0); return; }
    if (code == KC_UP) { do_action(A_SCROLL, -1); return; }
    if (code == KC_DOWN) { do_action(A_SCROLL, 1); return; }
    if (code == KC_PGUP) { do_action(A_SCROLL, -ROWS); return; }
    if (code == KC_PGDN) { do_action(A_SCROLL, ROWS); return; }
    if (code == KC_HOME) { do_action(A_SCROLL_HOME, 0); return; }
    if (code == KC_END) { do_action(A_SCROLL_END, 0); return; }
}

/* ---- self-test: real parse/filter/search path, in-memory vectors ---- */
static int st_total, st_pass;
static void st_fail(const char *name) {
    char b[64]; int n = 0;
    const char *p = "LOGS-SELFTEST FAIL "; while (*p) b[n++] = *p++;
    while (*name) b[n++] = *name++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void st_ok(const char *name, int cond) {
    st_total++;
    if (cond) st_pass++;
    else st_fail(name);
}
static const char *st_fixture =
    "<3>err one\n"
    "<4>warn one\n"
    "<6>info one\n"
    "<7>dbg one\n"
    "plain one\n"
    "<134>Dec  6 10:00:00 host tag[12]: glibc info\n"
    "<83>auth err\n"
    "<13>notice five\n";
static void selftest(void) {
    st_total = 0; st_pass = 0;
    /* <pri> parsing */
    {
        int sev;
        st_ok("pri-err", parse_pri("<3>x", &sev) && sev == 3);
        st_ok("pri-warn", parse_pri("<4>x", &sev) && sev == 4);
        st_ok("pri-info", parse_pri("<6>x", &sev) && sev == 6);
        st_ok("pri-dbg", parse_pri("<7>x", &sev) && sev == 7);
        st_ok("pri-134", parse_pri("<134>x", &sev) && sev == 6);
        st_ok("pri-83", parse_pri("<83>x", &sev) && sev == 3);
        st_ok("pri-13", parse_pri("<13>x", &sev) && sev == 5);
        st_ok("pri-plain", !parse_pri("plain", &sev));
        st_ok("pri-bad", !parse_pri("<x>y", &sev) && !parse_pri("<12y", &sev));
        st_ok("grp-err", group_of(0) == 1 && group_of(3) == 1);
        st_ok("grp-warn", group_of(4) == 2);
        st_ok("grp-info", group_of(5) == 3 && group_of(6) == 3);
        st_ok("grp-dbg", group_of(7) == 4);
        st_ok("grp-other", group_of(LV_OTHER) == 5);
    }
    /* ingest + group counts on the fixture (8 lines) */
    {
        ingest(st_fixture, slen(st_fixture));
        st_ok("ing-n", nlines == 8);
        st_ok("ing-err", group_cnt[1] == 2);
        st_ok("ing-warn", group_cnt[2] == 1);
        st_ok("ing-info", group_cnt[3] == 3);
        st_ok("ing-dbg", group_cnt[4] == 1);
        st_ok("ing-other", group_cnt[5] == 1);
        st_ok("ing-line0", lines[0].sev == 3 && seq_eq(lines[0].text, "<3>err one"));
        st_ok("ing-line4", lines[4].sev == LV_OTHER && seq_eq(lines[4].text, "plain one"));
    }
    /* filter path through do_action */
    {
        filt = 0; qlen = 0; query[0] = 0; scroll = 0;
        do_action(A_FILTER, 1);
        st_ok("flt-err", filt == 1 && visible_count() == 2);
        do_action(A_FILTER, 3);
        st_ok("flt-info", visible_count() == 3);
        do_action(A_FILTER, 5);
        st_ok("flt-other", visible_count() == 1);
        do_action(A_FILTER, 0);
        st_ok("flt-all", visible_count() == 8);
    }
    /* search path through do_action */
    {
        filt = 0; scroll = 0;
        qlen = 0; query[0] = 0;
        do_action(A_SEARCH_CHAR, 'e');
        do_action(A_SEARCH_CHAR, 'r');
        do_action(A_SEARCH_CHAR, 'r');
        st_ok("srch-type", qlen == 3 && seq_eq(query, "err"));
        st_ok("srch-live", visible_count() == 2);
        do_action(A_SEARCH_APPLY, 0);
        st_ok("srch-apply", visible_count() == 2 && !search_focus);
        do_action(A_SEARCH_BS, 0);
        st_ok("srch-bs", qlen == 2);
        qlen = 0; query[0] = 0;
        st_ok("srch-clear", visible_count() == 8);
        st_ok("srch-ci", str_ifind("LOGSERR-1 x", "err") != 0 && str_ifind("LOGSERR-1 x", "zzz") == 0);
    }
    /* scroll clamp + tail pin */
    {
        filt = 0; qlen = 0; query[0] = 0;
        scroll = 0;
        do_action(A_SCROLL, 100);
        st_ok("scroll-clamp", scroll == 0);   /* 8 lines < ROWS: max scroll 0 */
        do_action(A_SCROLL_END, 0);
        st_ok("scroll-end", scroll == 0);
    }
    /* clear view only touches the view, never the file data */
    {
        do_action(A_CLEAR, 0);
        st_ok("clear-view", view_cleared == 1 && visible_count() == 0 && nlines == 8);
        view_cleared = 0;
        st_ok("clear-restore", visible_count() == 8);
    }
    /* restore launch state */
    filt = 0; qlen = 0; query[0] = 0; scroll = 0; tail_on = 1; search_focus = 0;
    nlines = 0;
    for (int i = 0; i < 6; i++) group_cnt[i] = 0;
    /* summary line, one write */
    char b[48]; int n = 0;
    const char *pre = "LOGS-SELFTEST ";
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
    puts1("LOGS start\n");
    selftest();
    load_file();
    print_load();
    if (tail_on) pin_tail();
    int win = gui_open("Logs", 340, 100, WW, WH);
    if (win < 0) { puts1("LOGS nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("LOGS canvas fail\n");
    draw_all();
    puts1("LOGS-OK window open\n");
    u32 ev[4];
    u64 last_tail_ms = clock_ms();
    int r = 0;
    for (;;) {
        r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        int acted = 0;
        if (r == 4 && (ev[3] & 1)) {
            int kind, param;
            if (hit((int)ev[1], (int)ev[2], &kind, &param)) { do_action(kind, param); acted = 1; }
        } else if (r == 3 && ev[1] == 1) {
            on_key(ev[3], ev[2]);
            acted = 1;
        }
        /* tail auto-refresh: re-read the file every 2 s while pinned
           (quiet: no LOGS-LOAD print, or the serial log would spam) */
        if (tail_on && clock_ms() - last_tail_ms >= 2000) {
            last_tail_ms = clock_ms();
            load_file();
            pin_tail();
            acted = 1;
        }
        /* expose (r==1): render_all just composited the canvas copy
           over the content area and wiped the text2 layer - repaint
           TEXT ONLY. A full draw_all here would call canvas_show,
           re-trigger render_all and a new expose (the B-3/B-4 loop);
           text2 alone triggers nothing, so this cannot loop. */
        if (r == 1) draw_text();
        /* repaint only on own actions / tail refresh */
        if (acted) draw_all();
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "LOGS break r=";
        while (*p) b[n++] = *p++;
        char t[12]; udec(t, r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("LOGS closed\n");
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
