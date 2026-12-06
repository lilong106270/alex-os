/* charmap: Alex OS native character map (second batch, item 4).
   Freestanding GUI app on the native int 0x80 GUI syscalls (logs.c
   pattern, layered drawing from the first line: rects -> canvas_show
   -> text2; expose repaints TEXT ONLY).
   The map lists ONLY codepoints the guest font stack can really
   render, measured on the host from the actual font files:
   DejaVu Sans subset (Latin/Greek/Cyrillic) + Noto Sans CJK SC subset
   + the 16px CJK bitmap table. 7377 codepoints in 6 blocks. A glyph
   outside this set would only ever draw as '?' - it is not listed,
   not faked. U+FF5C is vector-only (install disk) and is excluded so
   the slim test disk (bitmap CJK) shows exactly the same map.
   Detail panel shows the Unicode codepoint, UTF-8 bytes and GBK
   encoding (inverted from the in-tree gbk_table.h, verified against
   Python's gbk codec). There is no clipboard service anywhere in the
   tree, so there is no copy button - the footer says so honestly.
   Startup runs a self-test through the real encode/search/page paths
   and prints CHARMAP-SELFTEST on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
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
static char lower1(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int seq_icmp(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) { if (lower1(a[i]) != lower1(b[i])) return 0; if (!a[i]) return 1; }
    return 1;
}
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
static void uhex(char *d, u32 v, int digits) {
    /* uppercase hex, exactly `digits` wide, no prefix */
    static const char *H = "0123456789ABCDEF";
    for (int i = digits - 1; i >= 0; i--) { d[i] = H[v & 0xF]; v >>= 4; }
    d[digits] = 0;
}
static int is_hexdig(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

/* ---- UTF-8 encode/decode (no library in freestanding userland) ---- */
static int utf8_encode(u32 cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; out[1] = 0; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); out[2] = 0; return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F)); out[3] = 0; return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F)); out[4] = 0;
    return 4;
}
static int utf8_decode(const char *s, u32 *cp_out) {
    u8 b0 = (u8)s[0];
    if (b0 < 0x80) { *cp_out = b0; return 1; }
    if ((b0 & 0xE0) == 0xC0) {
        u8 b1 = (u8)s[1];
        if ((b1 & 0xC0) != 0x80) return -1;
        u32 cp = ((b0 & 0x1F) << 6) | (b1 & 0x3F);
        if (cp < 0x80) return -1;   /* overlong */
        *cp_out = cp; return 2;
    }
    if ((b0 & 0xF0) == 0xE0) {
        u8 b1 = (u8)s[1], b2 = (u8)s[2];
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return -1;
        u32 cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
        if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return -1;
        *cp_out = cp; return 3;
    }
    if ((b0 & 0xF8) == 0xF0) {
        u8 b1 = (u8)s[1], b2 = (u8)s[2], b3 = (u8)s[3];
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return -1;
        u32 cp = ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);
        if (cp < 0x10000 || cp > 0x10FFFF) return -1;
        *cp_out = cp; return 4;
    }
    return -1;
}

/* ---- GBK encode: invert the in-tree decode table.
   gbk_tab index = (lead-0x81)*191 + (trail-0x40), 0x7F slot included
   (AGENTS.md: the table layout was verified against Python's codec).
   ASCII is identity. U+20AC EURO SIGN has no entry in this table
   (strict GBK; CP936's 0x80 byte is outside the table's scope), so
   it honestly reports none. */
#include "../src/gbk_table.h"
static int gbk_encode(u32 cp) {
    if (cp < 0x80) return (int)cp;
    for (int i = 0; i < 24066; i++) {
        if (gbk_tab[i] == cp) {
            int lead = 0x81 + i / 191, trail = 0x40 + i % 191;
            return (lead << 8) | trail;
        }
    }
    return 0;
}

/* ---- character data: only codepoints the guest font stack renders ---- */
#include "charmap_data.h"

static int is_cjk_cp(u32 cp) { return cp >= 0x800; }
/* text advance at size 16: CJK glyphs are 16px, Latin ~10px */
static int glyph_adv(u32 cp) { return is_cjk_cp(cp) ? 16 : 10; }

