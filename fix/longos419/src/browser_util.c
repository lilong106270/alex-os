/* browser_util.c -- pure string/URL helpers shared by host + renderer. */

#include "types.h"
#include "browser_util.h"


int slen(const char *s);
void scopy(char *d, const char *s, int cap);
void scat(char *d, const char *s, int cap);
bool ci_eq(const char *a, const char *b, int n);
bool ci_n_eq(const char *a, const char *b);
void normalize_url_path(char *url, int cap);
void remove_dot_segments(char *path);
void resolve_url(const char *base, const char *loc, char *out, int cap);
u32 utf8_at(const char *s, int *adv);
void split_url(const char *url, char *scheme_host, char *path);
bool id_eq(const char *a, const char *b);
bool is_https(const char *u);
bool is_redirect(int st);
int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
void scopy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }
void scat(char *d, const char *s, int cap) { int n = slen(d); int i = 0; while (s[i] && n + i < cap - 1) { d[n + i] = s[i]; i++; } d[n + i] = 0; }
bool ci_eq(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
    }
    return true;
}
bool ci_n_eq(const char *a, const char *b) {
    int i = 0;
    while (b[i]) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
        i++;
    }
    return true;
}
void normalize_url_path(char *url, int cap) {
    int i = 0;
    while (url[i] && !(url[i] == '/' && url[i + 1] == '/')) i++;
    if (!url[i]) return;
    i += 2;
    while (url[i] && url[i] != '/') i++;
    if (!url[i]) return;
    int ps = i;
    int pe = ps;
    while (url[pe] && url[pe] != '?' && url[pe] != '#') pe++;
    char seg[2048]; int k = 0;
    for (int j = ps; j < pe && k + 1 < 2048; j++) seg[k++] = url[j];
    seg[k] = 0;
    remove_dot_segments(seg);
    /* splice the normalized path back; drop any '#fragment' tail */
    char tail[2048]; int t = 0;
    int q = pe;
    while (url[q] && url[q] != '#') { if (t + 1 < 2048) tail[t++] = url[q]; q++; }
    tail[t] = 0;
    int o = ps;
    for (int j = 0; seg[j] && o + 1 < cap; j++) url[o++] = seg[j];
    for (int j = 0; tail[j] && o + 1 < cap; j++) url[o++] = tail[j];
    url[o] = 0;
}
void remove_dot_segments(char *path) {
    char in[2048]; scopy(in, path, 2048);
    char out[2048]; int o = 0;
    int i = 0;
    while (in[i]) {
        if (in[i] == '.' && in[i + 1] == '.' && in[i + 2] == '/') { i += 3; continue; }
        if (in[i] == '.' && in[i + 1] == '/') { i += 2; continue; }
        if (in[i] == '/' && in[i + 1] == '.' && in[i + 2] == '/') { i += 2; continue; }
        if (in[i] == '/' && in[i + 1] == '.' && in[i + 2] == 0) { if (o + 1 < 2048) out[o++] = '/'; break; }
        if (in[i] == '/' && in[i + 1] == '.' && in[i + 2] == '.' && in[i + 3] == '/') {
            i += 3;
            while (o > 0 && out[o - 1] != '/') o--;
            if (o > 0) o--;
            continue;
        }
        if (in[i] == '/' && in[i + 1] == '.' && in[i + 2] == '.' && in[i + 3] == 0) {
            while (o > 0 && out[o - 1] != '/') o--;
            if (o > 0) o--;
            if (o + 1 < 2048) out[o++] = '/';
            break;
        }
        if (in[i] == '.' && in[i + 1] == 0) { i++; continue; }
        if (in[i] == '.' && in[i + 1] == '.' && in[i + 2] == 0) { i += 2; continue; }
        /* move one segment (up to the next '/') */
        if (in[i] == '/') { out[o++] = in[i++]; continue; }
        while (in[i] && in[i] != '/') { if (o + 1 < 2048) out[o++] = in[i]; i++; }
    }
    out[o] = 0;
    scopy(path, out, 2048);
}
void resolve_url(const char *base, const char *loc, char *out, int cap) {
    /* o189: absolute ws(s):// passes through like http(s)://.
       o197: about: likewise -- internal pages link to each other
       (about:history -> about:history-clear); without this the
       link is resolved relative to the base and mangles into
       "about:history/about:history-clear".
       o200 B8: file:// likewise -- about:downloads links to
       file:///DOWNLOADS/ (folder) and file:///DOWNLOADS/<name>
       (Open file); without this the folder link mangles into
       "about:downloads/file:///DOWNLOADS/" (run4 serial line 3296).
       This closes the o197 known boundary for file://.
       o210: h2c:// likewise -- an h2c page's links resolve against
       the h2c base; without this a relative link mangles the
       scheme into "h2c://host/h2c://..." forms. */
    if (ci_n_eq(loc, "http://") || ci_n_eq(loc, "https://") ||
        ci_n_eq(loc, "ws://") || ci_n_eq(loc, "wss://") ||
        ci_n_eq(loc, "about:") || ci_n_eq(loc, "file://") ||
        ci_n_eq(loc, "h2c://")) {
        scopy(out, loc, cap);
        normalize_url_path(out, cap);
        return;
    }
    if (loc[0] == '/' && loc[1] == '/') {
        char tmp[512]; scopy(tmp, base, 512);
        char *colon = tmp;
        while (*colon && *colon != ':') colon++;
        if (*colon) { *colon = 0; scat(tmp, ":", 512); scat(tmp, loc, 512); scopy(out, tmp, cap); normalize_url_path(out, cap); return; }
    }
    char sh[256], bp[2048];
    split_url(base, sh, bp);
    if (loc[0] == '?') {
        /* o189: query-only reference keeps the base path, swaps query */
        /* strip any old query/fragment from the base path */
        int cut = 0;
        while (bp[cut] && bp[cut] != '?' && bp[cut] != '#') cut++;
        bp[cut] = 0;
        scopy(out, sh, cap); scat(out, bp, cap); scat(out, loc, cap);
        normalize_url_path(out, cap);
        return;
    }
    if (loc[0] == '#') {
        /* o189: fragment-only reference: base without fragment */
        int cut = 0;
        while (bp[cut] && bp[cut] != '?' && bp[cut] != '#') cut++;
        bp[cut] = 0;
        scopy(out, sh, cap); scat(out, bp, cap);
        return;
    }
    if (loc[0] == '/') {
        scopy(out, sh, cap); scat(out, loc, cap);
        normalize_url_path(out, cap);
        return;
    }
    int bl = slen(bp);
    while (bl > 0 && bp[bl - 1] != '/') bl--;
    bp[bl] = 0;
    scopy(out, sh, cap); scat(out, bp, cap); scat(out, loc, cap);
    normalize_url_path(out, cap);
}
u32 utf8_at(const char *s, int *adv) {
    u8 c = (u8)s[0];
    if (c < 0x80) { *adv = 1; return c; }
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) { *adv = 2; return ((u32)(c & 0x1F) << 6) | (s[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) { *adv = 3; return ((u32)(c & 0x0F) << 12) | ((u32)(s[1] & 0x3F) << 6) | (s[2] & 0x3F); }
    if ((c & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) { *adv = 4; return ((u32)(c & 0x07) << 18) | ((u32)(s[1] & 0x3F) << 12) | ((u32)(s[2] & 0x3F) << 6) | (s[3] & 0x3F); }
    *adv = 1; return 0xFFFD;
}
void split_url(const char *url, char *scheme_host, char *path) {
    int i = 0;
    while (url[i] && !(url[i] == '/' && url[i + 1] == '/')) i++;
    if (url[i]) i += 2;
    int j = i;
    while (url[j] && url[j] != '/') j++;
    int k = 0;
    while (i < j && k < 200) scheme_host[k++] = url[i++];
    scheme_host[k] = 0;
    const char *sch_end = url;
    while (*sch_end && !(sch_end[0] == '/' && sch_end[1] == '/')) sch_end++;
    /* scheme_host needs the scheme too: rebuild */
    k = 0;
    const char *p = url;
    while (p < url + j && k < 200) scheme_host[k++] = *p++;
    scheme_host[k] = 0;
    if (url[j] == '/') scopy(path, url + j, 2048);
    else scopy(path, "/", 300);
}
bool id_eq(const char *a, const char *b) { return ci_eq(a, b, slen(b)) && slen(a) == slen(b); }
bool is_https(const char *u) { return ci_n_eq(u, "https://"); }
bool is_redirect(int st) { return st == 301 || st == 302 || st == 303 || st == 307 || st == 308; }