static int block_pages(int b) {
    int n = cm_blocks[b].n;
    return (n + 127) / 128;
}
static int find_cp(u32 cp, int *block_out, int *idx_out) {
    for (int b = 0; b < CM_NBLOCKS; b++) {
        const unsigned short *arr = cm_blocks[b].cps;
        int lo = 0, hi = cm_blocks[b].n - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            if (arr[mid] == cp) { *block_out = b; *idx_out = mid; return 1; }
            if (arr[mid] < cp) lo = mid + 1; else hi = mid - 1;
        }
    }
    return 0;
}
static int count_name_matches(const char *q) {
    int c = 0;
    for (int b = 0; b < 5; b++) {
        const char **nm = cm_blocks[b].names;
        for (int i = 0; i < cm_blocks[b].n; i++)
            if (nm[i][0] && str_ifind(nm[i], q)) c++;
    }
    return c;
}
static int find_name(const char *q, int *block_out, int *idx_out) {
    for (int b = 0; b < 5; b++) {
        const char **nm = cm_blocks[b].names;
        for (int i = 0; i < cm_blocks[b].n; i++)
            if (nm[i][0] && str_ifind(nm[i], q)) { *block_out = b; *idx_out = i; return 1; }
    }
    return 0;
}

/* ---- view state ---- */
#define COLS 16
#define ROWS 8
#define PAGE_CELLS (COLS * ROWS)
static int blk;                   /* active block 0..5 */
static int page;                  /* page within block */
static int sel;                   /* selected index within block */
static int search_focus;
static char query[48];
static int qlen;

static u32 cur_cp(void) { return cm_blocks[blk].cps[sel]; }
static void clamp_sel(void) {
    int n = cm_blocks[blk].n;
    if (sel < 0) sel = 0;
    if (sel >= n) sel = n - 1;
    page = sel / PAGE_CELLS;
}
static void print_select(void) {
    char b[40]; int n = 0;
    const char *p = "CHARMAP-SELECT U+";
    while (*p) b[n++] = *p++;
    char t[8]; uhex(t, cur_cp(), 4); for (int i = 0; t[i]; i++) b[n++] = t[i];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void print_block(void) {
    char b[64]; int n = 0;
    const char *p = "CHARMAP-BLOCK ";
    while (*p) b[n++] = *p++;
    const char *g = cm_blocks[blk].name;
    while (*g) b[n++] = *g++;
    p = " n="; while (*p) b[n++] = *p++;
    char t[12]; udec(t, cm_blocks[blk].n); for (int i = 0; t[i]; i++) b[n++] = t[i];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void print_page(void) {
    char b[48]; int n = 0;
    const char *p = "CHARMAP-PAGE p=";
    while (*p) b[n++] = *p++;
    char t[12]; udec(t, page + 1); for (int i = 0; t[i]; i++) b[n++] = t[i];
    p = "/"; while (*p) b[n++] = *p++;
    udec(t, block_pages(blk)); for (int i = 0; t[i]; i++) b[n++] = t[i];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void print_search(int n) {
    char b[48]; int k = 0;
    const char *p = "CHARMAP-SEARCH n=";
    while (*p) b[k++] = *p++;
    char t[12]; udec(t, n); for (int i = 0; t[i]; i++) b[k++] = t[i];
    b[k++] = '\n'; b[k] = 0;
    puts1(b);
}

/* ---- actions: every input path funnels through here ---- */
#define A_BLOCK 1       /* param block 0..5 */
#define A_PAGE 2        /* param delta pages */
#define A_SELECT 3      /* param index in block */
#define A_MOVE 4        /* param delta cells */
#define A_SEARCH_FOCUS 5
#define A_SEARCH_CHAR 6 /* param ascii */
#define A_SEARCH_BS 7
#define A_SEARCH_APPLY 8
#define A_SEARCH_ESC 9

static void do_action(int kind, int param) {
    switch (kind) {
    case A_BLOCK:
        if (param >= 0 && param < CM_NBLOCKS) {
            blk = param; page = 0; sel = 0;
            print_block();
            print_select();
        }
        break;
    case A_PAGE: {
        int np = block_pages(blk);
        page += param;
        if (page < 0) page = 0;
        if (page >= np) page = np - 1;
        sel = page * PAGE_CELLS;
        clamp_sel();
        print_page();
        print_select();
        break;
    }
    case A_SELECT:
        if (param >= 0 && param < cm_blocks[blk].n) {
            sel = param;
            clamp_sel();
            print_select();
        }
        break;
    case A_MOVE:
        sel += param;
        clamp_sel();
        print_select();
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
    case A_SEARCH_APPLY: {
        search_focus = 0;
        /* hex codepoint first: optional 0x prefix, then hex digits */
        const char *q = query;
        if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X')) q += 2;
        int allhex = qlen > 0 && (q - query) < qlen;
        for (const char *c = q; *c; c++) if (!is_hexdig(*c)) allhex = 0;
        /* Hex wins only when the value is a covered codepoint; a
           hex-looking word that is not covered (e.g. "cafe", "decade")
           falls through to name search instead of reporting n=0. */
        int jumped = 0;
        if (allhex && slen(q) <= 6) {
            u32 cp = 0;
            for (const char *c = q; *c; c++) cp = cp * 16 + (u32)hexval(*c);
            int b, idx;
            if (find_cp(cp, &b, &idx)) {
                blk = b; sel = idx; clamp_sel();
                char jb[32]; int n = 0;
                const char *p = "CHARMAP-JUMP U+";
                while (*p) jb[n++] = *p++;
                char t[8]; uhex(t, cp, 4); for (int i = 0; t[i]; i++) jb[n++] = t[i];
                jb[n++] = '\n'; jb[n] = 0;
                puts1(jb);
                print_select();
                jumped = 1;
            }
        }
        if (!jumped) {
            int cnt = count_name_matches(query);
            print_search(cnt);
            if (cnt > 0) {
                int b, idx;
                if (find_name(query, &b, &idx)) { blk = b; sel = idx; clamp_sel(); print_select(); }
            }
        }
        break;
    }
    case A_SEARCH_ESC:
        search_focus = 0;
        break;
    default:
        break;
    }
}

/* ---- self-test: real encode/search/page paths ---- */
static int st_total, st_pass;
static void st_fail(const char *name) {
    char b[64]; int n = 0;
    const char *p = "CHARMAP-SELFTEST FAIL "; while (*p) b[n++] = *p++;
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
    /* UTF-8 encode vectors (Python cross-check: 'A' 41, U+00E9 C3A9,
       U+4E2D E4B8AD, U+20AC E282AC, U+1F600 F09F9880) */
    {
        char o[8]; u32 cp;
        st_ok("utf8-a", utf8_encode(0x41, o) == 1 && o[0] == 0x41);
        st_ok("utf8-e9", utf8_encode(0xE9, o) == 2 && (u8)o[0] == 0xC3 && (u8)o[1] == 0xA9);
        st_ok("utf8-4e2d", utf8_encode(0x4E2D, o) == 3 && (u8)o[0] == 0xE4 && (u8)o[1] == 0xB8 && (u8)o[2] == 0xAD);
        st_ok("utf8-20ac", utf8_encode(0x20AC, o) == 3 && (u8)o[0] == 0xE2 && (u8)o[1] == 0x82 && (u8)o[2] == 0xAC);
        st_ok("utf8-1f600", utf8_encode(0x1F600, o) == 4 && (u8)o[0] == 0xF0 && (u8)o[1] == 0x9F && (u8)o[2] == 0x98 && (u8)o[3] == 0x80);
        st_ok("utf8-dec", utf8_decode("\xE4\xB8\xAD", &cp) == 3 && cp == 0x4E2D);
        st_ok("utf8-dec2", utf8_decode("\xC3\xA9", &cp) == 2 && cp == 0xE9);
        st_ok("utf8-bad", utf8_decode("\xE4\x28\xAD", &cp) < 0);
        st_ok("utf8-overlong", utf8_decode("\xC0\xAF", &cp) < 0);
        st_ok("utf8-rt", utf8_encode(0x3B1, o) == 2 && utf8_decode(o, &cp) == 2 && cp == 0x3B1);
    }
    /* GBK encode (Python gbk codec cross-check: 中 D6D0, 国 B9FA,
       A 41, Euro 80; Greek and U+3400 have no GBK mapping) */
    {
        st_ok("gbk-zhong", gbk_encode(0x4E2D) == 0xD6D0);
        st_ok("gbk-guo", gbk_encode(0x56FD) == 0xB9FA);
        st_ok("gbk-ascii", gbk_encode(0x41) == 0x41);
        st_ok("gbk-euro-none", gbk_encode(0x20AC) == 0);  /* not in the in-tree table */
        st_ok("gbk-greek", gbk_encode(0x3B1) == 0xA6C1);  /* Greek lives in GBK's symbol zone */
        st_ok("gbk-3400-none", gbk_encode(0x3400) == 0);
        st_ok("gbk-ff5c", gbk_encode(0xFF5C) == 0xA3FC);  /* fullwidth forms map via 0xA3xx */
        /* decode spot check through the table itself */
        int i = (0xD6 - 0x81) * 191 + (0xD0 - 0x40);
        st_ok("gbk-tab", gbk_tab[i] == 0x4E2D);
        int j = (0xB9 - 0x81) * 191 + (0xFA - 0x40);
        st_ok("gbk-tab2", gbk_tab[j] == 0x56FD);
    }
    /* block counts (host-measured font coverage) */
    {
        st_ok("cnt-latin", cm_blocks[0].n == 95);
        st_ok("cnt-latin1", cm_blocks[1].n == 96);
        st_ok("cnt-greek", cm_blocks[2].n == 135);
        st_ok("cnt-cyril", cm_blocks[3].n == 256);
        st_ok("cnt-sym", cm_blocks[4].n == 32);
        st_ok("cnt-cjk", cm_blocks[5].n == 6763);
        st_ok("cnt-total", CM_TOTAL == 7377);
        st_ok("blk-first", cm_blocks[0].cps[0] == 0x20 && cm_blocks[5].cps[0] == 0x4E00);
        st_ok("blk-last", cm_blocks[0].cps[94] == 0x7E && cm_blocks[5].cps[6762] == 0x9FA0);
        /* sorted order (binary search depends on it) */
        int sorted = 1;
        for (int b = 0; b < CM_NBLOCKS && sorted; b++)
            for (int k = 1; k < cm_blocks[b].n; k++)
                if (cm_blocks[b].cps[k] <= cm_blocks[b].cps[k - 1]) sorted = 0;
        st_ok("blk-sorted", sorted);
    }
    /* paging math */
    {
        st_ok("pg-cjk", block_pages(5) == 53);
        st_ok("pg-latin", block_pages(0) == 1);
        st_ok("pg-cyril", block_pages(3) == 2);
        st_ok("pg-last", 52 * PAGE_CELLS + 107 == 6763);
    }
    /* selection clamp + move through do_action */
    {
        blk = 0; page = 0; sel = 0;
        do_action(A_MOVE, -1);
        st_ok("mv-clamp-lo", sel == 0 && page == 0);
        do_action(A_MOVE, 94);
        st_ok("mv-end", sel == 94 && page == 0);
        do_action(A_MOVE, 1);
        st_ok("mv-clamp-hi", sel == 94);
        do_action(A_BLOCK, 5);
        st_ok("blk-cjk", blk == 5 && sel == 0 && page == 0);
        do_action(A_PAGE, 52);
        st_ok("pg-end", page == 52 && sel == 52 * PAGE_CELLS);
        do_action(A_PAGE, 1);
        st_ok("pg-clamp", page == 52);
        do_action(A_MOVE, 106);
        st_ok("mv-last", sel == 6762 && page == 52);
        do_action(A_MOVE, 1);
        st_ok("mv-last-clamp", sel == 6762);
    }
    /* find + search paths */
    {
        int b, idx;
        st_ok("find-4e2d", find_cp(0x4E2D, &b, &idx) && b == 5);
        st_ok("find-03b1", find_cp(0x3B1, &b, &idx) && b == 2);
        st_ok("find-abcd-no", !find_cp(0xABCD, &b, &idx));
        st_ok("find-ff5c-no", !find_cp(0xFF5C, &b, &idx));
        st_ok("srch-alpha", count_name_matches("ALPHA") >= 2 && find_name("ALPHA", &b, &idx) && b == 2);
        st_ok("srch-zhe", count_name_matches("CYRILLIC CAPITAL LETTER ZHE") == 4 && find_name("CYRILLIC CAPITAL LETTER ZHE", &b, &idx) && b == 3 && cm_blocks[b].cps[idx] == 0x416);
        st_ok("srch-miss", count_name_matches("ZZZQQQ") == 0);
        st_ok("srch-ci", count_name_matches("alpha") == count_name_matches("ALPHA"));
    }
    /* hex jump through do_action */
    {
        blk = 0; sel = 0; page = 0; qlen = 0; query[0] = 0;
        do_action(A_SEARCH_CHAR, '4'); do_action(A_SEARCH_CHAR, 'e');
        do_action(A_SEARCH_CHAR, '2'); do_action(A_SEARCH_CHAR, 'd');
        do_action(A_SEARCH_APPLY, 0);
        st_ok("jump-4e2d", blk == 5 && cur_cp() == 0x4E2D);
        qlen = 0; query[0] = 0;
        do_action(A_SEARCH_CHAR, 'a'); do_action(A_SEARCH_CHAR, 'b');
        do_action(A_SEARCH_CHAR, 'c'); do_action(A_SEARCH_CHAR, 'd');
        do_action(A_SEARCH_APPLY, 0);
        st_ok("jump-abcd-no", blk == 5 && cur_cp() == 0x4E2D);  /* unchanged on miss */
    }
    /* glyph advance model */
    st_ok("adv-cjk", glyph_adv(0x4E2D) == 16 && glyph_adv(0x3001) == 16);
    st_ok("adv-latin", glyph_adv(0x41) == 10 && glyph_adv(0x3B1) == 10);
    /* restore launch state */
    blk = 0; page = 0; sel = 0; search_focus = 0; qlen = 0; query[0] = 0;
    char b[48]; int n = 0;
    const char *pre = "CHARMAP-SELFTEST ";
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

/* ---- GUI (logs pattern: canvas fill_rect + text2, layered) ---- */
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

/* Window 560x500 at (340,100): close button lands at x~874..892, well
   clear of the row-0 desktop icon rect (x>=968) - the WM hit-order
   pitfall found in the passkeys round. Content area is ~540 tall, not
   600 (passkeys round): the footer sits at y=452 with 16px of slack. */
#define WW 560
#define WH 500
#define GRID_X 12
#define GRID_Y 108
#define CELL_W 32
#define CELL_H 28
#define DETAIL_Y 340
#define FOOT_Y 452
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

/* Two-layer paint (logs round fix, applied from the first line here):
   rects -> canvas_show -> text; expose (r==1) repaints TEXT ONLY. */
static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, 0x1a222c);
    for (int g = 0; g < CM_NBLOCKS; g++)
        fill_rect(12 + g * 88, 36, 82, 28, g == blk ? 0x1f7a4d : 0x2b3644);
    fill_rect(12, 72, WW - 24, 28, search_focus ? 0x27435c : 0x232e3a);
    fill_rect(GRID_X, GRID_Y, COLS * CELL_W, ROWS * CELL_H, 0x11181f);
    /* selected cell highlight (rect layer: survives render_all) */
    {
        int ci = sel - page * PAGE_CELLS;
        if (ci >= 0 && ci < PAGE_CELLS) {
            int cx = GRID_X + (ci % COLS) * CELL_W;
            int cy = GRID_Y + (ci / COLS) * CELL_H;
            fill_rect(cx + 1, cy + 1, CELL_W - 2, CELL_H - 2, 0x27435c);
        }
    }
    fill_rect(12, DETAIL_Y, WW - 24, 100, 0x232e3a);
    fill_rect(12, FOOT_Y, 150, 32, 0x2b3644);
    fill_rect(174, FOOT_Y, 150, 32, 0x2b3644);
}
static void draw_glyph(int x, int y, int size, u32 cp) {
    char s[8];
    utf8_encode(cp, s);
    int adv = size == 32 ? (is_cjk_cp(cp) ? 32 : 20) : glyph_adv(cp);
    int cellw = size == 32 ? 48 : CELL_W;
    text2(gwin, x + (cellw - adv) / 2, y, size, 0xffffff, s);
}
static void draw_text(void) {
    if (gwin <= 0) return;
    text2(gwin, 12, 8, 16, 0xffffff, "Character Map");
    {
        char st[48]; int n = 0;
        const char *p = "7377 chars - ";
        while (*p) st[n++] = *p++;
        const char *g = cm_blocks[blk].name;
        while (*g) st[n++] = *g++;
        st[n++] = ' ';
        st[n++] = '(';
        char t[12]; udec(t, cm_blocks[blk].n); for (int i = 0; t[i]; i++) st[n++] = t[i];
        st[n++] = ')'; st[n] = 0;
        text2(gwin, WW - 12 - text_w(st, 14), 10, 14, 0x9fb6c2, st);
    }
    /* block chips */
    for (int g = 0; g < CM_NBLOCKS; g++)
        text2(gwin, 12 + g * 88 + 8, 42, 14, 0xffffff, cm_blocks[g].name);
    /* search field */
    {
        char sb[64]; int n = 0;
        const char *p = "Find (hex or name): ";
        while (*p) sb[n++] = *p++;
        for (int i = 0; i < qlen; i++) sb[n++] = query[i];
        if (search_focus) sb[n++] = '_';
        sb[n] = 0;
        text2(gwin, 18, 78, 14, 0xffffff, sb);
    }
    /* grid */
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            int idx = page * PAGE_CELLS + r * COLS + c;
            if (idx >= cm_blocks[blk].n) break;
            u32 cp = cm_blocks[blk].cps[idx];
            draw_glyph(GRID_X + c * CELL_W, GRID_Y + r * CELL_H + 6, 16, cp);
        }
    }
    /* detail panel: big glyph + encodings */
    {
        u32 cp = cur_cp();
        draw_glyph(18, DETAIL_Y + 14, 32, cp);
        int tx = 84;
        char l1[32]; int n = 0;
        const char *p = "U+";
        while (*p) l1[n++] = *p++;
        char t[8]; uhex(t, cp, 4); for (int i = 0; t[i]; i++) l1[n++] = t[i];
        l1[n] = 0;
        text2(gwin, tx, DETAIL_Y + 8, 16, 0xffffff, l1);
        const char *nm = (blk < 5) ? cm_blocks[blk].names[sel] : 0;
        if (nm && nm[0]) {
            char nb[96]; int m = 0;
            while (nm[m] && m < 90) { nb[m] = nm[m]; m++; }
            nb[m] = 0;
            text2(gwin, tx, DETAIL_Y + 30, 13, 0xd7dee5, nb);
        } else {
            text2(gwin, tx, DETAIL_Y + 30, 13, 0xd7dee5, "CJK Unified Ideograph");
        }
        /* UTF-8 + GBK bytes */
        {
            char eb[48]; int k = 0;
            char ub[8]; int ul = utf8_encode(cp, ub);
            p = "UTF-8: ";
            while (*p) eb[k++] = *p++;
            for (int i = 0; i < ul; i++) {
                char hx[4]; uhex(hx, (u8)ub[i], 2);
                eb[k++] = hx[0]; eb[k++] = hx[1]; eb[k++] = ' ';
            }
            if (k > 0 && eb[k - 1] == ' ') k--;
            p = "  GBK: ";
            while (*p) eb[k++] = *p++;
            int g = gbk_encode(cp);
            if (g == 0) { p = "(none)"; while (*p) eb[k++] = *p++; }
            else if (g < 0x100) { char hx[4]; uhex(hx, (u32)g, 2); eb[k++] = hx[0]; eb[k++] = hx[1]; }
            else { char hx[4]; uhex(hx, (u32)(g >> 8), 2); eb[k++] = hx[0]; eb[k++] = hx[1]; eb[k++] = ' '; uhex(hx, (u32)(g & 0xFF), 2); eb[k++] = hx[0]; eb[k++] = hx[1]; }
            eb[k] = 0;
            text2(gwin, tx, DETAIL_Y + 52, 13, 0xd7dee5, eb);
        }
        {
            char ib[64]; int k = 0;
            p = "Block: ";
            while (*p) ib[k++] = *p++;
            const char *g2 = cm_blocks[blk].range;
            while (*g2) ib[k++] = *g2++;
            p = "  -  ";
            while (*p) ib[k++] = *p++;
            char t2[12]; udec(t2, sel + 1); for (int i = 0; t2[i]; i++) ib[k++] = t2[i];
            p = " / ";
            while (*p) ib[k++] = *p++;
            udec(t2, cm_blocks[blk].n); for (int i = 0; t2[i]; i++) ib[k++] = t2[i];
            ib[k] = 0;
            text2(gwin, tx, DETAIL_Y + 74, 13, 0x9fb6c2, ib);
        }
    }
    /* footer */
    text2(gwin, 12 + 8, FOOT_Y + 8, 14, 0xffffff, "Prev page (PgUp)");
    text2(gwin, 174 + 8, FOOT_Y + 8, 14, 0xffffff, "Next page (PgDn)");
    {
        char fb[48]; int n = 0;
        const char *p = "Page ";
        while (*p) fb[n++] = *p++;
        char t[12]; udec(t, page + 1); for (int i = 0; t[i]; i++) fb[n++] = t[i];
        p = "/"; while (*p) fb[n++] = *p++;
        udec(t, block_pages(blk)); for (int i = 0; t[i]; i++) fb[n++] = t[i];
        p = "  -  clipboard: none";
        while (*p) fb[n++] = *p++;
        fb[n] = 0;
        text2(gwin, 340, FOOT_Y + 9, 13, 0x9fb6c2, fb);
    }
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
        for (int g = 0; g < CM_NBLOCKS; g++) {
            int x = 12 + g * 88;
            if (mx >= x && mx < x + 82) { *kind = A_BLOCK; *param = g; return 1; }
        }
        return 0;
    }
    if (my >= 72 && my < 100) { *kind = A_SEARCH_FOCUS; *param = 0; return 1; }
    if (my >= GRID_Y && my < GRID_Y + ROWS * CELL_H && mx >= GRID_X && mx < GRID_X + COLS * CELL_W) {
        int c = (mx - GRID_X) / CELL_W;
        int r = (my - GRID_Y) / CELL_H;
        int idx = page * PAGE_CELLS + r * COLS + c;
        if (idx < cm_blocks[blk].n) { *kind = A_SELECT; *param = idx; return 1; }
        return 0;
    }
    if (my >= FOOT_Y && my < FOOT_Y + 32) {
        if (mx >= 12 && mx < 162) { *kind = A_PAGE; *param = -1; return 1; }
        if (mx >= 174 && mx < 324) { *kind = A_PAGE; *param = 1; return 1; }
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
#define KC_0 36
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_4 30
#define KC_5 31
#define KC_6 32
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_SPACE 41
#define KC_SLASH 52
#define KC_RIGHT 66
#define KC_LEFT 67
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
    if (code >= KC_1 && code <= KC_6) { do_action(A_BLOCK, (int)(code - KC_1)); return; }
    if (code == KC_LEFT) { do_action(A_MOVE, -1); return; }
    if (code == KC_RIGHT) { do_action(A_MOVE, 1); return; }
    if (code == KC_UP) { do_action(A_MOVE, -COLS); return; }
    if (code == KC_DOWN) { do_action(A_MOVE, COLS); return; }
    if (code == KC_PGUP) { do_action(A_PAGE, -1); return; }
    if (code == KC_PGDN) { do_action(A_PAGE, 1); return; }
    if (code == KC_HOME) { do_action(A_SELECT, 0); return; }
    if (code == KC_END) { do_action(A_SELECT, cm_blocks[blk].n - 1); return; }
}

#ifndef HOST_TEST
void _start(void) {
    puts1("CHARMAP start\n");
    selftest();
    int win = gui_open("Character Map", 340, 100, WW, WH);
    if (win < 0) { puts1("CHARMAP nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("CHARMAP canvas fail\n");
    draw_all();
    puts1("CHARMAP-OK window open\n");
    print_select();
    u32 ev[4];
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
        if (r == 1) draw_text();
        if (acted) draw_all();
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "CHARMAP break r=";
        while (*p) b[n++] = *p++;
        char t[12]; udec(t, r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("CHARMAP closed\n");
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
