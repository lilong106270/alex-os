/* browser.c - the Alex OS web browser: a WM built-in app.
   O41-1: real pages (512 KiB buffer, streaming HTTP, redirects),
   UTF-8 / GBK / Big5 decoding, full entities, width-aware wrap.
   O41-2: CSS subset (cascade over tag/.class/#id + inline style:
   color, background, font-weight, font-size->fspx (o175: continuous px via fontm), text-align,
   display:none, margins) and images (PNG/GIF/JPEG via img.c,
   fetched and decoded inline, drawn as pixel lines). */
#include "types.h"
#include "net.h"
#include "fs.h"
#include "serial.h"
#include "keycode.h"
#include "gbk_table.h"
#include "big5_table.h"
#include "font.h"
#include "fontm.h"   /* o175: font metrics abstraction */
#include "memory.h"  /* o179: kmalloc for web-font face buffers */
#include "img.h"
#include "sched.h"

extern void console_text(u64, u64, const char *, u32);
extern void console_fill_rect(u64, u64, u64, u64, u32);
extern void console_put_pixel(u64, u64, u32);
extern void console_blend_pixel(u64, u64, u32, int);   /* o176: AA glyph pixel */
extern u32 console_bg(void);
extern const unsigned char *console_cjk_glyph(unsigned int);
void wm_redraw(void);

#define PANEL_C   0x0018242eu
#define FG        0x00d8e2eau
#define LINKC     0x0040d8f0u
#define TITLEFG   0x00ffffffu
#define BAR_BG    0x00202838u
#define PAGE_CAP  2097152u /* o157b: 2 MiB -- a 616 KiB page was cut to 524287 B by the old 512 KiB cap */
#define LINEBYTES 208
#define MAXL      8192 /* o157b: layout lines -- a 616 KiB page needs ~6160 lines at ~100 cols */
#define MAXSEG    4096   /* o168: raised with the CSS/box work */
#define MAXLINK   512    /* o168: raised with the CSS/box work */
#define MAXIMG    10

static char page[PAGE_CAP];
static u32 pagelen;
static char convbuf[PAGE_CAP];
static char cur_url[2048] = "about:start";
static char pagetitle[128];
static char status[96] = "Ready";

static char lines[MAXL][LINEBYTES];
static short linelen[MAXL];
static u32 linebg[MAXL];
static u8 linealign[MAXL];
static u16 lineh[MAXL];
static u16 linefs[MAXL];   /* o175: per-line font size in px (was u8 render scale 1/2) */
static u8 linefam[MAXL];  /* o178: per-line font family code (block family; 2 = sans default) */
static u8 lineital[MAXL]; /* o178: per-line italic flag (block style 2/3) */
static u8 lineweb[MAXL];  /* o179: per-line resolved web-font face id (0 = none) */
static u8 linewfl[MAXL];  /* o179: per-line exact bits (1 weight, 2 style) */
static u32 page_bg;
static short lineimg[MAXL];
static short linevid[MAXL];   /* o192: video frame line -> vids[] index, -1 = none */
static short linectl[MAXL];   /* o193: control-bar line -> vids[] index, -1 = none */
static short linels[MAXL];   /* o173: letter-spacing px per line, set at flush */
static int g_ls_px;          /* o173: letter-spacing of the line being drawn (render-time only; 0 during layout) */
static short linex[MAXL];     /* o168: text x offset in px (owning block box content x) */
static u32   line_y[MAXL];    /* o168: page y (px) of each line's top */
static int nlines;

/* o178: bold is the bold LEVEL (0 plain, 1 = weight 500..699,
   2 = weight >= 700); fam/ital are the seg's own family/italic.
   A seg with fam != its line family or ital != its line italic
   is "own-draw": the base pass skips its range (patch D2). */
typedef struct { short line; short c0, c1; short link; u32 color; u8 bold; u8 fam; u8 ital; u8 web; u8 wfl; } seg_t;   /* o179: web/wfl ride the seg */
static seg_t segs[MAXSEG];
static int nsegs;
typedef struct { char url[256]; short line; short c0, c1; short form; short ffield; short dl; char dlname[96]; } link_t; /* o153: form>=0 => submit button for forms[form]; o186: ffield>=0 => file-field link (form = its form); o187: dl>=0 => <a download> link, dlname = suggested name ("" = URL fallback) */
static link_t links[MAXLINK];
static int nlinks;
/* o153: form model. A form is opened by <form action method>, fields are
   collected from named <input> elements inside it; a submit <input>
   registers a clickable link (link_t.form) that triggers submission. */
#define MAXFORM 8
#define MAXFIELD 16
typedef struct { char name[32]; char value[64]; u8 kind; /* o186: 0 text, 1 file */ char path[256]; /* o186: file field path (typed, never in value) */ } field_t;
typedef struct { char action[256]; int method; /* 0 GET, 1 POST */ int enctype; /* o186: 0 urlencoded, 1 multipart */ field_t fields[MAXFIELD]; int nfields; } form_t;
static form_t forms[MAXFORM];
static int nforms;
static int cur_form; /* form index being laid out, or -1 */
typedef struct { img_t im; int dw, dh; } bimg_t;
static bimg_t bimgs[MAXIMG];
static int nbimgs;

static char hist[10][256];
static int hpos = -1, hcount;
static char editbuf[256];
static bool editing, edit_fresh, started;
static int edit_file_form = -1, edit_file_field = -1; /* o186: file-path edit target; -1 = address bar */
static const char *path_base(const char *p);
static char titlebuf[144];
static int scroll_lines;

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void scat(char *d, const char *s, int cap) { int n = slen(d); int i = 0; while (s[i] && n + i < cap - 1) { d[n + i] = s[i]; i++; } d[n + i] = 0; }
static bool ci_eq(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
    }
    return true;
}
static bool ci_n_eq(const char *a, const char *b) {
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
static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int atoi_s(const char *s, int n) {
    int v = 0, i = 0;
    while (i < n && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (s[i] - '0'); i++; }
    return v;
}

/* ---------------- fetch ---------------- */
static u32 sink_off;
static bool page_sink(void *v, const u8 *data, u32 n) {
    (void)v;
    if (sink_off >= PAGE_CAP) return true;
    if (sink_off + n > PAGE_CAP) n = PAGE_CAP - sink_off;
    for (u32 i = 0; i < n; i++) page[sink_off + i] = (char)data[i];
    sink_off += n;
    return true;
}
static bool is_https(const char *u) { return ci_n_eq(u, "https://"); }
static bool is_redirect(int st) { return st == 301 || st == 302 || st == 303 || st == 307 || st == 308; }
static void split_url(const char *url, char *scheme_host, char *path) {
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
/* o189: RFC 3986 section 5.2.4 dot-segment removal, in place on the
   path string (query/fragment already split off by the caller). */
static void remove_dot_segments(char *path) {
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

/* o189: normalize the path part of a full URL in place (dot segments
   removed; fragment dropped). Query is preserved. */
static void normalize_url_path(char *url, int cap) {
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

static void resolve_url(const char *base, const char *loc, char *out, int cap) {
    /* o189: absolute ws(s):// passes through like http(s)://. */
    if (ci_n_eq(loc, "http://") || ci_n_eq(loc, "https://") ||
        ci_n_eq(loc, "ws://") || ci_n_eq(loc, "wss://")) {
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

/* o189: resolve a WebSocket URL against the current page. Absolute
   ws(s):// passes through; relative forms resolve against the page
   URL's path, then the scheme flips http->ws / https->wss. */
void browser_resolve_ws(const char *rel, char *out, int cap) {
    char tmp[2048];
    if (ci_n_eq(rel, "ws://") || ci_n_eq(rel, "wss://")) { scopy(out, rel, cap); return; }
    resolve_url(cur_url, rel, tmp, sizeof(tmp));
    if (ci_n_eq(tmp, "https://")) { scopy(out, "wss://", cap); scat(out, tmp + 8, cap); return; }
    if (ci_n_eq(tmp, "http://")) { scopy(out, "ws://", cap); scat(out, tmp + 7, cap); return; }
    scopy(out, tmp, cap);
}
static bool fetch_once(const char *url, int *status, dl_result_t *dl, const char *force_name) {
    sink_off = 0;
    if (is_https(url)) {
        int n = net_https_get(url, (u8 *)page, PAGE_CAP);
        if (n < 0) return false;
        sink_off = (u32)n;
        *status = net_http_last_status();
        return true;
    }
    if (!ci_n_eq(url, "http://")) return false;
    /* o187: HTTPS downloads are not in this step (no drain hook in the
       TLS path); dl stays inert there and the page load proceeds. */
    long got = dl ? net_http_get_dl(url, page_sink, 0, dl, force_name)
                  : net_http_get_cb(url, page_sink, 0);
    *status = net_http_last_status();
    if (got < 0) return false;   /* o178hunt: transport failed or headers never arrived */
    if (!got && *status == 0) return false;
    return true;
}
static bool fetch_url(const char *url, int *final_status, dl_result_t *dl, const char *force_name) {
    char cur[2048]; scopy(cur, url, 2048);
    for (int hop = 0; hop < 7; hop++) {
        int st = 0;
        bool ok = false;
        for (int attempt = 0; attempt < 3 && !ok; attempt++) {
            ok = fetch_once(cur, &st, dl, force_name);
            if (!ok) { serial_text("[BROWSE] fetch retry "); serial_hex32((u32)attempt); serial_text("\r\n"); }
        }
        if (!ok) return false;
        if (is_redirect(st) && net_http_last_location()[0]) {
            char nxt[512];
            resolve_url(cur, net_http_last_location(), nxt, 512);
            serial_text("[BROWSE] redirect "); serial_hex32((u32)st); serial_text(" -> "); serial_text(nxt); serial_text("\r\n");
            scopy(cur, nxt, 512);
            continue;
        }
        pagelen = sink_off;
        if (pagelen >= PAGE_CAP) pagelen = PAGE_CAP - 1;
        page[pagelen] = 0;
        scopy(cur_url, cur, 512);
        if (final_status) *final_status = st;
        serial_text("[BROWSE] status "); serial_hex32((u32)st); serial_text(" bytes="); serial_hex32(pagelen); serial_text("\r\n");
        return true;
    }
    return false;
}
static u8 *bin_target;
static u32 bin_cap, bin_off;
static bool bin_sink(void *v, const u8 *data, u32 n) {
    (void)v;
    if (bin_off >= bin_cap) return true;
    if (bin_off + n > bin_cap) n = bin_cap - bin_off;
    for (u32 i = 0; i < n; i++) bin_target[bin_off + i] = data[i];
    bin_off += n;
    return true;
}
static u32 fetch_binary(const char *url, u8 *out, u32 cap) {
    char cur[2048]; scopy(cur, url, 2048);
    for (int hop = 0; hop < 5; hop++) {
        int st = 0;
        if (is_https(cur)) {
            int n = net_https_get(cur, out, cap);
            if (n < 0) return 0;
            st = net_http_last_status();
            if (is_redirect(st) && net_http_last_location()[0]) {
                char nxt[512]; resolve_url(cur, net_http_last_location(), nxt, 512);
                scopy(cur, nxt, 512); continue;
            }
            return (u32)n;
        }
        if (!ci_n_eq(cur, "http://")) return 0;
        bin_target = out; bin_cap = cap; bin_off = 0;
        net_http_get_cb_nc(cur, bin_sink, 0);   /* o183: fonts/images/scripts keep their own caches */
        st = net_http_last_status();
        if (is_redirect(st) && net_http_last_location()[0]) {
            char nxt[512]; resolve_url(cur, net_http_last_location(), nxt, 512);
            scopy(cur, nxt, 512); continue;
        }
        if (!bin_off && st == 0) return 0;
        return bin_off;
    }
    return 0;
}

/* ---------------- charset conversion ---------------- */
static int utf8_len(u32 cp) { return cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4; }
static void utf8_put(char *dst, u32 *o, u32 cap, u32 cp) {
    if (cp < 0x80) { if (*o < cap) dst[(*o)++] = (char)cp; }
    else if (cp < 0x800) { if (*o + 2 <= cap) { dst[(*o)++] = (char)(0xC0 | (cp >> 6)); dst[(*o)++] = (char)(0x80 | (cp & 0x3F)); } }
    else if (cp < 0x10000) { if (*o + 3 <= cap) { dst[(*o)++] = (char)(0xE0 | (cp >> 12)); dst[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3F)); dst[(*o)++] = (char)(0x80 | (cp & 0x3F)); } }
    else { if (*o + 4 <= cap) { dst[(*o)++] = (char)(0xF0 | (cp >> 18)); dst[(*o)++] = (char)(0x80 | ((cp >> 12) & 0x3F)); dst[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3F)); dst[(*o)++] = (char)(0x80 | (cp & 0x3F)); } }
}
static u32 utf8_at(const char *s, int *adv) {
    u8 c = (u8)s[0];
    if (c < 0x80) { *adv = 1; return c; }
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) { *adv = 2; return ((u32)(c & 0x1F) << 6) | (s[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) { *adv = 3; return ((u32)(c & 0x0F) << 12) | ((u32)(s[1] & 0x3F) << 6) | (s[2] & 0x3F); }
    if ((c & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) { *adv = 4; return ((u32)(c & 0x07) << 18) | ((u32)(s[1] & 0x3F) << 12) | ((u32)(s[2] & 0x3F) << 6) | (s[3] & 0x3F); }
    *adv = 1; return 0xFFFD;
}
static int cp_cols(u32 cp) { return (cp < 0x80 || (cp >= 0x800 && cp < 0x800)) ? 1 : (cp < 0x800 ? 1 : 2); }
static int str_cols(const char *s, int n) {
    int cols = 0, i = 0;
    while (i < n) { int adv; u32 cp = utf8_at(s + i, &adv); cols += (cp < 0x800 ? 1 : 2); i += adv; }
    return cols;
}
static void lc(char *dst, const char *src, int cap) {
    int i = 0;
    while (src[i] && i < cap - 1) { char c = src[i]; if (c >= 'A' && c <= 'Z') c += 32; dst[i] = c; i++; }
    dst[i] = 0;
}
static bool is_gbk_charset(const char *cs) { return ci_n_eq(cs, "gb") || ci_n_eq(cs, "gbk") || ci_n_eq(cs, "gb2312") || ci_n_eq(cs, "gb18030") || ci_n_eq(cs, "x-gbk"); }
static bool is_big5_charset(const char *cs) { return ci_n_eq(cs, "big5") || ci_n_eq(cs, "big-5") || ci_n_eq(cs, "big5-hkscs") || ci_n_eq(cs, "cn-big5"); }
static const char *prepare_doc(void) {
    const char *cs = net_http_last_charset();
    char low[32]; lc(low, cs, 32);
    const char *raw = page;
    u32 rawlen = pagelen;
    if (!low[0]) {
        u32 lim = rawlen < 4096 ? rawlen : 4096;
        for (u32 i = 0; i + 8 < lim; i++) {
            if (ci_n_eq(raw + i, "charset")) {
                u32 j = i + 7;
                while (j < lim && (raw[j] == ' ' || raw[j] == '=' || raw[j] == '"' || raw[j] == '\'')) j++;
                int k = 0;
                while (j < lim && k < 30) {
                    char c = raw[j];
                    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) break;
                    low[k++] = (c >= 'A' && c <= 'Z') ? c + 32 : c;
                    j++;
                }
                low[k] = 0;
                break;
            }
        }
    }
    if (is_gbk_charset(low) || is_big5_charset(low)) {
        const u16 *tab = is_gbk_charset(low) ? gbk_tab : big5_tab;
        u32 o = 0, i = 0;
        while (i < rawlen) {
            u8 c = (u8)raw[i];
            if (c < 0x80) {
                u32 cp = c;
                if (is_gbk_charset(low) && c == 0x80) cp = 0x20AC;
                utf8_put(convbuf, &o, PAGE_CAP - 1, cp);
                i++;
            } else if (c >= 0x81 && i + 1 < rawlen) {
                u8 t = (u8)raw[i + 1];
                if (t >= 0x40 && t <= 0xFE && t != 0x7F) {
                    u16 cp = tab[(c - 0x81) * 191 + (t - 0x40)]; /* tables include the 0x7F slot (verified vs Python codecs) */
                    if (cp) utf8_put(convbuf, &o, PAGE_CAP - 1, cp);
                    else utf8_put(convbuf, &o, PAGE_CAP - 1, 0xFFFD);
                    i += 2;
                } else { utf8_put(convbuf, &o, PAGE_CAP - 1, 0xFFFD); i++; }
            } else { utf8_put(convbuf, &o, PAGE_CAP - 1, 0xFFFD); i++; }
        }
        convbuf[o] = 0;
        return convbuf;
    }
    return raw;
}

/* ---------------- CSS subset ---------------- */
#define CSS_POOL 524288  /* o168: 64KiB -> 512KiB (framework stylesheets) */
#define MAXRULES 1024   /* o168: 128 -> 1024 */
static char css_pool[CSS_POOL];
typedef struct {
    u32 fg, bg;        /* 0xFFFFFFFF = unset */
    short bold;        /* -1 unset, 0/1 */
    short scale;       /* 0 unset, 1/2 */
    short align;       /* -1 unset, 0 left 1 center 2 right */
    short hide;        /* -1 unset, 0 show, 1 none (derived from disp, o168) */
    short mart, marb;  /* o168: margin-top/bottom in px, -1 unset */
    short marl, marr;  /* o168: margin-left/right in px, -1 unset */
    short padt, padr, padb, padl; /* o168: padding in px, -1 unset (padl was columns) */
    short bw;          /* o168: border width px (all sides), -1 unset */
    short bstyle;      /* o168: border style: -1 unset, 0 none, 1 solid (dashed/dotted drawn solid) */
    u32 bc;            /* o168: border color, 0xFFFFFFFF unset */
    short lh;          /* o168: line-height px, -1 unset */
    int width, height; /* o168: px-resolved cache, filled by style_resolve (o169); -1 = auto */
    /* o173: grid track specs (packed len_spec array) live in the
       cdelta and travel with the cascade's struct copies;
       gd_container_begin takes the container's computed style by
       value (G->cst = *st). (The o173 fr-track failure was first
       blamed on this copy; the real cause was gd_finalize's
       spec >= 0 guard discarding negative-packed LU_FR specs.) */
    /* o169: length specs. A spec packs (unit << 28) | value-in-tenths,
       -1 = unset. Units: 0 px, 1 %, 2 em, 3 rem, 4 vw, 5 vh, 6 pt.
       Value is the CSS number x10, so 12.5em and 33.3% survive. */
    int w_l, h_l;      /* width / height specs */
    int minw, maxw, minh, maxh; /* min/max width/height specs */
    int mart_l, marr_l, marb_l, marl_l; /* margin side specs (auto = flag) */
    int padt_l, padr_l, padb_l, padl_l; /* padding side specs */
    short mlauto, mrauto; /* o169: margin-left/right: auto (-1 unset) */
    int fs_l;          /* o169: font-size spec (resolved vs parent fs) */
    int lh_l;          /* o169: line-height spec: units as above + 7 = unitless x fs */
    int fspx;          /* o169: computed font-size in px (post-cascade) */
    short disp;        /* display: -1 unset, 0 block 1 inline 2 inline-block 3 flex 4 grid 5 none 6 other 7 table 8 table-row 9 table-cell (o169) */
    /* o170: flex properties. Factors are x100 fixed point. */
    short fdir;        /* flex-direction: -1 unset, 0 row, 1 row-reverse, 2 column, 3 column-reverse */
    short fwrap;       /* flex-wrap: -1 unset, 0 nowrap, 1 wrap */
    short fjust;       /* justify-content: -1 unset, 0 start, 1 center, 2 end, 3 space-between, 4 space-around, 5 space-evenly */
    short falign;      /* align-items: -1 unset, 0 stretch, 1 flex-start, 2 center, 3 flex-end, 4 baseline */
    short fself;       /* align-self: same encoding, -1 = auto (use container's align-items) */
    int fgrow, fshrink; /* flex-grow / flex-shrink x100, -1 unset */
    int fbasis;        /* flex-basis length spec, -1 = auto */
    int gapr_l, gapc_l; /* row-gap / column-gap length specs */
    /* o171: positioning / stacking / overflow */
    short pos;         /* position: -1 unset, 0 static 1 relative 2 absolute 3 fixed 4 sticky */
    int off_t, off_r, off_b, off_l; /* inset specs: -1 unset, -2 auto; value may pack negative tenths (see parse_off_len) */
    int zidx;          /* z-index value, valid only when zset */
    bool zset;         /* z-index explicitly set (else auto) */
    short ovf;         /* overflow: -1 unset, 0 visible 1 hidden 2 scroll 3 auto */
    /* o173: grid template + explicit placement. Track specs pack
       like length specs; unit 8 (LU_FR) = fr, tenths = weight x10,
       read only by the grid machinery (never fed to len_resolve).
       Placement: gcol_s/grow_s = start line (>=1) or -1 auto;
       gcol_e/grow_e = end line (>=1), -1 auto, <= -2 = span N
       encoded as -N. */
    int gtc[12]; short ngtc;
    int gtr[8]; short ngtr;
    int gcol_s, gcol_e, grow_s, grow_e;
    short jitems;      /* justify-items: -1 unset, 0 stretch, 1 start, 2 center, 3 end */
    short flt;         /* float: -1 unset, 0 none, 1 left, 2 right */
    short clr;         /* clear: -1 unset, 0 none, 1 left, 2 right, 3 both */
    /* o173: text items */
    short wsp;         /* white-space: -1 unset, 0 normal, 1 nowrap, 2 pre, 3 pre-wrap, 4 pre-line */
    short tov;         /* text-overflow: -1 unset, 0 clip, 1 ellipsis */
    short wbrk;        /* word-break/overflow-wrap: -1 unset, 0 normal, 1 break-all, 2 break-word */
    short valign;      /* vertical-align: -1 unset, 0 baseline, 1 top, 2 middle, 3 bottom, 4 sub, 5 super */
    int tind_l;        /* text-indent spec */
    int lsp_l;         /* letter-spacing spec (-2 = normal) */
    short lspx;        /* letter-spacing resolved to px at style_resolve */
    short fam;         /* o175/o178: font-family code: 0 unset, 1 serif, 2 sans-serif, 3 monospace, 4 cursive, 5 fantasy, 6 other-named */
    short style;       /* o178: font style: 0 unset, 1 normal,
                          2 italic, 3 oblique */
    short weight;      /* o178: font weight 100..900; 0 = unset */
    /* o179: named web font. famname = first named token of the
       font-family list ("" = none); famname_set = font-family was
       declared at all (even all-generic, so a later "serif"-only
       rule clears an earlier rule's name); webface = resolved
       web-font face id (TTF_FACE_WEB_BASE.., 0 = none); webfl bit0
       = weight-exact match, bit1 = style-exact match (the renderer
       suppresses synthetic bold/italic only on an exact match). */
    char famname[48];
    bool famname_set;
    short webface;
    short webfl;
    /* o173: ::first-letter / ::first-line paint subset (fg/bold/
       scale only), filled by the cascade from pseudo-element rules */
    u32 pfl_fg, pfn_fg;
    short pfl_bold, pfl_scale, pfn_bold, pfn_scale;
    bool has_pfl, has_pfn;
} cdelta;
/* o172: selectors are parsed once into compounds joined by
   combinators. A compound is a list of simple selectors (tag / class
   / id / attribute / structural pseudo-class); a complex selector is
   up to SEL_MAXCOMP compounds, matched right-to-left against the
   element's parse-time context chain (ancestors + previous siblings).
   Specificity: id 100 + class/attribute/pseudo-class 10 + tag 1,
   summed over the whole complex selector (:not() contributes its
   argument's specificity); the cascade walks rules in one global
   (specificity, source-order) sequence (rule_order). */
#define SEL_MAXSS 6
#define SEL_MAXCOMP 4
#define SEL_MAXVAR 16
#define SEL_STR 40
#define SEL_PSIB 3
#define SS_TAG 1
#define SS_CLS 2
#define SS_ID  3
#define SS_ATR 4
#define SS_PSE 5
/* structural pseudo codes (dynamic pseudos never reach storage) */
#define PS_FIRST 1   /* :first-child */
#define PS_LAST  2   /* :last-child */
#define PS_NTH   3   /* :nth-child(an+b) */
#define PS_FTYPE 4   /* :first-of-type */
#define PS_LTYPE 5   /* :last-of-type */
#define PS_NTYPE 6   /* :nth-of-type(an+b) */
#define PS_EMPTY 7   /* :empty */
#define PS_ROOT  8   /* :root */
#define PS_NOT   9   /* :not(simple) */
#define PS_NLAST 10  /* :nth-last-child(an+b) */
#define PS_NLTYPE 11 /* :nth-last-of-type(an+b) */
typedef struct {
    u8 kind;             /* SS_* */
    u8 op;               /* SS_ATR: 0 exists 1 = 2 ~= 3 |= 4 ^= 5 $= 6 *= ; SS_PSE: PS_* code */
    u8 inner;            /* 1 = this entry is the argument of a :not() (via sub), not a standalone condition */
    char name[SEL_STR];  /* tag (lowercased) / class / id / attribute name (lowercased) */
    char val[SEL_STR];   /* attribute value */
    short na, nb;        /* an+b coefficients for nth pseudos */
    short sub;           /* PS_NOT: index+1 of the inner simple selector in the same compound */
} ssel_t;
typedef struct {
    ssel_t ss[SEL_MAXSS];
    short nss;
    u8 comb;             /* combinator to the compound on the LEFT: 0 first, 1 descendant, 2 child, 3 adjacent, 4 general sibling */
} scomp_t;
/* matchable element data: one element, or one previous sibling */
typedef struct {
    char tag[14]; char cls[96]; char id[48];
    char at_name[6][20]; char at_val[6][48]; short nat;
    short cix, tix;      /* 0-based sibling / same-tag index, -1 = unknown */
    short nsib, ntib;    /* sibling / same-tag totals, -1 = not final yet */
    bool empty;          /* no element children and no non-whitespace text (parser's streaming view) */
} sdat_t;
typedef struct {
    sdat_t s;                  /* the element itself */
    sdat_t psib[SEL_PSIB];     /* previous siblings, nearest first */
    short npsib;
    char cust[SEL_MAXVAR][16];   /* custom properties from matching rules (cascade order, later wins) */
    char custv[SEL_MAXVAR][64];
    short ncust;
    char icust[SEL_MAXVAR][16];  /* custom properties from the inline style */
    char icustv[SEL_MAXVAR][64];
    short nicust;
} cctx_t;
typedef struct {
    scomp_t cp[SEL_MAXCOMP];
    short ncp;
    int spec;                  /* specificity, summed over all compounds */
    char cust[SEL_MAXVAR][16];   /* custom property names this rule declares */
    char custv[SEL_MAXVAR][64];  /* raw values (var() expands at use, in the using element's context) */
    short ncust;
    char raw[640];               /* declarations whose values contain var(): normal layer, re-parsed per element */
    char rawi[320];              /* same, !important layer */
    short pel;                 /* o173: 0 none, 1 ::first-letter, 2 ::first-line (selector tail) */
    cdelta d; cdelta di;         /* typed declarations (o168 cascade) */
} crule;
static int rule_order[MAXRULES];   /* rule indices in (specificity, source) order */
static cctx_t ctxstk[40];          /* parse-time element context chain, mirrors sstack 1:1 */
static int ctxdepth;
static cctx_t *g_vchain;           /* var() environment of the style_for in progress */
static int g_vdepth;
static int media_vw;               /* @media width basis: root content px width of this page */
static crule rules[MAXRULES];
static int nrules;

static void delta_init(cdelta *d);
/* ---------------- O41-3b: DOM registry, patches, scripts ----------------
 * layout() registers every element (tag/id/class/onclick/line span/text).
 * JS writes go into a patch table keyed by element id (or by layout
 * generation + index for id-less elements); layout applies patches as
 * it re-parses, so a patch + re-layout acts like a live DOM mutation. */
#define MAXEL 1024   /* o172: 96 -> 1024 (o167 3.o172) */
typedef struct {
    char id[48]; char tag[14]; char cls[96]; char onclick[192];
    short line0, line1;
    char text[224];
    cdelta st;                 /* computed style at registration */
    short box;                 /* o168: box tree index, -1 = none */
    short link;                /* o170: links[] index for <a> elements, -1 = none */
    /* o172: selector context -- generic attributes beyond id/class
       (those two live in their own fields and are served from there)
       plus the element's sibling position for structural pseudos */
    char at_name[6][20];
    char at_val[6][48];
    short nat;
    short cix, tix;            /* 0-based index among siblings / among same-tag siblings; -1 = unknown */
} elrec_t;
static elrec_t els[MAXEL];
static int nels;
static int layout_gen;
typedef struct {
    char id[48];               /* empty + gen/idx set = id-less element */
    int gen, idx;
    bool has_text, is_html;
    char text[1024];
    cdelta st; bool has_st;
    bool used;
} elpatch_t;
#define MAXPATCH 256   /* o172: 48 -> 256 */
static elpatch_t patches[MAXPATCH];
static bool js_dirty;          /* a patch changed: re-layout on next render */
static bool scripts_pending;   /* run captured scripts at end of layout */
static bool emitting_patch;    /* emit_text bypass while emitting patch content */
static int frag_depth;         /* innerHTML fragment reparse depth */
#define MAXSCRIPTS 12
typedef struct { char src[256]; u32 off, len; bool external; } script_t;
static script_t pg_scripts[MAXSCRIPTS];
static int nscripts;
static const char *doc_base;
extern void jsdom_begin_page(void);
extern bool jsdom_eval(const char *code, u32 len, const char *name);
extern bool jsdom_on_click(int elidx);
extern bool jsdom_el_has_handler(int elidx);
extern void jsdom_pump(void);
extern bool jsdom_timers_pending(void);
extern bool jsdom_nav_peek(void);
extern bool jsdom_nav_pending(char *out, int cap);

static elpatch_t *patch_find(const char *id, int gen, int idx, bool create) {
    for (int i = 0; i < MAXPATCH; i++) {
        if (!patches[i].used) continue;
        if (id && id[0]) { if (patches[i].id[0] && ci_eq(patches[i].id, id, slen(id)) && slen(patches[i].id) == slen(id)) return &patches[i]; }
        else if (!patches[i].id[0] && patches[i].gen == gen && patches[i].idx == idx) return &patches[i];
    }
    if (!create) return 0;
    for (int i = 0; i < MAXPATCH; i++) {
        if (patches[i].used) continue;
        patches[i].used = true;
        patches[i].id[0] = 0; if (id) scopy(patches[i].id, id, 48);
        patches[i].gen = gen; patches[i].idx = idx;
        patches[i].has_text = false; patches[i].is_html = false; patches[i].text[0] = 0;
        patches[i].has_st = false; delta_init(&patches[i].st);
        return &patches[i];
    }
    return 0;
}
static int patch_index_of(elpatch_t *p) { return p ? (int)(p - patches) : -1; }
static void parse_content(const char *doc);
static void run_page_scripts(void);

static void delta_init(cdelta *d) {
    d->fg = 0xFFFFFFFFu; d->bg = 0xFFFFFFFFu;
    d->bold = -1; d->scale = 0; d->align = -1; d->hide = -1;
    d->mart = -1; d->marb = -1; d->marl = -1; d->marr = -1;
    d->padt = -1; d->padr = -1; d->padb = -1; d->padl = -1;
    d->bw = -1; d->bstyle = -1; d->bc = 0xFFFFFFFFu; d->lh = -1;
    d->width = -1; d->height = -1; d->disp = -1;
    d->w_l = -1; d->h_l = -1;
    d->minw = -1; d->maxw = -1; d->minh = -1; d->maxh = -1;
    d->mart_l = -1; d->marr_l = -1; d->marb_l = -1; d->marl_l = -1;
    d->padt_l = -1; d->padr_l = -1; d->padb_l = -1; d->padl_l = -1;
    d->mlauto = -1; d->mrauto = -1; d->fs_l = -1; d->lh_l = -1; d->fspx = 0;
    d->fdir = -1; d->fwrap = -1; d->fjust = -1; d->falign = -1; d->fself = -1;
    d->fgrow = -1; d->fshrink = -1; d->fbasis = -1; d->gapr_l = -1; d->gapc_l = -1;
    d->pos = -1; d->off_t = -1; d->off_r = -1; d->off_b = -1; d->off_l = -1;
    d->zidx = 0; d->zset = false; d->ovf = -1;
    for (int k = 0; k < 12; k++) d->gtc[k] = -1;
    d->ngtc = 0;
    for (int k = 0; k < 8; k++) d->gtr[k] = -1;
    d->ngtr = 0;
    d->gcol_s = -1; d->gcol_e = -1; d->grow_s = -1; d->grow_e = -1;
    d->jitems = -1; d->flt = -1; d->clr = -1;
    d->wsp = -1; d->tov = -1; d->wbrk = -1; d->valign = -1;
    d->tind_l = -1; d->lsp_l = -1; d->lspx = 0;
    d->fam = 0; d->style = 0; d->weight = 0;   /* o178 */
    d->famname[0] = 0; d->famname_set = false; d->webface = 0; d->webfl = 0;   /* o179 */
    d->pfl_fg = 0xFFFFFFFFu; d->pfn_fg = 0xFFFFFFFFu;
    d->pfl_bold = -1; d->pfl_scale = 0; d->pfn_bold = -1; d->pfn_scale = 0;
    d->has_pfl = false; d->has_pfn = false;
}
/* o172: selector / var() / @media / @import accounting, declared
   early because the CSS machine below parse_color uses them; the
   layout epilogue prints them as one [SEL] line */
static int sel_desc_n, sel_child_n, sel_adj_n, sel_sib_n, sel_attr_n, sel_pseudo_n;
static int sel_dyn_n, sel_notx_n, sel_bad_n, el_over_n;
static int var_used_n, var_fb_n, var_bad_n, var_cyc_n;
static int media_on_n, media_off_n, media_type_n, media_unk_n;
static int imp_n, imp_miss_n;
static int webfont_ok_n, webfont_miss_n, webfont_woff2_n, webfont_big_n, webfont_bad_n;   /* o179: @font-face accounting */
static int gd_tpl_part;   /* o173: grid template tokens not honored as written */
static int txt_part_n;    /* o173: text features requested but approximated */
static int pfl_n, pfn_n;  /* o173: elements with ::first-letter / ::first-line paint */
static int g_media_cols;
static bool g_fixup_needed;   /* page uses :last-child/:last-of-type/:nth-last-* */
static bool tag_eq(const char *t, const char *name);
static int box_bw(const cdelta *st);
static u32 parse_color(const char *s, int n) {
    static const char *NAMES[] = {"black","white","red","green","blue","yellow","cyan","magenta","gray","grey","orange","purple","pink","brown","lime","navy","teal","silver","maroon","olive","aqua","fuchsia","coral","gold","violet","indigo","khaki","salmon","crimson","skyblue","lightblue","lightgreen","darkblue","darkgreen","darkred",0};
    static const u32 VALS[] = {0x000000,0xffffff,0xff0000,0x008000,0x0000ff,0xffff00,0x00ffff,0xff00ff,0x808080,0x808080,0xffa500,0x800080,0xffc0cb,0xa52a2a,0x00ff00,0x000080,0x008080,0xc0c0c0,0x800000,0x808000,0x00ffff,0xff00ff,0xff7f50,0xffd700,0xee82ee,0x4b0082,0xf0e68c,0xfa8072,0xdc143c,0x87ceeb,0xadd8e6,0x90ee90,0x00008b,0x006400,0x8b0000};
    if (n <= 0) return 0xFFFFFFFFu;
    if (s[0] == '#') {
        if (n == 7) {
            int r = hexv(s[1]) * 16 + hexv(s[2]), g = hexv(s[3]) * 16 + hexv(s[4]), b = hexv(s[5]) * 16 + hexv(s[6]);
            if (r < 0 || g < 0 || b < 0) return 0xFFFFFFFFu;
            return ((u32)r << 16) | ((u32)g << 8) | (u32)b;
        }
        if (n == 4) {
            int r = hexv(s[1]), g = hexv(s[2]), b = hexv(s[3]);
            if (r < 0 || g < 0 || b < 0) return 0xFFFFFFFFu;
            return ((u32)(r * 17) << 16) | ((u32)(g * 17) << 8) | (u32)(b * 17);
        }
        return 0xFFFFFFFFu;
    }
    if (ci_n_eq(s, "rgb(")) {
        int v[3] = {0, 0, 0}, vi = 0, cur = 0; bool innum = false;
        for (int i = 4; i < n && vi < 3; i++) {
            if (s[i] >= '0' && s[i] <= '9') { cur = cur * 10 + (s[i] - '0'); innum = true; }
            else if (innum) { v[vi++] = cur; cur = 0; innum = false; }
        }
        if (innum && vi < 3) v[vi] = cur;
        return ((u32)v[0] << 16) | ((u32)v[1] << 8) | (u32)v[2];
    }
    char low[24]; int m = n < 23 ? n : 23;
    for (int i = 0; i < m; i++) { char c = s[i]; if (c >= 'A' && c <= 'Z') c += 32; low[i] = c; }
    low[m] = 0;
    for (int i = 0; NAMES[i]; i++) if (ci_eq(low, NAMES[i], slen(NAMES[i])) && slen(NAMES[i]) == m) return VALS[i];
    return 0xFFFFFFFFu;
}
/* o168: parse a px length: digits with an optional "px" suffix.
   Rejects %, em/rem/vw units (o169), negatives and unitless decimals. */
static bool px_val(const char *V, int vlen, int *out) {
    int i = 0, v = 0; bool any = false;
    while (i < vlen && V[i] >= '0' && V[i] <= '9') { v = v * 10 + (V[i] - '0'); i++; any = true; }
    if (!any) return false;
    if (i < vlen) {
        if (!(V[i] == 'p' && i + 1 < vlen && (V[i + 1] == 'x' || V[i + 1] == 'X'))) return false;
        i += 2;
        while (i < vlen && V[i] == ' ') i++;
        if (i < vlen) return false;
    }
    *out = v;
    return true;
}
/* ---------------- o169: CSS length machinery ----------------
 * Specs pack (unit << 28) | value-in-tenths into an int; -1 = unset.
 * Resolution bases (documented o169 policy):
 *   %   width/min/max-width/margin/padding (all sides): containing
 *       block content WIDTH (CSS 2.1 rule, vertical sides included);
 *       height/min/max-height: containing block height when definite,
 *       else the value behaves as auto / 0 for min / none for max.
 *   em  the element's own computed font-size, except inside font-size
 *       itself where it (and %) means the PARENT's font-size.
 *   rem the root element's computed font-size.
 *   vw  1% of the page viewport width = root content width (cols_w*8).
 *   vh  1% of a fixed 600px reference viewport height (layout does not
 *       know the window height; the UA default window is ~740px tall).
 *   pt  4/3 px (CSS absolute-unit ratio at 96dpi).
 * The font model (o175): font-size is a continuous px value carried
 * in fspx; glyph metrics go through fontm (bitmap backend: Latin 8px,
 * CJK 16px at 16px, nearest-neighbour scaled to the true px size),
 * and each line stores its own fspx (linefs). The legacy 1/2 scale
 * (px >= 22 ? 2 : 1) survives only as a fallback where a px size was
 * never resolved. fspx stays exact so em chains stay honest. */
#define LU_PX 0
#define LU_PC 1
#define LU_EM 2
#define LU_REM 3
#define LU_VW 4
#define LU_VH 5
#define LU_PT 6
#define LU_NUM 7
#define FS_DEFAULT 16
static int g_root_fs = FS_DEFAULT;   /* rem base: root element's fs */
static int g_vp_w = 800;             /* vw base: viewport width in px, set per layout */
static int len_spec(int unit, int tenths) { return (unit << 28) | (tenths & 0x0FFFFFFF); }
/* parse a CSS length token; on success returns true and sets *spec.
   Bare "0" is a valid length; other unitless numbers are not (except
   line-height, handled by its own caller). Negatives rejected. */
static bool parse_len(const char *V, int vlen, int *spec) {
    int i = 0;
    while (i < vlen && V[i] == ' ') i++;
    int whole = 0; bool any = false;
    while (i < vlen && V[i] >= '0' && V[i] <= '9') { whole = whole * 10 + (V[i] - '0'); i++; any = true; }
    int frac = 0;
    if (i < vlen && V[i] == '.') {
        i++;
        if (i < vlen && V[i] >= '0' && V[i] <= '9') { frac = V[i] - '0'; i++; any = true; }
        while (i < vlen && V[i] >= '0' && V[i] <= '9') i++;
    }
    if (!any) return false;
    int t = whole * 10 + frac;
    while (i < vlen && V[i] == ' ') i++;
    int rem = vlen - i;
    if (rem == 0) { if (t != 0) return false; *spec = len_spec(LU_PX, 0); return true; }
    if (rem == 2 && (V[i] == 'p' || V[i] == 'P') && (V[i + 1] == 'x' || V[i + 1] == 'X')) { *spec = len_spec(LU_PX, t); return true; }
    if (rem == 1 && V[i] == '%') { *spec = len_spec(LU_PC, t); return true; }
    if (rem == 2 && (V[i] == 'e' || V[i] == 'E') && (V[i + 1] == 'm' || V[i + 1] == 'M')) { *spec = len_spec(LU_EM, t); return true; }
    if (rem == 3 && (V[i] == 'r' || V[i] == 'R') && (V[i + 1] == 'e' || V[i + 1] == 'E') && (V[i + 2] == 'm' || V[i + 2] == 'M')) { *spec = len_spec(LU_REM, t); return true; }
    if (rem == 2 && (V[i] == 'v' || V[i] == 'V') && (V[i + 1] == 'w' || V[i + 1] == 'W')) { *spec = len_spec(LU_VW, t); return true; }
    if (rem == 2 && (V[i] == 'v' || V[i] == 'V') && (V[i + 1] == 'h' || V[i + 1] == 'H')) { *spec = len_spec(LU_VH, t); return true; }
    if (rem == 2 && (V[i] == 'p' || V[i] == 'P') && (V[i + 1] == 't' || V[i + 1] == 'T')) { *spec = len_spec(LU_PT, t); return true; }
    return false;
}
/* resolve a spec to px. cbw = containing block content width,
   cbh = containing block content height or -1 when indefinite.
   Vertical properties pass vert=1 (only swaps the % base).
   Returns -1 for an unset spec. */
static int len_resolve(int spec, int cbw, int cbh, int fs, bool vert) {
    if (spec < 0) return -1;
    int unit = (spec >> 28) & 7, t = spec & 0x0FFFFFFF;
    switch (unit) {
    case LU_PX: return t / 10;
    case LU_PT: return t * 4 / 30;
    case LU_PC: {
        int base = vert ? cbh : cbw;
        if (base < 0) return -1;
        return (int)((long)t * base / 1000);
    }
    case LU_EM: return t * fs / 10;
    case LU_REM: return t * g_root_fs / 10;
    case LU_VW: return t * g_vp_w / 1000;
    case LU_VH: return t * 600 / 1000;
    }
    return -1;
}

/* o169: margin/padding shorthand: 1-4 length values with CSS
   replication into spec fields [top,right,bottom,left]. 'auto' is
   recorded through the side auto flags (horizontal margins only use
   them; vertical auto computes to 0, as in CSS). A token that does
   not parse leaves its side unset. */
static void parse_box4s(const char *V, int vlen, int *t, int *r, int *b, int *l, short *lauto, short *rauto, bool is_margin) {
    int vals[4]; bool autos[4] = {false, false, false, false}; int nv = 0, i = 0;
    while (i < vlen && nv < 4) {
        while (i < vlen && (V[i] == ' ' || V[i] == '\t')) i++;
        int ts = i;
        while (i < vlen && V[i] != ' ' && V[i] != '\t') i++;
        if (i <= ts) break;
        int sp;
        if (i - ts == 4 && ci_eq(V + ts, "auto", 4)) { vals[nv] = len_spec(LU_PX, 0); autos[nv] = true; nv++; }
        else if (parse_len(V + ts, i - ts, &sp)) vals[nv++] = sp;
        else vals[nv++] = -2;
    }
    if (nv == 0) return;
    int vt = vals[0], vr = nv > 1 ? vals[1] : vals[0], vb = nv > 2 ? vals[2] : vals[0], vl = nv > 3 ? vals[3] : vr;
    bool at = autos[0], ar = nv > 1 ? autos[1] : autos[0], ab = nv > 2 ? autos[2] : autos[0], al = nv > 3 ? autos[3] : ar;
    (void)at; (void)ab;
    if (vt >= 0) *t = vt;
    if (vr >= 0) *r = vr;
    if (vb >= 0) *b = vb;
    if (vl >= 0) *l = vl;
    if (is_margin) {
        if (ar) { *rauto = 1; *r = len_spec(LU_PX, 0); }
        if (al) { *lauto = 1; *l = len_spec(LU_PX, 0); }
    }
}
/* o170: parse a unitless flex factor (grow/shrink) as x100 fixed
   point; -1 when the token is not a plain number. */
static int parse_factor(const char *V, int vlen) {
    int i = 0, whole = 0; bool any = false;
    while (i < vlen && V[i] >= '0' && V[i] <= '9') { whole = whole * 10 + (V[i] - '0'); i++; any = true; }
    int frac = 0, fd = 0;
    if (i < vlen && V[i] == '.') {
        i++;
        while (i < vlen && V[i] >= '0' && V[i] <= '9' && fd < 2) { frac = frac * 10 + (V[i] - '0'); i++; fd++; }
        while (i < vlen && V[i] >= '0' && V[i] <= '9') i++;
    }
    if (!any || i != vlen) return -1;
    if (fd == 1) frac *= 10;
    return whole * 100 + frac;
}
/* o170: the flex shorthand: none | auto | <grow> [<shrink>] [<basis>]
   | <basis>. A lone number means grow n / shrink 1 / basis 0%; a lone
   length means 1 1 <length> (CSS flex shorthand rules). */
static void parse_flex_short(cdelta *T, const char *V, int vlen) {
    if (vlen == 4 && ci_eq(V, "none", 4)) { T->fgrow = 0; T->fshrink = 0; T->fbasis = -1; return; }
    if (vlen == 4 && ci_eq(V, "auto", 4)) { T->fgrow = 100; T->fshrink = 100; T->fbasis = -1; return; }
    int i = 0, ntok = 0, nums[2] = {0, 0}; int basis = -1; bool have_basis = false;
    while (i < vlen && ntok + (have_basis ? 1 : 0) < 3) {
        while (i < vlen && (V[i] == ' ' || V[i] == '\t')) i++;
        int ts = i;
        while (i < vlen && V[i] != ' ' && V[i] != '\t') i++;
        if (i <= ts) break;
        int f = parse_factor(V + ts, i - ts);
        if (f >= 0 && ntok < 2) { nums[ntok++] = f; continue; }
        int sp;
        if (parse_len(V + ts, i - ts, &sp)) { basis = sp; have_basis = true; }
        else if (i - ts == 4 && ci_eq(V + ts, "auto", 4)) { basis = -1; have_basis = true; }
        else break;
    }
    if (ntok >= 1) T->fgrow = nums[0];
    if (ntok >= 2) T->fshrink = nums[1];
    if (ntok == 1 && !have_basis) { T->fshrink = 100; T->fbasis = len_spec(LU_PC, 0); }
    else if (have_basis) T->fbasis = basis;
    if (ntok == 0 && have_basis) { T->fgrow = 100; T->fshrink = 100; }
}
/* o168: declarations with !important go to a second delta so the
   cascade can apply them in the right layer. Geometry properties are
   real px now (was: margins quantized to blank lines, padding-left /
   margin-left collapsed into an indent in columns). */
static bool parse_off_len(const char *V, int vlen, int *spec);   /* o171: defined with the box machinery */

/* ---------------- o172: var() + deferred declarations ----------------
 * Declarations whose value contains var() cannot be typed at
 * stylesheet parse time (their meaning depends on the element), so
 * parse_decls diverts them into pd_raw / pd_rawi text buffers while
 * css_parse_block runs (pd_raw_mode); the rule stores the text and
 * the cascade re-parses it per element with pd_expand set, which
 * substitutes var() against the element's custom-property
 * environment (g_vchain). Custom properties themselves are collected
 * into pd_cust as raw text and resolved at use time. */
static char pd_cust[SEL_MAXVAR][16];
static char pd_custv[SEL_MAXVAR][64];
static int pd_ncust;
static bool pd_raw_mode;
static char pd_raw[640];  static int pd_rawn;
static char pd_rawi[320]; static int pd_rawin;
static bool pd_expand;

static void pd_put(char *buf, int *pn, int cap, const char *s, int n) {
    for (int i = 0; i < n && *pn < cap - 1; i++) buf[(*pn)++] = s[i];
    buf[*pn] = 0;
}
static bool txt_has_var(const char *v, int n) {
    for (int i = 0; i + 3 < n; i++)
        if ((v[i] == 'v' || v[i] == 'V') && (v[i + 1] == 'a' || v[i + 1] == 'A') &&
            (v[i + 2] == 'r' || v[i + 2] == 'R') && v[i + 3] == '(') return true;
    return false;
}
/* find a custom property by name in one ctx store; returns index or -1 */
static int cust_find(char names[][16], int n, const char *name, int nl) {
    for (int i = 0; i < n; i++)
        if ((int)slen(names[i]) == nl && ci_eq(names[i], name, nl)) return i;
    return -1;
}
static void cust_set(char names[][16], char vals[][64], short *np, const char *name, int nl, const char *val, int vl) {
    if (nl > 15) nl = 15;
    if (vl > 63) vl = 63;
    int i = cust_find(names, *np, name, nl);
    if (i < 0) {
        if (*np >= SEL_MAXVAR) return;
        i = (*np)++;
    }
    for (int k = 0; k < nl; k++) names[i][k] = name[k];
    names[i][nl] = 0;
    for (int k = 0; k < vl; k++) vals[i][k] = val[k];
    vals[i][vl] = 0;
}
/* harvest "--name: value" pairs from a declaration text (inline
   styles) into a ctx store. Values keep any var() for use-time
   expansion. */
static void cust_scan(const char *s, int n, char names[][16], char vals[][64], short *np) {
    int i = 0;
    while (i + 1 < n) {
        if (s[i] == '-' && s[i + 1] == '-') {
            int ps = i; i += 2;
            while (i < n && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') ||
                             (s[i] >= '0' && s[i] <= '9') || s[i] == '-' || s[i] == '_')) i++;
            int nl = i - ps;
            int j = i;
            while (j < n && s[j] == ' ') j++;
            if (j < n && s[j] == ':' && nl >= 3) {
                j++;
                while (j < n && s[j] == ' ') j++;
                int vs = j;
                while (j < n && s[j] != ';') j++;
                int vl = j - vs;
                while (vl > 0 && s[vs + vl - 1] == ' ') vl--;
                cust_set(names, vals, np, s + ps, nl, s + vs, vl);
                i = j;
                continue;
            }
            continue;
        }
        i++;
    }
}
/* resolve one custom property for the element at chain depth-1:
   nearest definition wins (inline store before rule store per level) */
static const char *var_lookup(const char *name, int nl) {
    if (!g_vchain) return 0;
    for (int j = g_vdepth - 1; j >= 0; j--) {
        cctx_t *c = &g_vchain[j];
        int i = cust_find(c->icust, c->nicust, name, nl);
        if (i >= 0) return c->icustv[i];
        i = cust_find(c->cust, c->ncust, name, nl);
        if (i >= 0) return c->custv[i];
    }
    return 0;
}
static bool var_expand_rec(const char *v, int n, char *out, int cap, char stack[][16], int depth);
/* expand the var() starting at v[0..] (v points at the 'v'); writes
   the replacement into out, returns chars consumed from v or -1 */
static int var_one(const char *v, int n, char *out, int cap, char stack[][16], int depth) {
    /* v[0..3] == "var(" ; find the matching close paren */
    int i = 4, d = 1;
    while (i < n && d > 0) {
        if (v[i] == '(') d++;
        else if (v[i] == ')') d--;
        i++;
    }
    if (d != 0) return -1;
    int inner = i - 5;             /* length between "var(" and ")" */
    const char *in = v + 4;
    /* first top-level comma splits name / fallback */
    int comma = -1; d = 0;
    for (int k = 0; k < inner; k++) {
        if (in[k] == '(') d++;
        else if (in[k] == ')') d--;
        else if (in[k] == ',' && d == 0) { comma = k; break; }
    }
    int nl = comma >= 0 ? comma : inner;
    while (nl > 0 && in[nl - 1] == ' ') nl--;
    int ns = 0;
    while (ns < nl && in[ns] == ' ') ns++;
    if (nl - ns < 3 || in[ns] != '-' || in[ns + 1] != '-') return -1;
    /* cycle guard: the same name already expanding above us */
    for (int k = 0; k < depth; k++)
        if ((int)slen(stack[k]) == nl - ns && ci_eq(stack[k], in + ns, nl - ns)) { var_cyc_n++; return -1; }
    const char *val = var_lookup(in + ns, nl - ns);
    if (val) {
        if (depth >= 8) { var_cyc_n++; return -1; }
        int cl = nl - ns < 15 ? nl - ns : 15;
        for (int k = 0; k < cl; k++) stack[depth][k] = in[ns + k];
        stack[depth][cl] = 0;
        if (!var_expand_rec(val, slen(val), out, cap, stack, depth + 1)) return -1;
        var_used_n++;
        return i;
    }
    if (comma >= 0) {   /* fallback, itself expandable */
        const char *fb = in + comma + 1;
        int fl = inner - comma - 1;
        while (fl > 0 && fb[0] == ' ') { fb++; fl--; }
        while (fl > 0 && fb[fl - 1] == ' ') fl--;
        if (!var_expand_rec(fb, fl, out, cap, stack, depth)) return -1;
        var_fb_n++;
        return i;
    }
    return -1;   /* undefined and no fallback: declaration is invalid */
}
static bool var_expand_rec(const char *v, int n, char *out, int cap, char stack[][16], int depth) {
    int o = 0;
    for (int i = 0; i < n;) {
        if (i + 3 < n && (v[i] == 'v' || v[i] == 'V') && (v[i + 1] == 'a' || v[i + 1] == 'A') &&
            (v[i + 2] == 'r' || v[i + 2] == 'R') && v[i + 3] == '(') {
            char tmp[512];
            int used = var_one(v + i, n - i, tmp, 512, stack, depth);
            if (used < 0) return false;
            int tl = slen(tmp);
            if (o + tl >= cap) return false;
            for (int k = 0; k < tl; k++) out[o++] = tmp[k];
            i += used;
        } else {
            if (o >= cap - 1) return false;
            out[o++] = v[i++];
        }
    }
    out[o] = 0;
    return true;
}
static bool var_expand(const char *v, int n, char *out, int cap) {
    char stack[8][16];
    return var_expand_rec(v, n, out, cap, stack, 0);
}
/* ---------------- o173: grid track / placement parsing ------------
 * Track tokens: a length spec (px/%/em/...), auto (-1), Nfr (packed
 * with unit LU_FR=8, tenths = weight x10 -- only the grid machinery
 * reads these specs, len_resolve never sees them), repeat(N, list)
 * expanded in place, minmax(a, b) approximated by b when b is a
 * plain length or fr, else auto (counted). */
#define LU_FR 8
static int gd_track_tok(const char *V, int vlen, int *spec) {
    if (vlen == 4 && ci_eq(V, "auto", 4)) { *spec = -1; return 1; }
    if (vlen >= 3 && (V[vlen - 2] == 'f' || V[vlen - 2] == 'F') && (V[vlen - 1] == 'r' || V[vlen - 1] == 'R')) {
        int f = parse_factor(V, vlen - 2);
        if (f >= 0) { *spec = len_spec(LU_FR, f / 10); return 1; }
        return 0;
    }
    int sp;
    if (parse_len(V, vlen, &sp)) { *spec = sp; return 1; }
    return 0;
}
static int gd_parse_tracks(const char *V, int vlen, int *out, int cap, int *o_part) {
    int n = 0, i = 0;
    while (i < vlen) {
        while (i < vlen && (V[i] == ' ' || V[i] == '\t')) i++;
        if (i >= vlen) break;
        int ts = i, d = 0;
        while (i < vlen) {
            char c = V[i];
            if (c == '(') d++;
            else if (c == ')') d--;
            if (d == 0 && (c == ' ' || c == '\t')) break;
            i++;
        }
        int tl = i - ts;
        if (tl <= 0) break;
        if (tl > 7 && ci_n_eq(V + ts, "repeat(")) {
            int j = ts + 7, cnt = 0; bool any = false;
            while (j < ts + tl && V[j] >= '0' && V[j] <= '9') { cnt = cnt * 10 + (V[j] - '0'); j++; any = true; }
            while (j < ts + tl && (V[j] == ' ' || V[j] == ',')) j++;
            int le = ts + tl - 1;
            if (!any || cnt < 1 || cnt > 32 || le <= j) { (*o_part)++; continue; }
            int sub[8]; int nsub = gd_parse_tracks(V + j, le - j, sub, 8, o_part);
            if (nsub <= 0) { (*o_part)++; continue; }
            for (int r = 0; r < cnt; r++)
                for (int k = 0; k < nsub; k++) { if (n < cap) out[n++] = sub[k]; else (*o_part)++; }
            continue;
        }
        if (tl > 7 && ci_n_eq(V + ts, "minmax(")) {
            int comma = -1, dd = 0;
            for (int k = ts; k < ts + tl; k++) { if (V[k] == '(') dd++; else if (V[k] == ')') dd--; else if (V[k] == ',' && dd == 1) { comma = k; break; } }
            int sp;
            if (comma > 0 && gd_track_tok(V + comma + 1, ts + tl - 1 - (comma + 1), &sp)) { if (n < cap) out[n++] = sp; else (*o_part)++; }
            else { if (n < cap) out[n++] = -1; else (*o_part)++; }
            (*o_part)++;
            continue;
        }
        int sp;
        if (gd_track_tok(V + ts, tl, &sp)) { if (n < cap) out[n++] = sp; else (*o_part)++; }
        else (*o_part)++;
    }
    return n;
}
/* one side of a grid-column / grid-row value:
   auto -> -1, line N -> N, span N -> -N */
static int gd_place_side(const char *V, int vlen) {
    int i = 0;
    while (i < vlen && V[i] == ' ') i++;
    int e = vlen;
    while (e > i && V[e - 1] == ' ') e--;
    if (e - i == 4 && ci_eq(V + i, "auto", 4)) return -1;
    if (e - i > 5 && ci_n_eq(V + i, "span ")) {
        int v = atoi_s(V + i + 5, e - i - 5);
        return v >= 1 ? -v : -1;
    }
    int v = atoi_s(V + i, e - i);
    return v >= 1 ? v : -1;
}
static void gd_parse_place(const char *V, int vlen, int *os, int *oe) {
    int slash = -1;
    for (int k = 0; k < vlen; k++) if (V[k] == '/') { slash = k; break; }
    if (slash < 0) {
        int s = gd_place_side(V, vlen);
        if (s <= -2) { *os = -1; *oe = s; }   /* lone "span N": auto start */
        else { *os = s; *oe = -1; }
        return;
    }
    *os = gd_place_side(V, slash);
    *oe = gd_place_side(V + slash + 1, vlen - slash - 1);
}
static void parse_decls(const char *s, int n, cdelta *d, cdelta *dimp) {
    if (pd_raw_mode) { pd_ncust = 0; pd_rawn = 0; pd_rawin = 0; pd_raw[0] = 0; pd_rawi[0] = 0; }
    int i = 0;
    while (i < n) {
        while (i < n && (s[i] == ' ' || s[i] == ';' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) i++;
        int ps = i;
        while (i < n && s[i] != ':' && s[i] != ';') i++;
        if (i >= n || s[i] != ':') { while (i < n && s[i] != ';') i++; continue; }
        int plen = i - ps; i++;
        while (i < n && s[i] == ' ') i++;
        int vs = i;
        while (i < n && s[i] != ';') i++;
        int vlen = i - vs;
        while (vlen > 0 && s[vs + vlen - 1] == ' ') vlen--;
        const char *P = s + ps, *V = s + vs;
        cdelta *T = d;
        if (vlen >= 10 && ci_eq(V + vlen - 10, "!important", 10)) {
            T = dimp; vlen -= 10;
            while (vlen > 0 && V[vlen - 1] == ' ') vlen--;
        }
        /* o172: custom property definition: keep name (case-sensitive)
           and raw value for use-time expansion */
        if (plen >= 3 && P[0] == '-' && P[1] == '-') {
            if (pd_ncust < SEL_MAXVAR) {
                int nl2 = plen < 15 ? plen : 15;
                for (int k = 0; k < nl2; k++) pd_cust[pd_ncust][k] = P[k];
                pd_cust[pd_ncust][nl2] = 0;
                int vl2 = vlen < 63 ? vlen : 63;
                for (int k = 0; k < vl2; k++) pd_custv[pd_ncust][k] = V[k];
                pd_custv[pd_ncust][vl2] = 0;
                pd_ncust++;
            }
            continue;
        }
        /* o172: var() in a value: divert to the rule's raw store at
           stylesheet parse time; expand against the element when the
           cascade re-parses with pd_expand; without an environment
           the declaration is invalid (counted, never faked) */
        if (txt_has_var(V, vlen)) {
            if (pd_raw_mode) {
                if (T == dimp) { pd_put(pd_rawi, &pd_rawin, 320, P, plen); pd_put(pd_rawi, &pd_rawin, 320, ":", 1); pd_put(pd_rawi, &pd_rawin, 320, V, vlen); pd_put(pd_rawi, &pd_rawin, 320, ";", 1); }
                else { pd_put(pd_raw, &pd_rawn, 640, P, plen); pd_put(pd_raw, &pd_rawn, 640, ":", 1); pd_put(pd_raw, &pd_rawn, 640, V, vlen); pd_put(pd_raw, &pd_rawn, 640, ";", 1); }
                continue;
            }
            if (pd_expand) {
                static char expbuf[512];
                if (!var_expand(V, vlen, expbuf, 512)) { var_bad_n++; continue; }
                V = expbuf; vlen = slen(expbuf);
            } else { var_bad_n++; continue; }
        }
        if (ci_eq(P, "color", plen) && plen == 5) { u32 c = parse_color(V, vlen); if (c != 0xFFFFFFFFu) T->fg = c; }
        else if ((ci_eq(P, "background-color", plen) && plen == 16) || (ci_eq(P, "background", plen) && plen == 10)) {
            u32 c = parse_color(V, vlen);
            if (c == 0xFFFFFFFFu) {   /* background shorthand: find a color token */
                int j = 0;
                while (j < vlen) {
                    while (j < vlen && V[j] == ' ') j++;
                    int ts = j;
                    while (j < vlen && V[j] != ' ') j++;
                    c = parse_color(V + ts, j - ts);
                    if (c != 0xFFFFFFFFu) break;
                }
            }
            if (c != 0xFFFFFFFFu) T->bg = c;
        }
        else if (ci_eq(P, "font-weight", plen) && plen == 11) {
            /* o178: store the numeric weight; bold stays the
               render flag (the bold LEVEL is derived from weight
               in style_resolve/draw). bolder/lighter fold to
               700/400 (no numeric parent weight is tracked for
               relative keywords). */
            if (ci_n_eq(V, "bold") || ci_n_eq(V, "bolder")) { T->bold = 1; T->weight = 700; }
            else if (ci_n_eq(V, "normal") || ci_n_eq(V, "lighter")) { T->bold = 0; T->weight = 400; }
            else { int w = atoi_s(V, vlen); if (w >= 1) { if (w < 100) w = 100; if (w > 900) w = 900; T->weight = (short)((w + 50) / 100 * 100); T->bold = (T->weight >= 600) ? 1 : 0; } }
        }
        else if (ci_eq(P, "font-style", plen) && plen == 10) {
            /* o178: 0 unset, 1 normal, 2 italic, 3 oblique */
            if (ci_n_eq(V, "italic")) T->style = 2;
            else if (ci_n_eq(V, "oblique")) T->style = 3;
            else if (ci_n_eq(V, "normal")) T->style = 1;
        }
        else if (ci_eq(P, "font-size", plen) && plen == 9) {
            /* o169: keep the length spec (em/% resolve against the
               parent at style_resolve); keywords map to px sizes.
               The legacy scale is set as a fallback for elements whose
               fs is never resolved (none in the layout path). */
            static const char *FKW[] = {"xx-small", "x-small", "small", "medium", "large", "x-large", "xx-large", 0};
            static const short FKV[] = {9, 10, 13, 16, 19, 24, 32};
            bool kw = false;
            for (int k = 0; FKW[k]; k++) if (ci_n_eq(V, FKW[k]) && slen(FKW[k]) == vlen) { T->fs_l = len_spec(LU_PX, FKV[k] * 10); T->scale = FKV[k] >= 22 ? 2 : 1; kw = true; break; }
            if (!kw) { int sp; if (parse_len(V, vlen, &sp)) { T->fs_l = sp; int t = sp & 0x0FFFFFFF; if ((sp >> 28) == LU_PX) T->scale = t >= 220 ? 2 : 1; } }
        }
        else if (ci_eq(P, "font-family", plen) && plen == 11) {
            /* o178: scan the comma-separated list left to right;
               the first GENERIC family wins ("Georgia, serif" is
               serif, not "other-named"); an all-named list leaves
               fam = 6 (renders as sans). o179: also record the
               first NAMED token (a @font-face family) as famname;
               the generic code stays the fallback when the named
               face is missing or lacks a glyph. */
            int j = 0, fam = 0, any = 0;
            char fname[48]; fname[0] = 0;
            while (j < vlen && !fam) {
                while (j < vlen && (V[j] == ' ' || V[j] == ',' || V[j] == '"' || V[j] == '\'')) j++;
                int ts = j;
                while (j < vlen && V[j] != ',' && V[j] != ' ' && V[j] != '"' && V[j] != '\'') j++;
                int tl = j - ts;
                if (tl <= 0) continue;
                any = 1;
                if (tl == 5 && ci_eq(V + ts, "serif", 5)) fam = 1;
                else if (tl == 10 && ci_eq(V + ts, "sans-serif", 10)) fam = 2;
                else if (tl == 9 && ci_eq(V + ts, "monospace", 9)) fam = 3;
                else if (tl == 7 && ci_eq(V + ts, "cursive", 7)) fam = 4;
                else if (tl == 7 && ci_eq(V + ts, "fantasy", 7)) fam = 5;
                else if (!fname[0] && tl < 48) { int q; for (q = 0; q < tl; q++) fname[q] = V[ts + q]; fname[tl] = 0; }
            }
            if (fam) T->fam = (short)fam;
            else if (any) T->fam = 6;
            T->famname_set = true;
            if (fname[0]) scopy(T->famname, fname, 48); else T->famname[0] = 0;
        }
        else if (ci_eq(P, "text-align", plen) && plen == 10) {
            if (ci_n_eq(V, "center")) T->align = 1;
            else if (ci_n_eq(V, "right")) T->align = 2;
            else T->align = 0;
        }
        else if (ci_eq(P, "display", plen) && plen == 7) {
            /* o168: the value is recognized and recorded; flex/grid are
               rendered as block this step and counted as degraded. */
            if (ci_n_eq(V, "none")) { T->disp = 5; T->hide = 1; }
            else if (ci_n_eq(V, "table")) { T->disp = 7; T->hide = 0; }
            else if (ci_n_eq(V, "table-row")) { T->disp = 8; T->hide = 0; }
            else if (ci_n_eq(V, "table-cell")) { T->disp = 9; T->hide = 0; }
            else if (ci_n_eq(V, "inline-block")) { T->disp = 2; T->hide = 0; }
            else if (ci_n_eq(V, "inline-flex")) { T->disp = 3; T->hide = 0; }
            else if (ci_n_eq(V, "inline-grid")) { T->disp = 4; T->hide = 0; }
            else if (ci_n_eq(V, "block")) { T->disp = 0; T->hide = 0; }
            else if (ci_n_eq(V, "inline")) { T->disp = 1; T->hide = 0; }
            else if (ci_n_eq(V, "flex")) { T->disp = 3; T->hide = 0; }
            else if (ci_n_eq(V, "grid")) { T->disp = 4; T->hide = 0; }
            else { T->disp = 6; T->hide = 0; }
        }
        else if (ci_eq(P, "width", plen) && plen == 5) { int sp; if (parse_len(V, vlen, &sp)) T->w_l = sp; else if (vlen == 4 && ci_eq(V, "auto", 4)) T->w_l = -2; }
        else if (ci_eq(P, "height", plen) && plen == 6) { int sp; if (parse_len(V, vlen, &sp)) T->h_l = sp; else if (vlen == 4 && ci_eq(V, "auto", 4)) T->h_l = -2; }
        else if (ci_eq(P, "min-width", plen) && plen == 9) { int sp; if (parse_len(V, vlen, &sp)) T->minw = sp; }
        else if (ci_eq(P, "max-width", plen) && plen == 9) { int sp; if (parse_len(V, vlen, &sp)) T->maxw = sp; }
        else if (ci_eq(P, "min-height", plen) && plen == 10) { int sp; if (parse_len(V, vlen, &sp)) T->minh = sp; }
        else if (ci_eq(P, "max-height", plen) && plen == 10) { int sp; if (parse_len(V, vlen, &sp)) T->maxh = sp; }
        else if (ci_eq(P, "margin-top", plen) && plen == 10) { int sp; if (parse_len(V, vlen, &sp)) T->mart_l = sp; }
        else if (ci_eq(P, "margin-bottom", plen) && plen == 13) { int sp; if (parse_len(V, vlen, &sp)) T->marb_l = sp; }
        else if (ci_eq(P, "margin-left", plen) && plen == 11) { if (vlen == 4 && ci_eq(V, "auto", 4)) { T->mlauto = 1; T->marl_l = len_spec(LU_PX, 0); } else { int sp; if (parse_len(V, vlen, &sp)) { T->marl_l = sp; T->mlauto = 0; } } }
        else if (ci_eq(P, "margin-right", plen) && plen == 12) { if (vlen == 4 && ci_eq(V, "auto", 4)) { T->mrauto = 1; T->marr_l = len_spec(LU_PX, 0); } else { int sp; if (parse_len(V, vlen, &sp)) { T->marr_l = sp; T->mrauto = 0; } } }
        else if (ci_eq(P, "margin", plen) && plen == 6) parse_box4s(V, vlen, &T->mart_l, &T->marr_l, &T->marb_l, &T->marl_l, &T->mlauto, &T->mrauto, true);
        else if (ci_eq(P, "padding-top", plen) && plen == 11) { int sp; if (parse_len(V, vlen, &sp)) T->padt_l = sp; }
        else if (ci_eq(P, "padding-bottom", plen) && plen == 14) { int sp; if (parse_len(V, vlen, &sp)) T->padb_l = sp; }
        else if (ci_eq(P, "padding-left", plen) && plen == 12) { int sp; if (parse_len(V, vlen, &sp)) T->padl_l = sp; }
        else if (ci_eq(P, "padding-right", plen) && plen == 13) { int sp; if (parse_len(V, vlen, &sp)) T->padr_l = sp; }
        else if (ci_eq(P, "padding", plen) && plen == 7) { short du1 = -1, du2 = -1; parse_box4s(V, vlen, &T->padt_l, &T->padr_l, &T->padb_l, &T->padl_l, &du1, &du2, false); }
        else if (ci_eq(P, "border", plen) && plen == 6) {
            int j = 0;
            while (j < vlen) {
                while (j < vlen && (V[j] == ' ' || V[j] == '\t')) j++;
                int ts = j;
                while (j < vlen && V[j] != ' ' && V[j] != '\t') j++;
                if (j <= ts) break;
                int tl2 = j - ts, v;
                if (px_val(V + ts, tl2, &v)) T->bw = (short)v;
                else if (tl2 == 4 && ci_eq(V + ts, "none", 4)) { T->bstyle = 0; T->bw = 0; }
                else if (tl2 == 5 && ci_eq(V + ts, "solid", 5)) T->bstyle = 1;
                else if ((tl2 == 6 && ci_eq(V + ts, "dashed", 6)) || (tl2 == 6 && ci_eq(V + ts, "dotted", 6))) T->bstyle = 1;
                else { u32 c = parse_color(V + ts, tl2); if (c != 0xFFFFFFFFu) T->bc = c; }
            }
        }
        else if (ci_eq(P, "border-width", plen) && plen == 12) { int v; if (px_val(V, vlen, &v)) T->bw = (short)v; }
        else if (ci_eq(P, "border-color", plen) && plen == 12) { u32 c = parse_color(V, vlen); if (c != 0xFFFFFFFFu) T->bc = c; }
        else if (ci_eq(P, "border-style", plen) && plen == 12) {
            if (ci_n_eq(V, "none")) T->bstyle = 0;
            else if (ci_n_eq(V, "solid") || ci_n_eq(V, "dashed") || ci_n_eq(V, "dotted")) T->bstyle = 1;
        }
        else if (ci_eq(P, "line-height", plen) && plen == 11) {
            /* o169: a length, or a unitless multiplier of font-size */
            int sp;
            if (parse_len(V, vlen, &sp)) T->lh_l = sp;
            else {
                int i2 = 0, whole = 0; bool any2 = false;
                while (i2 < vlen && V[i2] >= '0' && V[i2] <= '9') { whole = whole * 10 + (V[i2] - '0'); i2++; any2 = true; }
                int fr = 0;
                if (i2 < vlen && V[i2] == '.') { i2++; if (i2 < vlen && V[i2] >= '0' && V[i2] <= '9') { fr = V[i2] - '0'; i2++; } while (i2 < vlen && V[i2] >= '0' && V[i2] <= '9') i2++; }
                if (any2 && i2 >= vlen) T->lh_l = len_spec(LU_NUM, whole * 10 + fr);
            }
        }
        else if (ci_eq(P, "flex-direction", plen) && plen == 14) {
            if (ci_n_eq(V, "row-reverse")) T->fdir = 1;
            else if (ci_n_eq(V, "column-reverse")) T->fdir = 3;
            else if (ci_n_eq(V, "column")) T->fdir = 2;
            else T->fdir = 0;
        }
        else if (ci_eq(P, "flex-wrap", plen) && plen == 9) {
            if (ci_n_eq(V, "wrap")) T->fwrap = 1;
            else T->fwrap = 0;   /* nowrap and wrap-reverse both land here; wrap-reverse is honored as wrap nowhere -- counted at layout */
        }
        else if (ci_eq(P, "justify-content", plen) && plen == 15) {
            if (ci_n_eq(V, "center")) T->fjust = 1;
            else if (ci_n_eq(V, "flex-end") || ci_n_eq(V, "end")) T->fjust = 2;
            else if (ci_n_eq(V, "space-between")) T->fjust = 3;
            else if (ci_n_eq(V, "space-around")) T->fjust = 4;
            else if (ci_n_eq(V, "space-evenly")) T->fjust = 5;
            else T->fjust = 0;
        }
        else if ((ci_eq(P, "align-items", plen) && plen == 11) || (ci_eq(P, "align-self", plen) && plen == 10)) {
            short *dst = (plen == 11) ? &T->falign : &T->fself;
            if (ci_n_eq(V, "stretch")) *dst = 0;
            else if (ci_n_eq(V, "center")) *dst = 2;
            else if (ci_n_eq(V, "flex-end") || ci_n_eq(V, "end")) *dst = 3;
            else if (ci_n_eq(V, "baseline")) *dst = 4;
            else *dst = 1;   /* flex-start / start / auto (self) / others */
        }
        else if (ci_eq(P, "flex-grow", plen) && plen == 9) { int f = parse_factor(V, vlen); if (f >= 0) T->fgrow = f; }
        else if (ci_eq(P, "flex-shrink", plen) && plen == 11) { int f = parse_factor(V, vlen); if (f >= 0) T->fshrink = f; }
        else if (ci_eq(P, "flex-basis", plen) && plen == 10) {
            if (vlen == 4 && ci_eq(V, "auto", 4)) T->fbasis = -1;
            else { int sp; if (parse_len(V, vlen, &sp)) T->fbasis = sp; }
        }
        else if (ci_eq(P, "flex", plen) && plen == 4) parse_flex_short(T, V, vlen);
        else if (ci_eq(P, "gap", plen) && plen == 3) {
            int sp, i2 = 0;
            while (i2 < vlen && (V[i2] == ' ' || V[i2] == '\t')) i2++;
            int ts = i2;
            while (i2 < vlen && V[i2] != ' ' && V[i2] != '\t') i2++;
            if (parse_len(V + ts, i2 - ts, &sp)) {
                T->gapr_l = sp; T->gapc_l = sp;
                while (i2 < vlen && (V[i2] == ' ' || V[i2] == '\t')) i2++;
                int ts2 = i2;
                while (i2 < vlen && V[i2] != ' ' && V[i2] != '\t') i2++;
                if (i2 > ts2 && parse_len(V + ts2, i2 - ts2, &sp)) T->gapc_l = sp;
            }
        }
        else if (ci_eq(P, "row-gap", plen) && plen == 7) { int sp; if (parse_len(V, vlen, &sp)) T->gapr_l = sp; }
        else if (ci_eq(P, "column-gap", plen) && plen == 10) { int sp; if (parse_len(V, vlen, &sp)) T->gapc_l = sp; }
        /* o171: positioning / stacking / overflow */
        else if (ci_eq(P, "position", plen) && plen == 8) {
            if (ci_n_eq(V, "relative")) T->pos = 1;
            else if (ci_n_eq(V, "absolute")) T->pos = 2;
            else if (ci_n_eq(V, "fixed")) T->pos = 3;
            else if (ci_n_eq(V, "sticky")) T->pos = 4;
            else if (ci_n_eq(V, "static")) T->pos = 0;
        }
        else if (ci_eq(P, "top", plen) && plen == 3) { int sp; if (vlen == 4 && ci_eq(V, "auto", 4)) T->off_t = -2; else if (parse_off_len(V, vlen, &sp)) T->off_t = sp; }
        else if (ci_eq(P, "right", plen) && plen == 5) { int sp; if (vlen == 4 && ci_eq(V, "auto", 4)) T->off_r = -2; else if (parse_off_len(V, vlen, &sp)) T->off_r = sp; }
        else if (ci_eq(P, "bottom", plen) && plen == 6) { int sp; if (vlen == 4 && ci_eq(V, "auto", 4)) T->off_b = -2; else if (parse_off_len(V, vlen, &sp)) T->off_b = sp; }
        else if (ci_eq(P, "left", plen) && plen == 4) { int sp; if (vlen == 4 && ci_eq(V, "auto", 4)) T->off_l = -2; else if (parse_off_len(V, vlen, &sp)) T->off_l = sp; }
        else if (ci_eq(P, "z-index", plen) && plen == 7) {
            if (!(vlen == 4 && ci_eq(V, "auto", 4))) {
                int i2 = 0, v = 0; bool neg2 = false, any2 = false;
                if (i2 < vlen && V[i2] == '-') { neg2 = true; i2++; }
                while (i2 < vlen && V[i2] >= '0' && V[i2] <= '9') { v = v * 10 + (V[i2] - '0'); i2++; any2 = true; }
                if (any2 && i2 >= vlen) { T->zidx = neg2 ? -v : v; T->zset = true; }
            }
        }
        else if (ci_eq(P, "overflow", plen) && plen == 8) {
            if (ci_n_eq(V, "hidden")) T->ovf = 1;
            else if (ci_n_eq(V, "scroll")) T->ovf = 2;
            else if (ci_n_eq(V, "auto")) T->ovf = 3;
            else if (ci_n_eq(V, "visible")) T->ovf = 0;
        }
        else if ((ci_eq(P, "overflow-x", plen) && plen == 10) || (ci_eq(P, "overflow-y", plen) && plen == 10)) {
            /* both axes share one field (both must clip for the box to
               clip; a visible axis with a hidden sibling is honored as
               hidden -- documented simplification) */
            if (ci_n_eq(V, "hidden")) T->ovf = 1;
            else if (ci_n_eq(V, "scroll")) T->ovf = 2;
            else if (ci_n_eq(V, "auto")) T->ovf = 3;
            else if (ci_n_eq(V, "visible") && T->ovf < 0) T->ovf = 0;
        }
        /* o173: grid templates + placement */
        else if (ci_eq(P, "grid-template-columns", plen) && plen == 21) { int part = 0; int tmp[16]; int nn = gd_parse_tracks(V, vlen, tmp, 16, &part); if (part) gd_tpl_part += part; int cp = nn < 12 ? nn : 12; for (int k = 0; k < cp; k++) T->gtc[k] = tmp[k]; T->ngtc = (short)cp; if (nn > 12) gd_tpl_part += nn - 12; }
        else if (ci_eq(P, "grid-template-rows", plen) && plen == 18) { int part = 0; int tmp[16]; int nn = gd_parse_tracks(V, vlen, tmp, 16, &part); if (part) gd_tpl_part += part; int cp = nn < 8 ? nn : 8; for (int k = 0; k < cp; k++) T->gtr[k] = tmp[k]; T->ngtr = (short)cp; if (nn > 8) gd_tpl_part += nn - 8; }
        else if (ci_eq(P, "grid-column", plen) && plen == 11) gd_parse_place(V, vlen, &T->gcol_s, &T->gcol_e);
        else if (ci_eq(P, "grid-row", plen) && plen == 8) gd_parse_place(V, vlen, &T->grow_s, &T->grow_e);
        else if (ci_eq(P, "grid-column-start", plen) && plen == 17) T->gcol_s = gd_place_side(V, vlen);
        else if (ci_eq(P, "grid-column-end", plen) && plen == 15) T->gcol_e = gd_place_side(V, vlen);
        else if (ci_eq(P, "grid-row-start", plen) && plen == 14) T->grow_s = gd_place_side(V, vlen);
        else if (ci_eq(P, "grid-row-end", plen) && plen == 12) T->grow_e = gd_place_side(V, vlen);
        else if (ci_eq(P, "grid-gap", plen) && plen == 8) {
            int sp, i2 = 0;
            while (i2 < vlen && (V[i2] == ' ' || V[i2] == '\t')) i2++;
            int ts = i2;
            while (i2 < vlen && V[i2] != ' ' && V[i2] != '\t') i2++;
            if (parse_len(V + ts, i2 - ts, &sp)) {
                T->gapr_l = sp; T->gapc_l = sp;
                while (i2 < vlen && (V[i2] == ' ' || V[i2] == '\t')) i2++;
                int ts2 = i2;
                while (i2 < vlen && V[i2] != ' ' && V[i2] != '\t') i2++;
                if (i2 > ts2 && parse_len(V + ts2, i2 - ts2, &sp)) T->gapc_l = sp;
            }
        }
        else if (ci_eq(P, "justify-items", plen) && plen == 13) {
            if (ci_n_eq(V, "start")) T->jitems = 1;
            else if (ci_n_eq(V, "center")) T->jitems = 2;
            else if (ci_n_eq(V, "end")) T->jitems = 3;
            else if (ci_n_eq(V, "stretch")) T->jitems = 0;
        }
        /* o173: float / clear */
        else if (ci_eq(P, "float", plen) && plen == 5) {
            if (ci_n_eq(V, "left")) T->flt = 1;
            else if (ci_n_eq(V, "right")) T->flt = 2;
            else if (ci_n_eq(V, "none")) T->flt = 0;
        }
        else if (ci_eq(P, "clear", plen) && plen == 5) {
            if (ci_n_eq(V, "left")) T->clr = 1;
            else if (ci_n_eq(V, "right")) T->clr = 2;
            else if (ci_n_eq(V, "both")) T->clr = 3;
            else if (ci_n_eq(V, "none")) T->clr = 0;
        }
        /* o173: text items */
        else if (ci_eq(P, "white-space", plen) && plen == 11) {
            if (ci_n_eq(V, "nowrap")) T->wsp = 1;
            else if (ci_n_eq(V, "pre-wrap")) T->wsp = 3;
            else if (ci_n_eq(V, "pre-line")) T->wsp = 4;
            else if (ci_n_eq(V, "pre")) T->wsp = 2;
            else if (ci_n_eq(V, "normal")) T->wsp = 0;
        }
        else if (ci_eq(P, "text-overflow", plen) && plen == 13) {
            if (ci_n_eq(V, "ellipsis")) T->tov = 1;
            else if (ci_n_eq(V, "clip")) T->tov = 0;
        }
        else if (ci_eq(P, "word-break", plen) && plen == 10) {
            if (ci_n_eq(V, "break-all")) T->wbrk = 1;
            else if (ci_n_eq(V, "break-word")) T->wbrk = 2;
            else if (ci_n_eq(V, "normal")) T->wbrk = 0;
        }
        else if (ci_eq(P, "overflow-wrap", plen) && plen == 13) {
            if (ci_n_eq(V, "break-word")) T->wbrk = 2;
            else if (ci_n_eq(V, "normal")) T->wbrk = 0;
        }
        else if (ci_eq(P, "text-indent", plen) && plen == 11) { int sp; if (parse_len(V, vlen, &sp)) T->tind_l = sp; }
        else if (ci_eq(P, "letter-spacing", plen) && plen == 14) {
            if (vlen == 6 && ci_eq(V, "normal", 6)) T->lsp_l = -2;
            else { int sp; if (parse_len(V, vlen, &sp)) T->lsp_l = sp; }
        }
        else if (ci_eq(P, "vertical-align", plen) && plen == 14) {
            if (ci_n_eq(V, "baseline")) T->valign = 0;
            else if (ci_n_eq(V, "top")) T->valign = 1;
            else if (ci_n_eq(V, "middle")) T->valign = 2;
            else if (ci_n_eq(V, "bottom")) T->valign = 3;
            else if (ci_n_eq(V, "sub")) T->valign = 4;
            else if (ci_n_eq(V, "super")) T->valign = 5;
            else txt_part_n++;   /* length / percentage alignment: counted, not honored */
        }
    }
}

static void delta_apply(cdelta *eff, const cdelta *d) {
    if (d->fg != 0xFFFFFFFFu) eff->fg = d->fg;
    if (d->bg != 0xFFFFFFFFu) eff->bg = d->bg;
    if (d->bold >= 0) eff->bold = d->bold;
    if (d->scale) eff->scale = d->scale;
    if (d->align >= 0) eff->align = d->align;
    if (d->hide >= 0) eff->hide = d->hide;
    if (d->mart >= 0) eff->mart = d->mart;
    if (d->marb >= 0) eff->marb = d->marb;
    if (d->marl >= 0) eff->marl = d->marl;
    if (d->marr >= 0) eff->marr = d->marr;
    if (d->padt >= 0) eff->padt = d->padt;
    if (d->padr >= 0) eff->padr = d->padr;
    if (d->padb >= 0) eff->padb = d->padb;
    if (d->padl >= 0) eff->padl = d->padl;
    if (d->bw >= 0) eff->bw = d->bw;
    if (d->bstyle >= 0) eff->bstyle = d->bstyle;
    if (d->bc != 0xFFFFFFFFu) eff->bc = d->bc;
    if (d->lh >= 0) eff->lh = d->lh;
    if (d->width >= 0) eff->width = d->width;
    if (d->height >= 0) eff->height = d->height;
    if (d->disp >= 0) eff->disp = d->disp;
    /* o169: specs follow the same set-if-present rule */
    if (d->w_l >= 0) eff->w_l = d->w_l;
    if (d->h_l >= 0) eff->h_l = d->h_l;
    if (d->minw >= 0) eff->minw = d->minw;
    if (d->maxw >= 0) eff->maxw = d->maxw;
    if (d->minh >= 0) eff->minh = d->minh;
    if (d->maxh >= 0) eff->maxh = d->maxh;
    if (d->mart_l >= 0) eff->mart_l = d->mart_l;
    if (d->marr_l >= 0) eff->marr_l = d->marr_l;
    if (d->marb_l >= 0) eff->marb_l = d->marb_l;
    if (d->marl_l >= 0) eff->marl_l = d->marl_l;
    if (d->padt_l >= 0) eff->padt_l = d->padt_l;
    if (d->padr_l >= 0) eff->padr_l = d->padr_l;
    if (d->padb_l >= 0) eff->padb_l = d->padb_l;
    if (d->padl_l >= 0) eff->padl_l = d->padl_l;
    if (d->mlauto >= 0) eff->mlauto = d->mlauto;
    if (d->mrauto >= 0) eff->mrauto = d->mrauto;
    if (d->fs_l >= 0) eff->fs_l = d->fs_l;
    if (d->lh_l >= 0) eff->lh_l = d->lh_l;
    /* o170: flex properties follow the same set-if-present rule */
    if (d->fdir >= 0) eff->fdir = d->fdir;
    if (d->fwrap >= 0) eff->fwrap = d->fwrap;
    if (d->fjust >= 0) eff->fjust = d->fjust;
    if (d->falign >= 0) eff->falign = d->falign;
    if (d->fself >= 0) eff->fself = d->fself;
    if (d->fgrow >= 0) eff->fgrow = d->fgrow;
    if (d->fshrink >= 0) eff->fshrink = d->fshrink;
    if (d->fbasis >= 0) eff->fbasis = d->fbasis;
    if (d->gapr_l >= 0) eff->gapr_l = d->gapr_l;
    if (d->gapc_l >= 0) eff->gapc_l = d->gapc_l;
    /* o171: positioning / stacking / overflow, same set-if-present rule */
    if (d->pos >= 0) eff->pos = d->pos;
    if (d->off_t >= 0 || d->off_t == -2) eff->off_t = d->off_t;
    if (d->off_r >= 0 || d->off_r == -2) eff->off_r = d->off_r;
    if (d->off_b >= 0 || d->off_b == -2) eff->off_b = d->off_b;
    if (d->off_l >= 0 || d->off_l == -2) eff->off_l = d->off_l;
    if (d->zset) { eff->zidx = d->zidx; eff->zset = true; }
    if (d->ovf >= 0) eff->ovf = d->ovf;
    /* o173: grid / float / text items, same set-if-present rule */
    if (d->ngtc > 0) { int cp = d->ngtc < 12 ? d->ngtc : 12; for (int k = 0; k < cp; k++) eff->gtc[k] = d->gtc[k]; eff->ngtc = (short)cp; }
    if (d->ngtr > 0) { int cp = d->ngtr < 8 ? d->ngtr : 8; for (int k = 0; k < cp; k++) eff->gtr[k] = d->gtr[k]; eff->ngtr = (short)cp; }
    if (d->gcol_s != -1) eff->gcol_s = d->gcol_s;
    if (d->gcol_e != -1) eff->gcol_e = d->gcol_e;
    if (d->grow_s != -1) eff->grow_s = d->grow_s;
    if (d->grow_e != -1) eff->grow_e = d->grow_e;
    if (d->jitems >= 0) eff->jitems = d->jitems;
    if (d->flt >= 0) eff->flt = d->flt;
    if (d->clr >= 0) eff->clr = d->clr;
    if (d->wsp >= 0) eff->wsp = d->wsp;
    if (d->tov >= 0) eff->tov = d->tov;
    if (d->wbrk >= 0) eff->wbrk = d->wbrk;
    if (d->valign >= 0) eff->valign = d->valign;
    if (d->tind_l >= 0) eff->tind_l = d->tind_l;
    if (d->lsp_l != -1) eff->lsp_l = d->lsp_l;
    if (d->fam) eff->fam = d->fam;   /* o175 */
    if (d->style) eff->style = d->style;   /* o178 */
    if (d->weight) eff->weight = d->weight; /* o178 */
    /* o179: a declared font-family replaces the whole property,
       name included (a later "serif"-only rule clears the name).
       webface/webfl are derived at style_resolve, never cascaded. */
    if (d->famname_set) { scopy(eff->famname, d->famname, 48); eff->famname_set = true; }
}

static bool class_has(const char *cls, const char *name) {
    int nl = slen(name), i = 0, n = slen(cls);
    while (i < n) {
        while (i < n && (cls[i] == ' ' || cls[i] == '\t')) i++;
        int s = i;
        while (i < n && cls[i] != ' ' && cls[i] != '\t') i++;
        if (i - s == nl) {
            bool eq = true;
            for (int k = 0; k < nl; k++) if (cls[s + k] != name[k]) { eq = false; break; }
            if (eq) return true;
        }
    }
    return false;
}
/* ---------------- o172: selector parsing + matching ---------------- */
static bool ss_ident_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}
static int ss_read_ident(const char *s, int n, int i, char *out, bool lower) {
    int o = 0;
    while (i < n && ss_ident_char(s[i]) && o < SEL_STR - 1) {
        char c = s[i];
        if (lower && c >= 'A' && c <= 'Z') c += 32;
        out[o++] = c; i++;
    }
    out[o] = 0;
    return i;
}
/* an+b micro-grammar: odd | even | <int> | [+-]?[a]n [+- b]? */
static bool ss_parse_nth(const char *s, int n, short *oa, short *ob) {
    char buf[24]; int m = n < 23 ? n : 23, o = 0;
    for (int i = 0; i < m; i++) if (s[i] != ' ' && s[i] != '\t') { char c = s[i]; if (c >= 'A' && c <= 'Z') c += 32; buf[o++] = c; }
    buf[o] = 0; n = o;
    if (n == 3 && ci_eq(buf, "odd", 3)) { *oa = 2; *ob = 1; return true; }
    if (n == 4 && ci_eq(buf, "even", 4)) { *oa = 2; *ob = 0; return true; }
    int ni = -1;
    for (int i = 0; i < n; i++) if (buf[i] == 'n') { ni = i; break; }
    if (ni < 0) {   /* plain integer: a = 0, b = value */
        int v = 0, i = 0; bool neg = false, any = false;
        if (i < n && (buf[i] == '+' || buf[i] == '-')) { neg = buf[i] == '-'; i++; }
        while (i < n && buf[i] >= '0' && buf[i] <= '9') { v = v * 10 + (buf[i] - '0'); i++; any = true; }
        if (!any || i != n) return false;
        *oa = 0; *ob = (short)(neg ? -v : v);
        return true;
    }
    int a;
    if (ni == 0 || (ni == 1 && buf[0] == '+')) a = 1;
    else if (ni == 1 && buf[0] == '-') a = -1;
    else {
        int v = 0, i = 0; bool neg = false;
        if (buf[i] == '+' || buf[i] == '-') { neg = buf[i] == '-'; i++; }
        bool any = false;
        while (i < ni && buf[i] >= '0' && buf[i] <= '9') { v = v * 10 + (buf[i] - '0'); i++; any = true; }
        if (!any || i != ni) return false;
        a = neg ? -v : v;
    }
    int b = 0;
    if (ni + 1 < n) {
        int i = ni + 1; bool neg = false;
        if (buf[i] == '+' || buf[i] == '-') { neg = buf[i] == '-'; i++; } else return false;
        int v = 0; bool any = false;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') { v = v * 10 + (buf[i] - '0'); i++; any = true; }
        if (!any || i != n) return false;
        b = neg ? -v : v;
    }
    *oa = (short)a; *ob = (short)b;
    return true;
}
/* parse one simple selector at s[i] into ss. Returns new i, or -1 on
   failure, or -2 when a dynamic pseudo-class is found (the whole
   rule is then counted and skipped: no interaction-state pipeline
   exists, so :hover & friends must never pretend to match). */
static int ss_parse_one(const char *s, int n, int i, ssel_t *ss, scomp_t *comp) {
    ss->kind = 0; ss->op = 0; ss->inner = 0; ss->name[0] = 0; ss->val[0] = 0; ss->na = 0; ss->nb = 0; ss->sub = 0;
    char c = s[i];
    if (c == '*') return i + 1;   /* universal: no condition, no specificity */
    if (c == '.') { ss->kind = SS_CLS; return ss_read_ident(s, n, i + 1, ss->name, false); }
    if (c == '#') { ss->kind = SS_ID; return ss_read_ident(s, n, i + 1, ss->name, false); }
    if (c == '[') {
        int j = i + 1;
        while (j < n && s[j] == ' ') j++;
        j = ss_read_ident(s, n, j, ss->name, true);
        if (!ss->name[0]) return -1;
        while (j < n && s[j] == ' ') j++;
        ss->kind = SS_ATR; ss->op = 0;
        if (j < n && s[j] == ']') return j + 1;
        if (j < n && s[j] == '=') { ss->op = 1; j++; }
        else if (j + 1 < n && s[j + 1] == '=') {
            if (s[j] == '~') ss->op = 2;
            else if (s[j] == '|') ss->op = 3;
            else if (s[j] == '^') ss->op = 4;
            else if (s[j] == '$') ss->op = 5;
            else if (s[j] == '*') ss->op = 6;
            else return -1;
            j += 2;
        } else return -1;
        while (j < n && s[j] == ' ') j++;
        if (j < n && (s[j] == '"' || s[j] == '\'')) {
            char q = s[j]; j++;
            int o = 0;
            while (j < n && s[j] != q && o < SEL_STR - 1) ss->val[o++] = s[j++];
            ss->val[o] = 0;
            if (j < n) j++;
        } else {
            int o = 0;
            while (j < n && s[j] != ']' && s[j] != ' ' && o < SEL_STR - 1) ss->val[o++] = s[j++];
            ss->val[o] = 0;
        }
        while (j < n && s[j] == ' ') j++;
        if (j < n && (s[j] == 'i' || s[j] == 'I' || s[j] == 's' || s[j] == 'S')) { j++; while (j < n && s[j] == ' ') j++; }  /* case flag: values compare case-sensitively anyway; accepted and noted */
        if (j < n && s[j] == ']') return j + 1;
        return -1;
    }
    if (c == ':') {
        if (i + 1 < n && s[i + 1] == ':') return -1;   /* pseudo-elements unsupported */
        char nm[24];
        int j = ss_read_ident(s, n, i + 1, nm, true);
        if (!nm[0]) return -1;
        /* argument in parens, if present */
        char arg[40]; int argn = -1;
        if (j < n && s[j] == '(') {
            int d = 1, k = j + 1; argn = 0;
            while (k < n && d > 0) {
                if (s[k] == '(') d++;
                else if (s[k] == ')') { d--; if (d == 0) break; }
                if (d > 0 && argn < 39) arg[argn++] = s[k];
                k++;
            }
            if (d != 0) return -1;
            arg[argn] = 0;
            j = k + 1;
        }
        ss->kind = SS_PSE;
        if (j < n && s[j] != ':' && s[j] != '.' && s[j] != '#' && s[j] != '[' && s[j] != ',' &&
            s[j] != ' ' && s[j] != '\t' && s[j] != '>' && s[j] != '+' && s[j] != '~' && s[j] != '{')
            return -1;   /* glued-on junk after the pseudo name (e.g. a mis-scanned :nth-child(2n) arg) */
        if (ci_eq(nm, "first-child", slen(nm)) && slen(nm) == 11) { ss->op = PS_FIRST; return j; }
        if (ci_eq(nm, "last-child", slen(nm)) && slen(nm) == 10) { ss->op = PS_LAST; g_fixup_needed = true; return j; }
        if (ci_eq(nm, "first-of-type", slen(nm)) && slen(nm) == 13) { ss->op = PS_FTYPE; return j; }
        if (ci_eq(nm, "last-of-type", slen(nm)) && slen(nm) == 12) { ss->op = PS_LTYPE; g_fixup_needed = true; return j; }
        if (ci_eq(nm, "empty", slen(nm)) && slen(nm) == 5) { ss->op = PS_EMPTY; return j; }
        if (ci_eq(nm, "root", slen(nm)) && slen(nm) == 4) { ss->op = PS_ROOT; return j; }
        if (ci_eq(nm, "nth-child", slen(nm)) && slen(nm) == 9 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NTH; return j; }
        if (ci_eq(nm, "nth-last-child", slen(nm)) && slen(nm) == 14 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NLAST; g_fixup_needed = true; return j; }
        if (ci_eq(nm, "nth-of-type", slen(nm)) && slen(nm) == 11 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NTYPE; return j; }
        if (ci_eq(nm, "nth-last-of-type", slen(nm)) && slen(nm) == 16 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NLTYPE; g_fixup_needed = true; return j; }
        if (ci_eq(nm, "not", slen(nm)) && slen(nm) == 3 && argn >= 0) {
            /* argument: exactly one simple selector; compound/complex
               arguments are counted and the rule is skipped */
            ssel_t in; int used = ss_parse_one(arg, argn, 0, &in, comp);
            if (used != argn || in.kind == 0) { sel_notx_n++; return -1; }
            if (in.kind == SS_PSE && in.op == PS_NOT) { sel_notx_n++; return -1; }
            if (comp->nss >= SEL_MAXSS - 1) return -1;
            int slot = comp->nss + 1;   /* the inner selector lives in the slot AFTER the :not entry itself: in sel_parse_complex ss == &comp->ss[comp->nss], so slot == comp->nss would overwrite the :not entry with its own argument */
            comp->ss[slot] = in;
            comp->ss[slot].inner = 1;
            comp->nss++;
            ss->op = PS_NOT; ss->sub = (short)(slot + 1);
            return j;
        }
        static const char *DYN[] = {"hover", "active", "focus", "focus-visible", "focus-within", "visited", "link", "target", "checked", "disabled", "enabled", "required", "optional", "read-only", "read-write", "placeholder-shown", "autofill", "default", "indeterminate", "valid", "invalid", "in-range", "out-of-range", "user-valid", "user-invalid", 0};
        for (int k = 0; DYN[k]; k++) if (ci_eq(nm, DYN[k], slen(nm)) && (int)slen(nm) == (int)slen(DYN[k])) return -2;
        return -1;   /* unknown pseudo-class: unsupported here, e.g. :nth-col, :has, :is, :where */
    }
    if (ss_ident_char(c) && !(c >= '0' && c <= '9')) {
        ss->kind = SS_TAG;
        return ss_read_ident(s, n, i, ss->name, true);
    }
    return -1;
}
static int ss_spec(const ssel_t *ss, const scomp_t *comp) {
    if (ss->kind == SS_ID) return 100;
    if (ss->kind == SS_CLS || ss->kind == SS_ATR) return 10;
    if (ss->kind == SS_TAG) return 1;
    if (ss->kind == SS_PSE) {
        if (ss->op == PS_NOT && ss->sub > 0) return ss_spec(&comp->ss[ss->sub - 1], comp);
        return 10;
    }
    return 0;
}
/* parse one complex selector into r (selector part only).
   Returns 1 ok, 0 unsupported/invalid, -1 dynamic (skip + count). */
static int sel_parse_complex(const char *s, int n, crule *r) {
    r->ncp = 0; r->spec = 0;
    r->pel = 0;
    /* o173: a trailing ::first-letter / ::first-line (either colon
       spelling) is peeled off the last compound; the rest of the
       selector still matches the element itself, and the rule's
       declarations become the element's pseudo paint (style_for).
       Other pseudo-elements (::before/::after/...) stay rejected
       by ss_parse_one as before. */
    { static const char *PN[4] = {"::first-letter", ":first-letter", "::first-line", ":first-line"};
      static const short PV[4] = {1, 1, 2, 2};
      for (int k = 0; k < 4; k++) {
          int pl = slen(PN[k]);
          if (n >= pl && ci_eq(s + n - pl, PN[k], pl)) { r->pel = PV[k]; n -= pl; break; }
      }
      while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    }
    int i = 0;
    u8 pending = 0; bool have_pending = false;
    while (i < n) {
        bool ws = false;
        while (i < n && (s[i] == ' ' || s[i] == '\t')) { i++; ws = true; }
        if (i >= n) break;
        if (s[i] == '>' || s[i] == '+' || s[i] == '~') {
            pending = s[i] == '>' ? 2 : s[i] == '+' ? 3 : 4;
            have_pending = true;
            i++;
            continue;
        }
        if (r->ncp > 0 && !have_pending) {
            if (!ws) return 0;   /* two compounds with no combinator */
            pending = 1; have_pending = true;
        }
        if (r->ncp >= SEL_MAXCOMP) return 0;
        scomp_t *c = &r->cp[r->ncp];
        c->nss = 0; c->comb = r->ncp == 0 ? 0 : pending;
        bool any = false;
        while (i < n && s[i] != ' ' && s[i] != '\t' && s[i] != '>' && s[i] != '+' && s[i] != '~') {
            if (c->nss >= SEL_MAXSS) return 0;
            ssel_t *ss = &c->ss[c->nss];
            int ni = ss_parse_one(s, n, i, ss, c);
            if (ni == -2) return -1;
            if (ni < 0) return 0;
            if (ss->kind != 0) {   /* '*' leaves kind 0: fills no slot */
                r->spec += ss_spec(ss, c);
                c->nss++;
            }
            i = ni;
            any = true;
        }
        if (!any) return 0;
        if (c->comb == 1) sel_desc_n++;
        else if (c->comb == 2) sel_child_n++;
        else if (c->comb == 3) sel_adj_n++;
        else if (c->comb == 4) sel_sib_n++;
        for (int k = 0; k < c->nss; k++) {
            if (c->ss[k].kind == SS_ATR) sel_attr_n++;
            if (c->ss[k].kind == SS_PSE) sel_pseudo_n++;
        }
        r->ncp++;
        have_pending = false;
    }
    return r->ncp > 0 ? 1 : 0;
}
/* attribute value of an element context (id/class served from their
   own fields); 0 when the attribute is absent */
static const char *ctx_attr(const sdat_t *c, const char *name) {
    if (ci_eq(name, "id", 2) && !name[2]) return c->id[0] ? c->id : 0;
    if (ci_eq(name, "class", 5) && !name[5]) return c->cls[0] ? c->cls : 0;
    for (int i = 0; i < c->nat; i++)
        if (ci_eq(c->at_name[i], name, slen(name)) && (int)slen(c->at_name[i]) == slen(name)) return c->at_val[i];
    return 0;
}
static bool nth_match(int a, int b, int pos) {
    if (pos < 1) return false;
    if (a == 0) return pos == b;
    int d = pos - b;
    if (d % a != 0) return false;
    return d / a >= 0;
}
static bool ss_match(const ssel_t *ss, const sdat_t *c, const scomp_t *comp);
static bool comp_match(const scomp_t *cp, const sdat_t *c) {
    for (int i = 0; i < cp->nss; i++) {
        if (cp->ss[i].inner) continue;
        if (!ss_match(&cp->ss[i], c, cp)) return false;
    }
    return true;
}
static bool ss_match(const ssel_t *ss, const sdat_t *c, const scomp_t *comp) {
    switch (ss->kind) {
    case SS_TAG: return tag_eq(c->tag, ss->name);
    case SS_CLS: return c->cls[0] && class_has(c->cls, ss->name);
    case SS_ID: return c->id[0] && ci_eq(c->id, ss->name, slen(ss->name)) && (int)slen(c->id) == slen(ss->name);
    case SS_ATR: {
        const char *v = ctx_attr(c, ss->name);
        if (!v) return false;
        if (ss->op == 0) return true;
        int vl = slen(v), ql = slen(ss->val);
        if (ss->op == 1) return vl == ql && ci_eq(v, ss->val, ql);
        if (ss->op == 2) return class_has(v, ss->val);
        if (ss->op == 3) return (vl == ql && ci_eq(v, ss->val, ql)) || (vl > ql && ci_eq(v, ss->val, ql) && v[ql] == '-');
        if (ss->op == 4) return ql <= vl && ci_eq(v, ss->val, ql);
        if (ss->op == 5) return ql <= vl && ci_eq(v + vl - ql, ss->val, ql);
        if (ss->op == 6) {
            if (ql == 0) return false;
            for (int i = 0; i + ql <= vl; i++) if (ci_eq(v + i, ss->val, ql)) return true;
            return false;
        }
        return false;
    }
    case SS_PSE:
        switch (ss->op) {
        case PS_FIRST: return c->cix == 0;
        case PS_LAST: return c->nsib > 0 && c->cix == c->nsib - 1;
        case PS_NTH: return c->cix >= 0 && nth_match(ss->na, ss->nb, c->cix + 1);
        case PS_NLAST: return c->nsib > 0 && nth_match(ss->na, ss->nb, c->nsib - c->cix);
        case PS_FTYPE: return c->tix == 0;
        case PS_LTYPE: return c->ntib > 0 && c->tix == c->ntib - 1;
        case PS_NTYPE: return c->tix >= 0 && nth_match(ss->na, ss->nb, c->tix + 1);
        case PS_NLTYPE: return c->ntib > 0 && nth_match(ss->na, ss->nb, c->ntib - c->tix);
        case PS_EMPTY: return c->empty;
        case PS_ROOT: return tag_eq(c->tag, "html");
        case PS_NOT: return ss->sub > 0 && !ss_match(&comp->ss[ss->sub - 1], c, comp);
        }
        return false;
    }
    return false;
}
/* right-to-left complex match. ch[0..depth-1] is the ancestor chain
   with the element itself last; previous siblings ride in the
   element's own ctx (psib). After a sibling jump the ancestor walk
   continues from the shared parent level, and further sibling
   combinators keep walking the same psib list. */
static bool sel_match_chain(const crule *r, const cctx_t *ch, int depth) {
    if (depth <= 0 || r->ncp <= 0) return false;
    const cctx_t *tgt = &ch[depth - 1];
    int ci = r->ncp - 1;
    if (!comp_match(&r->cp[ci], &tgt->s)) return false;
    int ei = depth - 1, pi = -1;
    while (ci > 0) {
        u8 comb = r->cp[ci].comb;
        ci--;
        if (comb == 1) {
            if (pi >= 0) { ei = depth - 2; pi = -1; } else ei--;
            bool ok = false;
            while (ei >= 0) { if (comp_match(&r->cp[ci], &ch[ei].s)) { ok = true; break; } ei--; }
            if (!ok) return false;
        } else if (comb == 2) {
            if (pi >= 0) { ei = depth - 2; pi = -1; } else ei--;
            if (ei < 0) return false;
            if (!comp_match(&r->cp[ci], &ch[ei].s)) return false;
        } else if (comb == 3) {
            pi = pi < 0 ? 0 : pi + 1;
            if (pi >= tgt->npsib) return false;
            if (!comp_match(&r->cp[ci], &tgt->psib[pi])) return false;
        } else if (comb == 4) {
            pi = pi < 0 ? 0 : pi + 1;
            bool ok = false;
            while (pi < tgt->npsib) { if (comp_match(&r->cp[ci], &tgt->psib[pi])) { ok = true; break; } pi++; }
            if (!ok) return false;
        } else return false;
    }
    return true;
}
/* a rule that is exactly one compound with a single tag selector */
static bool rule_is_tag(const crule *r, const char *name) {
    return r->ncp == 1 && r->cp[0].nss == 1 && r->cp[0].ss[0].kind == SS_TAG && tag_eq(r->cp[0].ss[0].name, name);
}

/* ---------------- o172: @media evaluation ----------------
 * Width basis is media_vw (root content px width of this page).
 * A query list matches when ANY query matches; a query is an
 * optional type (all/screen match; print and friends never do) plus
 * and-joined (feature: value) terms. Unknown features make the query
 * not match and are counted -- never silently enabled. */
static bool media_query(const char *q, int n, bool *saw_type, bool *saw_unk) {
    int i = 0;
    bool negate = false, type_ok = true, have_type = false;
    while (i < n) {
        while (i < n && (q[i] == ' ' || q[i] == '\t')) i++;
        if (i >= n) break;
        if (q[i] == '(') {
            int d = 1, j = i + 1;
            while (j < n && d > 0) { if (q[j] == '(') d++; else if (q[j] == ')') d--; j++; }
            const char *f = q + i + 1; int fl = (j - 1) - (i + 1);
            /* feature name [: value] */
            int colon = -1;
            for (int k = 0; k < fl; k++) if (f[k] == ':') { colon = k; break; }
            char fname[24]; int fo = 0;
            int fend = colon >= 0 ? colon : fl;
            while (fend > 0 && f[fend - 1] == ' ') fend--;
            for (int k = 0; k < fend && fo < 23; k++) { char c = f[k]; if (c >= 'A' && c <= 'Z') c += 32; fname[fo++] = c; }
            fname[fo] = 0;
            int val = -1; bool valok = false;
            if (colon >= 0) {
                const char *vs = f + colon + 1; int vl = fl - colon - 1;
                while (vl > 0 && vs[0] == ' ') { vs++; vl--; }
                int sp;
                if (parse_len(vs, vl, &sp)) {
                    int unit = (sp >> 28) & 7, t = sp & 0x0FFFFFFF;
                    if (unit == 0) { val = t / 10; valok = true; }
                    else if (unit == 2 || unit == 3) { val = t * 16 / 10; valok = true; }   /* em/rem vs the 16px default */
                }
            }
            bool fok;
            if (ci_eq(fname, "min-width", fo) && fo == 9) fok = valok && media_vw >= val;
            else if (ci_eq(fname, "max-width", fo) && fo == 9) fok = valok && media_vw <= val;
            else if (ci_eq(fname, "width", fo) && fo == 5) fok = valok && media_vw == val;
            else { *saw_unk = true; fok = false; }
            if (!fok) return negate;
            i = j;
            continue;
        }
        /* bare word: only/not/and or a media type */
        char w[20]; int wo = 0;
        while (i < n && q[i] != ' ' && q[i] != '\t' && q[i] != '(' && wo < 19) { char c = q[i]; if (c >= 'A' && c <= 'Z') c += 32; w[wo++] = c; i++; }
        w[wo] = 0;
        if (wo == 0) { i++; continue; }
        if (ci_eq(w, "and", wo) && wo == 3) continue;
        if (ci_eq(w, "only", wo) && wo == 4) continue;
        if (ci_eq(w, "not", wo) && wo == 3) { negate = true; continue; }
        have_type = true;
        if (ci_eq(w, "all", wo) && wo == 3) type_ok = true;
        else if (ci_eq(w, "screen", wo) && wo == 6) type_ok = true;
        else { *saw_type = true; type_ok = false; }
    }
    return negate ? !type_ok : type_ok;
}
static int media_eval(const char *q, int n) {
    /* returns 1 = applies, 0 = does not apply (feature false),
       2 = does not apply (media type), 3 = does not apply (unknown feature) */
    bool any_type = false, any_unk = false;
    int i = 0;
    while (i <= n) {
        int qs = i;
        while (i < n && q[i] != ',') i++;
        int ql = i - qs; i++;
        bool st = false, su = false;
        if (media_query(q + qs, ql, &st, &su)) return 1;
        if (st) any_type = true;
        if (su) any_unk = true;
    }
    if (any_unk) return 3;
    if (any_type) return 2;
    return 0;
}
/* skip a balanced { ... } block; i points just past the '{'.
   Returns the index just past the matching '}'. */
static int css_skip_block(const char *css, int n, int i) {
    int d = 1;
    while (i < n && d > 0) {
        if (css[i] == '/' && i + 1 < n && css[i + 1] == '*') { while (i + 1 < n && !(css[i] == '*' && css[i + 1] == '/')) i++; i += 2; continue; }
        if (css[i] == '{') d++;
        else if (css[i] == '}') d--;
        i++;
    }
    return i;
}
static void css_parse_region(const char *css, int n, int depth);
static void css_add_rule(const char *sel, int sl, const char *ds, int dl) {
    cdelta d; delta_init(&d);
    cdelta di; delta_init(&di);
    pd_raw_mode = true;
    parse_decls(ds, dl, &d, &di);
    pd_raw_mode = false;
    int j = 0;
    while (j <= sl) {
        int ts = j;
        while (j < sl && sel[j] != ',') j++;
        int tl = j - ts; j++;
        while (tl > 0 && sel[ts] == ' ') { ts++; tl--; }
        while (tl > 0 && sel[ts + tl - 1] == ' ') tl--;
        if (tl <= 0) continue;
        if (nrules >= MAXRULES) { sel_bad_n++; continue; }
        crule *r = &rules[nrules];
        int pr = sel_parse_complex(sel + ts, tl, r);
        if (pr == -1) { sel_dyn_n++; continue; }
        if (pr == 0) { sel_bad_n++; continue; }
        r->d = d; r->di = di;
        r->ncust = (short)pd_ncust;
        for (int k = 0; k < pd_ncust; k++) {
            scopy(r->cust[k], pd_cust[k], 16);
            scopy(r->custv[k], pd_custv[k], 64);
        }
        scopy(r->raw, pd_raw, 640);
        scopy(r->rawi, pd_rawi, 320);
        nrules++;
    }
}
static u8 imp_fetch[CSS_POOL];   /* o172: @import scratch buffer (imgfetch is declared further down) */
static void css_import(const char *pre, int n) {
    /* @import url(...) / @import "..." : fetch and parse the sheet in
       place (its rules take this source position). Depth-guarded. */
    char href[256] = "";
    int i = 0;
    while (i < n && pre[i] == ' ') i++;
    if (i + 3 < n && ci_n_eq(pre + i, "url")) {
        i += 3;
        while (i < n && (pre[i] == ' ' || pre[i] == '(')) i++;
    }
    if (i < n && (pre[i] == '"' || pre[i] == '\'')) {
        char q = pre[i]; i++;
        int o = 0;
        while (i < n && pre[i] != q && o < 254) href[o++] = pre[i++];
        href[o] = 0;
    } else {
        int o = 0;
        while (i < n && pre[i] != ' ' && pre[i] != ')' && pre[i] != ';' && o < 254) href[o++] = pre[i++];
        href[o] = 0;
    }
    if (!href[0]) { imp_miss_n++; return; }
    char full[512]; resolve_url(cur_url, href, full, 512);
    u32 got = fetch_binary(full, imp_fetch, CSS_POOL);
    if (!got) { imp_miss_n++; return; }
    imp_n++;
    serial_text("[CSS] import "); serial_text(full); serial_text("\r\n");
    css_parse_region((const char *)imp_fetch, (int)got, 3);
}
static u8 webfont_fetch[TTF_WEB_CAP + 1];   /* o179: @font-face fetch scratch (cap+1 detects over-cap) */
/* o179: one @font-face block. Declarations are split on ';' (no
   nested blocks inside @font-face). src is walked in order: the
   first item whose format is absent or "truetype" is fetched; a
   declared woff2/woff format is refused and counted, never parsed
   as TTF; any other declared format is refused and counted as bad.
   The fetched bytes are copied to a heap buffer owned by the face
   for its lifetime (same as the CJK face); the registry is
   process-lifetime, so a font loaded for one page stays usable
   under the same family name on later pages. */
static void css_font_face(const char *blk, int n) {
    char name[48]; name[0] = 0;
    int weight = 0, style = 0;
    int i = 0;
    /* pass 1: family / weight / style descriptors */
    while (i < n) {
        int ds = i;
        while (i < n && blk[i] != ';') i++;
        int dl = i - ds;
        if (i < n) i++;
        int c = ds;
        while (c < ds + dl && (blk[c] == ' ' || blk[c] == '\t' || blk[c] == '\n' || blk[c] == '\r')) c++;
        int ps = c;
        while (c < ds + dl && blk[c] != ':') c++;
        if (c >= ds + dl) continue;
        int plen = c - ps;
        int vs = c + 1;
        while (vs < ds + dl && (blk[vs] == ' ' || blk[vs] == '\t')) vs++;
        int ve = ds + dl;
        while (ve > vs && (blk[ve - 1] == ' ' || blk[ve - 1] == '\t' || blk[ve - 1] == '\n' || blk[ve - 1] == '\r')) ve--;
        if (ci_eq(blk + ps, "font-family", plen) && plen == 11) {
            int j = vs;
            while (j < ve && (blk[j] == ' ' || blk[j] == '"' || blk[j] == '\'')) j++;
            int ts = j;
            while (j < ve && blk[j] != ',' && blk[j] != '"' && blk[j] != '\'') j++;
            int tl = j - ts;
            if (tl > 0 && tl < 48) { int q; for (q = 0; q < tl; q++) name[q] = blk[ts + q]; name[tl] = 0; }
        } else if (ci_eq(blk + ps, "font-weight", plen) && plen == 11) {
            if (ci_n_eq(blk + vs, "bold")) weight = 700;
            else if (ci_n_eq(blk + vs, "normal")) weight = 400;
            else { int w = atoi_s(blk + vs, ve - vs); if (w >= 100 && w <= 900) weight = (w + 50) / 100 * 100; }
        } else if (ci_eq(blk + ps, "font-style", plen) && plen == 10) {
            if (ci_n_eq(blk + vs, "italic")) style = 2;
            else if (ci_n_eq(blk + vs, "oblique")) style = 3;
            else if (ci_n_eq(blk + vs, "normal")) style = 1;
        }
    }
    if (!name[0]) { webfont_bad_n++; return; }
    /* pass 2: the src list. Find the src declaration first. */
    i = 0;
    while (i < n) {
        int ds = i;
        while (i < n && blk[i] != ';') i++;
        int dl = i - ds;
        if (i < n) i++;
        int c = ds;
        while (c < ds + dl && (blk[c] == ' ' || blk[c] == '\t' || blk[c] == '\n' || blk[c] == '\r')) c++;
        int ps = c;
        while (c < ds + dl && blk[c] != ':') c++;
        if (c >= ds + dl) continue;
        if (!(ci_eq(blk + ps, "src", c - ps) && c - ps == 3)) continue;
        int vs = c + 1;
        int ve = ds + dl;
        /* walk comma-separated items in order */
        int j = vs;
        int saw_woff2 = 0, saw_other_fmt = 0;
        while (j < ve) {
            int is = j;
            while (j < ve && blk[j] != ',') j++;
            int ie = j;
            if (j < ve) j++;
            /* item [is, ie): url(...) / "href" / bare, then format(...) */
            int p = is;
            while (p < ie && (blk[p] == ' ' || blk[p] == '\t')) p++;
            char href[256]; href[0] = 0;
            if (p + 3 < ie && ci_n_eq(blk + p, "url")) {
                p += 3;
                while (p < ie && (blk[p] == ' ' || blk[p] == '(')) p++;
                if (p < ie && (blk[p] == '"' || blk[p] == '\'')) {
                    char q = blk[p]; p++;
                    int o = 0;
                    while (p < ie && blk[p] != q && o < 254) href[o++] = blk[p++];
                    href[o] = 0;
                } else {
                    int o = 0;
                    while (p < ie && blk[p] != ' ' && blk[p] != ')' && o < 254) href[o++] = blk[p++];
                    href[o] = 0;
                }
            } else if (p < ie && (blk[p] == '"' || blk[p] == '\'')) {
                char q = blk[p]; p++;
                int o = 0;
                while (p < ie && blk[p] != q && o < 254) href[o++] = blk[p++];
                href[o] = 0;
            }
            if (!href[0]) continue;
            /* optional format("...") after the url */
            int fmt_ok = 1, fmt_woff2 = 0, fmt_other = 0;
            {
                int f = is;
                while (f + 6 < ie && !ci_n_eq(blk + f, "format")) f++;
                if (f + 6 < ie) {
                    f += 6;
                    while (f < ie && (blk[f] == ' ' || blk[f] == '(')) f++;
                    if (f < ie && (blk[f] == '"' || blk[f] == '\'')) f++;
                    if (ci_n_eq(blk + f, "truetype")) fmt_ok = 1;
                    else if (ci_n_eq(blk + f, "woff2") || ci_n_eq(blk + f, "woff")) { fmt_ok = 0; fmt_woff2 = 1; }
                    else { fmt_ok = 0; fmt_other = 1; }
                }
            }
            if (!fmt_ok) {
                if (fmt_woff2) saw_woff2 = 1; else if (fmt_other) saw_other_fmt = 1;
                continue;   /* try the next src item */
            }
            char full[512]; resolve_url(cur_url, href, full, 512);
            u32 got = fetch_binary(full, webfont_fetch, TTF_WEB_CAP + 1);
            if (!got) { webfont_miss_n++; return; }
            if (got == TTF_WEB_CAP + 1) { webfont_big_n++; return; }   /* over the 1 MiB cap */
            u8 *buf = (u8 *)kmalloc(got);
            if (!buf) { webfont_bad_n++; return; }
            for (u32 k = 0; k < got; k++) buf[k] = webfont_fetch[k];
            int fid = ttf_web_attach(name, weight, style, buf, got);
            if (fid < 0) { webfont_bad_n++; return; }
            webfont_ok_n++;
            return;
        }
        if (saw_woff2) webfont_woff2_n++;
        else if (saw_other_fmt) webfont_bad_n++;
        else webfont_miss_n++;
        return;
    }
    webfont_bad_n++;   /* no src declaration at all */
}
static void css_parse_region(const char *css, int n, int depth) {
    int i = 0;
    while (i < n) {
        while (i < n && (css[i] == ' ' || css[i] == '\n' || css[i] == '\r' || css[i] == '\t')) i++;
        if (i + 1 < n && css[i] == '/' && css[i + 1] == '*') { while (i + 1 < n && !(css[i] == '*' && css[i + 1] == '/')) i++; i += 2; continue; }
        if (i >= n) break;
        if (css[i] == '@') {
            int as = i + 1, j = as;
            while (j < n && ss_ident_char(css[j])) j++;
            char anm[20]; int ao = 0;
            for (int k = as; k < j && ao < 19; k++) { char c = css[k]; if (c >= 'A' && c <= 'Z') c += 32; anm[ao++] = c; }
            anm[ao] = 0;
            int ps = j;
            while (j < n && css[j] != '{' && css[j] != ';') j++;
            if (j >= n) break;
            if (css[j] == ';') {
                if (ci_eq(anm, "import", ao) && ao == 6 && depth < 3) css_import(css + ps, j - ps);
                i = j + 1;
                continue;
            }
            int bs = j + 1;
            int be = css_skip_block(css, n, bs);
            if (ci_eq(anm, "font-face", ao) && ao == 9) {
                css_font_face(css + bs, be - 1 - bs);
            } else if (ci_eq(anm, "media", ao) && ao == 5) {
                int mv = media_eval(css + ps, j - ps);
                if (mv == 1) { media_on_n++; if (depth < 4) css_parse_region(css + bs, be - 1 - bs, depth + 1); }
                else if (mv == 2) media_type_n++;
                else if (mv == 3) media_unk_n++;
                else media_off_n++;
            }
            /* every other block at-rule (@keyframes, @supports, ...)
               is skipped whole, by design */
            i = be;
            continue;
        }
        int ss0 = i;
        while (i < n && css[i] != '{' && css[i] != '}') i++;
        if (i >= n || css[i] != '{') { i++; continue; }
        int sl = i - ss0; i++;
        int ds = i;
        while (i < n && css[i] != '}') i++;
        int dl = i - ds;
        if (i < n) i++;
        css_add_rule(css + ss0, sl, css + ds, dl);
    }
}
static void css_parse_block(const char *css, int n) {
    g_fixup_needed = false;
    sel_desc_n = 0; sel_child_n = 0; sel_adj_n = 0; sel_sib_n = 0; sel_attr_n = 0; sel_pseudo_n = 0;
    sel_dyn_n = 0; sel_notx_n = 0; sel_bad_n = 0;
    var_used_n = 0; var_fb_n = 0; var_bad_n = 0; var_cyc_n = 0;
    media_on_n = 0; media_off_n = 0; media_type_n = 0; media_unk_n = 0;
    imp_n = 0; imp_miss_n = 0;
    webfont_ok_n = 0; webfont_miss_n = 0; webfont_woff2_n = 0; webfont_big_n = 0; webfont_bad_n = 0;
    gd_tpl_part = 0; txt_part_n = 0;
    css_parse_region(css, n, 0);
    /* one global cascade sequence: (specificity, source order) */
    for (int i = 0; i < nrules; i++) rule_order[i] = i;
    for (int i = 1; i < nrules; i++) {
        int v = rule_order[i], vs = rules[v].spec, j = i - 1;
        while (j >= 0 && rules[rule_order[j]].spec > vs) { rule_order[j + 1] = rule_order[j]; j--; }
        rule_order[j + 1] = v;
    }
}
static bool class_has_fwd_note_never_called__(void);
#if 0
static bool class_has(const char *cls, const char *name) {
    int nl = slen(name), i = 0, n = slen(cls);
    while (i < n) {
        while (i < n && (cls[i] == ' ' || cls[i] == '\t')) i++;
        int s = i;
        while (i < n && cls[i] != ' ' && cls[i] != '\t') i++;
        if (i - s == nl) {
            bool eq = true;
            for (int k = 0; k < nl; k++) if (cls[s + k] != name[k]) { eq = false; break; }
            if (eq) return true;
        }
    }
    return false;
}
#endif
/* o172: one cascade layer over the global (specificity, source)
   sequence. Matching is a full complex-selector match against the
   element's context chain. A rule's var()-carrying declarations
   (stored raw) are expanded and re-parsed at the rule's own cascade
   position, against the current element's environment. */
static void apply_raw(cdelta *eff, const char *raw) {
    if (!raw[0]) return;
    cdelta td; delta_init(&td);
    cdelta tdi; delta_init(&tdi);
    pd_expand = true;
    parse_decls(raw, slen(raw), &td, &tdi);
    pd_expand = false;
    delta_apply(eff, &td);
    delta_apply(eff, &tdi);
}
static void cascade_pass(cdelta *eff, cctx_t *ch, int depth, bool imp) {
    for (int oi = 0; oi < nrules; oi++) {
        crule *r = &rules[rule_order[oi]];
        if (r->pel) continue;   /* o173: pseudo-element rules style the pseudo paint only */
        if (!sel_match_chain(r, ch, depth)) continue;
        delta_apply(eff, imp ? &r->di : &r->d);
        apply_raw(eff, imp ? r->rawi : r->raw);
    }
}
/* o172: build the target element's rule-defined custom properties:
   every rule matching the target (in cascade order) contributes its
   --name declarations, later ones winning. Ancestors' stores were
   built when they were styled; ad-hoc chains rebuild them here. */
static void ctx_build_cust(cctx_t *ch, int depth) {
    for (int j = 0; j < depth; j++) {
        if (ch[j].ncust > 0) continue;   /* built when this ctx was the target (or by an earlier call) */
        for (int oi = 0; oi < nrules; oi++) {
            crule *r = &rules[rule_order[oi]];
            if (r->pel) continue;   /* o173 */
            if (!r->ncust) continue;
            if (!sel_match_chain(r, ch, j + 1)) continue;
            for (int k = 0; k < r->ncust; k++)
                cust_set(ch[j].cust, ch[j].custv, &ch[j].ncust, r->cust[k], slen(r->cust[k]), r->custv[k], slen(r->custv[k]));
        }
    }
}
/* o168 cascade, o172 signature: the element is ch[depth-1] of a
   context chain (ancestors + previous siblings). Order: UA defaults
   < author normal (specificity, then source order) < inline normal
   < author !important < inline !important. Inherited properties
   still unset afterwards are taken from the parent's computed style
   (parent = enclosing element, a cdelta chain separate from ctx). */
static void style_for(cdelta *eff, cctx_t *ch, int depth, const char *inline_style, const cdelta *parent) {
    const char *tag = depth > 0 ? ch[depth - 1].s.tag : "";
    cctx_t *tgt = depth > 0 ? &ch[depth - 1] : 0;
    if (tgt && inline_style) cust_scan(inline_style, slen(inline_style), tgt->icust, tgt->icustv, &tgt->nicust);
    ctx_build_cust(ch, depth);
    g_vchain = ch; g_vdepth = depth;
    delta_init(eff);
    /* UA defaults (o168: margins in px; 16px == the old one blank line) */
    if (ci_eq(tag, "h1", 2) && !tag[2]) { eff->scale = 2; eff->bold = 1; eff->fs_l = len_spec(LU_PX, 320); eff->mart_l = len_spec(LU_PX, 160); eff->marb_l = len_spec(LU_PX, 160); }
    else if (ci_eq(tag, "h2", 2) && !tag[2]) { eff->scale = 2; eff->bold = 1; eff->fs_l = len_spec(LU_PX, 240); eff->mart_l = len_spec(LU_PX, 160); eff->marb_l = len_spec(LU_PX, 160); }
    else if ((ci_eq(tag, "h3", 2) || ci_eq(tag, "h4", 2) || ci_eq(tag, "h5", 2) || ci_eq(tag, "h6", 2)) && !tag[2]) { eff->bold = 1; eff->mart_l = len_spec(LU_PX, 160); eff->marb_l = len_spec(LU_PX, 160); }
    else if (ci_eq(tag, "p", 1) && !tag[1]) { eff->mart_l = len_spec(LU_PX, 160); eff->marb_l = len_spec(LU_PX, 160); }
    else if (ci_eq(tag, "blockquote", 10)) { eff->padl_l = len_spec(LU_PX, 320); eff->mart_l = len_spec(LU_PX, 160); eff->marb_l = len_spec(LU_PX, 160); }
    /* o179: the "b" check compares ONE char -- without the !tag[1]
       guard it also matched body/blockquote/button (run1 [EL]:
       body bold=1, every descendant inherited weight 700). */
    if ((ci_eq(tag, "b", 1) && !tag[1]) || (ci_eq(tag, "strong", 6) && !tag[6])) eff->bold = 1;
    if (ci_eq(tag, "a", 1) && !tag[1]) eff->fg = LINKC;
    /* o169: UA display defaults for the table family (author display
       declarations override these in the cascade below). UA margins
       for table cells: none (cells are flush unless styled). */
    if (ci_eq(tag, "table", 5) && !tag[5]) eff->disp = 7;
    else if (ci_eq(tag, "tr", 2) && !tag[2]) eff->disp = 8;
    else if ((ci_eq(tag, "td", 2) || ci_eq(tag, "th", 2)) && !tag[2]) eff->disp = 9;
    cascade_pass(eff, ch, depth, false);
    cdelta di_n; delta_init(&di_n);
    cdelta di_i; delta_init(&di_i);
    if (inline_style) { pd_expand = true; parse_decls(inline_style, slen(inline_style), &di_n, &di_i); pd_expand = false; }
    delta_apply(eff, &di_n);
    cascade_pass(eff, ch, depth, true);
    delta_apply(eff, &di_i);
    g_vchain = 0; g_vdepth = 0;
    /* o173: pseudo-element paint: rules ending in ::first-letter /
       ::first-line contribute only fg/bold/scale, in cascade order;
       var()-carrying pseudo declarations are counted, not expanded
       (the pseudo paint has no var environment of its own here) */
    { cdelta pd1, pd2; delta_init(&pd1); delta_init(&pd2);
      bool any1 = false, any2 = false;
      for (int oi = 0; oi < nrules; oi++) {
          crule *r = &rules[rule_order[oi]];
          if (!r->pel) continue;
          if (!sel_match_chain(r, ch, depth)) continue;
          cdelta *dst = r->pel == 1 ? &pd1 : &pd2;
          delta_apply(dst, &r->d);
          delta_apply(dst, &r->di);
          if (r->raw[0] || r->rawi[0]) txt_part_n++;
          if (r->pel == 1) any1 = true; else any2 = true;
      }
      if (any1) { eff->has_pfl = true; eff->pfl_fg = pd1.fg; eff->pfl_bold = pd1.bold; eff->pfl_scale = pd1.scale; }
      if (any2) { eff->has_pfn = true; eff->pfn_fg = pd2.fg; eff->pfn_bold = pd2.bold; eff->pfn_scale = pd2.scale; } }
    /* o178: resolve a UA/rule bold flag to its numeric weight BEFORE
       inheritance: otherwise the parent's weight (usually 400) fills
       the slot first and style_resolve's bold->700 default never
       fires (b/strong inside a normal-weight parent rendered plain;
       run1: <b> ink == plain ink, rightmost 239 == 400 row). */
    if (eff->weight == 0 && eff->bold == 1) eff->weight = 700;
    /* inheritance: fill still-unset inherited properties from parent */
    if (parent) {
        if (eff->fg == 0xFFFFFFFFu) eff->fg = parent->fg;
        if (eff->bold < 0) eff->bold = parent->bold;
        if (!eff->scale) eff->scale = parent->scale;
        if (!eff->fam) eff->fam = parent->fam;   /* o175: font-family is inherited */
        if (!eff->famname_set && parent->famname[0]) { scopy(eff->famname, parent->famname, 48); eff->famname_set = true; }   /* o179 */
        if (!eff->style) eff->style = parent->style;   /* o178 */
        if (!eff->weight) eff->weight = parent->weight; /* o178 */
        if (eff->align < 0) eff->align = parent->align;
        if (eff->lh < 0) eff->lh = parent->lh;
        /* o173: inherited text properties */
        if (eff->wsp < 0) eff->wsp = parent->wsp;
        if (eff->wbrk < 0) eff->wbrk = parent->wbrk;
        if (eff->tind_l < 0) eff->tind_l = parent->tind_l;
        if (eff->lsp_l == -1 && parent->lsp_l != -1) eff->lsp_l = parent->lsp_l;
    }
    /* display:none is derived from the cascaded display value */
    if (eff->disp == 5) eff->hide = 1;
    else if (eff->disp >= 0) eff->hide = 0;
}
/* o169: post-cascade resolution. Computes the element's font-size
   (fs_l resolves against the PARENT's fs for em/% and against the
   root fs for rem; the glyph scale follows the o41 thresholds from
   the resolved px), mirrors the resolved fs into the legacy lh field
   when line-height is relative, and fills width/height px caches for
   definite specs whose bases do not need a containing block (pure px).
   Containing-block-dependent values are resolved later in box_begin /
   box_block_open / box_block_close and stored into the box + these
   caches. Margins/paddings stay specs until then. */
/* o179: resolve a named web font against the final weight/style.
   Called at the end of style_resolve and after JS patch merges
   (fixup_write), which land after style_resolve. */
static void webface_resolve(cdelta *eff) {
    eff->webface = 0; eff->webfl = 0;
    if (eff->famname[0]) {
        int we = 0, se = 0;
        int fid = ttf_web_lookup(eff->famname, eff->weight, eff->style, &we, &se);
        if (fid >= 0) {
            eff->webface = (short)fid;
            eff->webfl = (short)((we ? 1 : 0) | (se ? 2 : 0));
        }
    }
}
/* o179: famx packs a generic family code (low byte) + a resolved
   web-font face id (bits 8..15) + exact-match bits (16 weight,
   17 style). fontm masks the exact bits off; draw_text_run
   consumes them to suppress synthetic bold/shear. */
static int famx_of(const cdelta *st) {
    if (!st) return 2;
    return (st->fam ? st->fam : 2) | ((int)st->webface << 8)
        | ((st->webfl & 1) ? 0x10000 : 0) | ((st->webfl & 2) ? 0x20000 : 0);
}
static int famx_line(int li) {
    return linefam[li] | (lineweb[li] << 8)
        | ((linewfl[li] & 1) ? 0x10000 : 0) | ((linewfl[li] & 2) ? 0x20000 : 0);
}
static int famx_seg(seg_t *s) {
    return s->fam | (s->web << 8)
        | ((s->wfl & 1) ? 0x10000 : 0) | ((s->wfl & 2) ? 0x20000 : 0);
}
static void style_resolve(cdelta *eff, int parent_fs) {
    int fs = parent_fs > 0 ? parent_fs : FS_DEFAULT;
    if (eff->fs_l >= 0) {
        int unit = (eff->fs_l >> 28) & 7, t = eff->fs_l & 0x0FFFFFFF;
        if (unit == LU_EM || unit == LU_PC) fs = t * (parent_fs > 0 ? parent_fs : FS_DEFAULT) / (unit == LU_EM ? 10 : 1000);
        else if (unit == LU_REM) fs = t * g_root_fs / 10;
        else fs = len_resolve(eff->fs_l, 0, 0, parent_fs, false);
        if (fs < 1) fs = 1;
    }
    eff->fspx = fs;
    /* o178: numeric weight defaults from the bold flag (UA bold
       elements and font-weight:bold both land here); the bold
       LEVEL (0/1/2) is derived from weight at draw time. */
    if (eff->weight == 0) eff->weight = (eff->bold == 1) ? 700 : 400;
    webface_resolve(eff);   /* o179: weight/style are final here */
    if (eff->fs_l >= 0) eff->scale = fs >= 22 ? 2 : 1;
    if (eff->lh_l >= 0) {
        int unit = (eff->lh_l >> 28) & 7, t = eff->lh_l & 0x0FFFFFFF;
        int v = -1;
        if (unit == LU_NUM) v = t * fs / 10;
        else if (unit == LU_EM) v = t * fs / 10;
        else if (unit == LU_PC) v = t * fs / 1000;
        else v = len_resolve(eff->lh_l, 0, 0, fs, false);
        if (v >= 8 && v <= 512) eff->lh = (short)v;
    }
    if (eff->w_l >= 0 && ((eff->w_l >> 28) & 7) == LU_PX) eff->width = (eff->w_l & 0x0FFFFFFF) / 10;
    if (eff->h_l >= 0 && ((eff->h_l >> 28) & 7) == LU_PX) eff->height = (eff->h_l & 0x0FFFFFFF) / 10;
    if (eff->w_l == -2) { eff->w_l = -1; eff->width = -1; }
    if (eff->h_l == -2) { eff->h_l = -1; eff->height = -1; }
    /* o173: letter-spacing resolves here (em vs the element's own
       font-size; a % value resolves against the viewport width --
       an approximation, real CSS has no % letter-spacing; the
       sentinel -2 = normal = 0) */
    if (eff->lsp_l == -2) eff->lspx = 0;
    else if (eff->lsp_l >= 0) { int v = len_resolve(eff->lsp_l, g_vp_w, -1, fs, false); eff->lspx = (short)(v < 0 ? 0 : (v > 64 ? 64 : v)); }
    else eff->lspx = 0;
}

static u8 imgfetch[3145728];
static void css_prescan(const char *doc) {
    nrules = 0;
    int pooln = 0;
    const char *p = doc;
    int hits = 0;
    while (*p && hits < 32) {
        /* find '<' */
        while (*p && *p != '<') p++;
        if (!*p) break;
        if (ci_n_eq(p + 1, "style")) {
            const char *gt = p;
            while (*gt && *gt != '>') gt++;
            if (!*gt) break;
            const char *body = gt + 1;
            const char *end = body;
            while (*end && !ci_n_eq(end, "</style")) end++;
            int n = (int)(end - body);
            hits++;
            if (pooln + n < CSS_POOL) { for (int i = 0; i < n; i++) css_pool[pooln++] = body[i]; css_pool[pooln++] = '\n'; }
            p = *end ? end + 7 : end;
            continue;
        }
        if (ci_n_eq(p + 1, "link")) {
            char tag[512]; int ti = 0;
            const char *q = p + 1;
            while (*q && *q != '>' && ti < 500) tag[ti++] = *q++;
            tag[ti] = 0;
            /* search rel=stylesheet + href= */
            char rel[64] = "", href[256] = "";
            for (int i = 0; tag[i]; i++) {
                if (ci_n_eq(tag + i, "rel=")) {
                    int j = i + 4; if (tag[j] == '"' || tag[j] == '\'') j++;
                    int k = 0; while (tag[j] && tag[j] != '"' && tag[j] != '\'' && tag[j] != ' ' && k < 62) rel[k++] = tag[j++];
                    rel[k] = 0;
                }
                if (ci_n_eq(tag + i, "href=")) {
                    int j = i + 5; if (tag[j] == '"' || tag[j] == '\'') j++;
                    int k = 0; while (tag[j] && tag[j] != '"' && tag[j] != '\'' && tag[j] != ' ' && k < 254) href[k++] = tag[j++];
                    href[k] = 0;
                }
            }
            if (href[0] && ci_n_eq(rel, "stylesheet")) { hits++;
                char full[512]; resolve_url(cur_url, href, full, 512);
                u32 n = fetch_binary(full, imgfetch, CSS_POOL);
                if (n) {
                    if (pooln + (int)n < CSS_POOL) { for (u32 i = 0; i < n; i++) css_pool[pooln++] = (char)imgfetch[i]; css_pool[pooln++] = '\n'; }
                    serial_text("[CSS] external "); serial_text(full); serial_text("\r\n");
                }
            }
            p = q;
            continue;
        }
        p++;
    }
    css_pool[pooln] = 0;
    media_vw = g_media_cols > 0 ? g_media_cols * 8 : 800;   /* o172: @media width basis (root content width; 800 until the first layout measures it) */
    css_parse_block(css_pool, pooln);
    serial_text("[CSS] rules "); serial_hex32((u32)nrules); serial_text(" pool "); serial_hex32((u32)pooln); serial_text("\r\n");
}

/* ---------------- entities ---------------- */
typedef struct { const char *name; u32 cp; } ent_t;
static const ent_t ENTS[] = {
    {"amp", 38}, {"lt", 60}, {"gt", 62}, {"quot", 34}, {"apos", 39}, {"nbsp", 160},
    {"copy", 169}, {"reg", 174}, {"hellip", 8230}, {"mdash", 8212}, {"ndash", 8211},
    {"lsquo", 8216}, {"rsquo", 8217}, {"ldquo", 8220}, {"rdquo", 8221}, {"sbquo", 8218},
    {"laquo", 171}, {"raquo", 187}, {"middot", 183}, {"bull", 8226}, {"dagger", 8224},
    {"permil", 8240}, {"prime", 8242}, {"trade", 8482}, {"euro", 8364}, {"pound", 163},
    {"yen", 165}, {"cent", 162}, {"curren", 164}, {"deg", 176}, {"plusmn", 177},
    {"times", 215}, {"divide", 247}, {"minus", 8722}, {"le", 8804}, {"ge", 8805},
    {"ne", 8800}, {"approx", 8776}, {"infin", 8734}, {"sum", 8721}, {"radic", 8730},
    {"alpha", 945}, {"beta", 946}, {"gamma", 947}, {"delta", 948}, {"pi", 960},
    {"lambda", 955}, {"mu", 956}, {"omega", 969}, {"larr", 8592}, {"uarr", 8593},
    {"rarr", 8594}, {"darr", 8595}, {"harr", 8596}, {"sect", 167}, {"para", 182},
    {"brvbar", 166}, {"uml", 168}, {"ordf", 170}, {"ordm", 186}, {"iexcl", 161},
    {"iquest", 191}, {"szlig", 223}, {"agrave", 224}, {"eacute", 233}, {"ccedil", 231},
    {"ntilde", 241}, {"auml", 228}, {"ouml", 246}, {"uuml", 252}, {0, 0}
};
static int decode_entity(const char *s, u32 *cp) {
    if (s[1] == '#') {
        if (s[2] == 'x' || s[2] == 'X') {
            u32 v = 0; int i = 3; bool any = false;
            while (hexv(s[i]) >= 0) { v = v * 16 + (u32)hexv(s[i]); i++; any = true; }
            if (any && s[i] == ';') { *cp = v; return i + 1; }
            return 0;
        }
        u32 v = 0; int i = 2; bool any = false;
        while (s[i] >= '0' && s[i] <= '9') { v = v * 10 + (u32)(s[i] - '0'); i++; any = true; }
        if (any && s[i] == ';') { *cp = v; return i + 1; }
        return 0;
    }
    char name[16]; int i = 1;
    while (s[i] && s[i] != ';' && i < 15) { name[i - 1] = s[i]; i++; }
    if (s[i] != ';') return 0;
    name[i - 1] = 0;
    for (int j = 0; ENTS[j].name; j++) {
        if (ci_eq(name, ENTS[j].name, slen(ENTS[j].name)) && (int)slen(name) == slen(ENTS[j].name)) { *cp = ENTS[j].cp; return i + 1; }
    }
    return 0;
}

/* ---------------- layout ---------------- */
typedef struct { char tag[14]; cdelta st; bool is_block; short elidx; short patch_idx; bool txt_done; short boxidx; int fspx; bool fln_done; bool pfl_done; } selem_t;   /* o173: fln_done/pfl_done = ::first-line / ::first-letter already painted */
static selem_t sstack[40];
static int ssp;
static int cur_line;
static int pend_indent, pend_indent_box;   /* o173: text-indent armed for the next content line (px / owning box) */
static bool pending_space;
static int cols_w;
/* ---------------- o168: box tree ----------------
 * Every element that goes through the generic style path gets a box.
 * Block boxes are laid out in normal flow; their vertical geometry is
 * materialized through the existing line stream (margin/padding/border
 * become spacer lines), so box y/h always agree with what is rendered.
 * Inline boxes get their geometry in a post-pass from the element's
 * line span. Static pool, no recursion. */
#define MAXBOX 1024
typedef struct {
    short elidx;               /* els[] index or -1 */
    short parent;              /* containing block box or -1 */
    char tag[14];
    int x, y, w, h;            /* border box */
    int cx, cy, cw, ch;        /* content box */
    short mt, mr, mb, ml;      /* effective margins (px) */
    short bw;                  /* effective border width (0 unless style set) */
    u32 bc;                    /* border color (resolved) */
    short bstyle;
    u8 is_block;
    short disp;                /* computed display value (cdelta encoding) */
    short line0, line1;
    short bcol0, bcol1;        /* o170: byte range of an inline element's content on its line, -1 = unknown */
    short bx0;                 /* o170: line byte length at the moment this box began */
    int xoff;                  /* o170: exact content x for inline elements inside cells/items, -1 = derive */
    int def_h;                 /* o169: definite content height from height/min/max, -1 = auto */
    /* o171: positioning / stacking / overflow */
    short pos;                 /* computed position: 0 static 1 relative 2 absolute 3 fixed (sticky stored as 4, laid out static) */
    int zord;                  /* effective stacking order (z-index when set & positioned, else 0) */
    short ovf;                 /* computed overflow: 0 visible 1 hidden 2 scroll 3 auto */
    int poff_t, poff_r, poff_b, poff_l; /* insets resolved at box_begin vs the parent box, -1 = unset/auto */
    int visx, visy;            /* visual border-box origin (relative shift / abs anchor applied) */
    int pos_sx, pos_sy;        /* static position: where the box would sit in flow */
    short flt, clr;            /* o173: computed float / clear (cdelta encoding) */
    short deferred_ctx;        /* created inside the pass-2 reparse of a deferred subtree */
    short pos_done;            /* pos_finalize already ran */
    int sub_hi;                /* subtree box range end (pass-2 boxes), -1 = unknown */
} box_t;
static box_t boxes[MAXBOX];
static int nboxes;
static int page_y;             /* running page height in px */
/* o169: table shared-line globals (the table state proper lives with
   the box machinery below; the line stream up here needs these) */
static bool in_cell;           /* a table cell is being laid out */
static int cur_cell_bcol;      /* cell content column on shared lines */
static int cl_line = -1, cl_bcol = -1, cl_base;  /* o173: shared-line own-column latch */
static int tbl_row_cx, tbl_row_cy, tbl_row_top_y, tbl_shared_end;
static int diag_budget;        /* [LAYOUT]/[BOX] dumps left for this navigation */
static int flex_deg, grid_deg; /* display:flex/grid degraded-to-block counters */
static int flex_part;          /* o170: flex features requested but not honored (partial) */
static int flex_used;          /* o170: flex containers actually laid out this page */
/* o171: per-line render state, reset by every layout() */
static u8 linepos_arr[MAXL];   /* 0 = flow line, 1 = absolute subtree line, 2 = fixed subtree line */
static short lineclip_arr[MAXL]; /* page-px right clip edge for the line's text, -1 = none */
static u8 linehide_arr[MAXL];  /* 1 = line hidden by an overflow clip */
/* o171: deferred out-of-flow subtrees (absolute/fixed). Pass 1 records
   them and skips their content; after the main stream is flushed, a
   second pass reparses each snapshot in a fake parent frame so the
   subtree's boxes/lines land consecutively and can be re-anchored as
   one unit by pos_finalize. */
#define POSQ_MAX 16
#define POSSNAP_CAP 3072
typedef struct {
    char snap[POSSNAP_CAP];    /* "<tag ...>inner</tag>" rebuilt element */
    cdelta pst;                /* enclosing element's computed style at defer time */
    int pbox;                  /* nearest block ancestor box index */
    int sx, sy;                /* static position estimate (page px) */
    int box;                   /* root box of the reparsed subtree, -1 */
} posent_t;
static posent_t posq[POSQ_MAX];
static int nposq;
static bool pos_reparse;       /* inside the second pass */
static int pos_part;           /* positioned features requested but degraded to flow */
static int pos_rel_n, pos_abs_n, pos_fix_n, pos_stky_n, pos_clip_n;
static int pos_cur_sx, pos_cur_sy;
static bool pos_entry_taken;
/* ---------------- o173: grid + float state ------------------------
 * Declared here (before emit_text and the box machinery) because
 * the text stream consults the active float. The gd lifecycle
 * functions live with the flex machinery further down; the state
 * layout mirrors fxs_t: a container is planned at begin (prescan +
 * finalize), items are then placed from the plan onto shared lines
 * using the same in_cell / tbl_row_cx / tbl_shared_end globals the
 * table and flex code use. */
#define MAXGITEM 32
#define MAXGCOL 16
#define MAXGROW 32
#define GD_DEPTH 4
typedef struct {
    bool is_text;              /* anonymous item (bare text run) */
    int measure;               /* max-content width estimate (px) */
    int wspec, hspec;          /* resolved width/height in px, -1 = auto */
    int ml, mr, mt, mb;        /* resolved margins */
    int pl, pr, pt, pb, bw;    /* resolved padding / border width */
    int minw, maxw, minh, maxh;
    short self;                /* align-self resolved at prescan (falign encoding) */
    int cs, ce, rs, re;        /* raw placement: start/end (line >= 1, -1 auto, <= -2 = span N) */
    int col, row, cspan, rspan; /* final placement */
    int x, cw;                 /* final content-box x / width */
    int defh;                  /* definite content height from the plan, -1 = auto */
    int box;                   /* laid-out box index, -1 until begun */
} gditem_t;
typedef struct {
    bool active;
    int cont_box;
    int ncol;
    int colw[MAXGCOL];         /* column track widths (border-box extent) */
    int nrowdef;
    int rowspec[MAXGROW];      /* definite row track heights, -1 = by content */
    int gap_r, gap_c;
    int jitems;                /* justify-items: 0 stretch, 1 start, 2 center, 3 end */
    int align;                 /* align-items (falign encoding): 0 stretch, 1 start, 2 center, 3 end */
    gditem_t items[MAXGITEM];
    int n_items, next_item, matched, overflow, part;
    int cur_item_box, cur_item_plan;
    int cur_row, line_start_line, shared_end, line_top, line_cross;
    int row_top[MAXGROW];      /* first-visit top y per row, -1 = unvisited */
    int line_items[MAXGITEM]; int line_plans[MAXGITEM]; int n_line_items;
    int cont_cx, cont_cw, cont_cy, cont_defh;
    cdelta cst;                /* container computed style */
    bool saved_incell; int saved_cx, saved_end, saved_bcol;
} gds_t;
static gds_t gds[GD_DEPTH];
static int gdsp;
static int grid_used, grid_part;   /* containers laid out / features approximated */
static int pend_grid_cont, pend_gd_item;   /* box_begin dispatch outcomes */
/* float state: at most one active float per page (a second float
   ends the first one's scope, counted). The float lays out on
   shared lines against its containing block; at seal time the
   stream rewinds onto the float's first line so following content
   shares those lines until it passes the float's bottom, the
   parent block closes, or a clear pushes it below. */
typedef struct {
    bool act, sealed;
    int side;                  /* 1 left, 2 right */
    int box, parent_box;
    int x0, x1, bot;           /* border-box extent / bottom (page px) */
    int fl0, fy, band_end, bcol;
    bool saved_incell; int saved_cx, saved_end, saved_bcol;
} flt_t;
static flt_t flt;
static int pend_flt;           /* box_begin dispatch outcome: 0 none, 1 left, 2 right */
static int flt_n, clr_n, flt_part;
static int tov_n, lsp_n, ws_n;   /* text-item accounting for the [TXT] line */
static const char *g_box_content;   /* inner HTML of the element box_begin is creating (float measuring) */
static void gd_container_begin(const char *content, int bi, const cdelta *st);
static void gd_item_begin(int bi, const cdelta *st);
static void gd_item_end(int bi);
static void gd_container_end(int bi);
static void gd_text_run(gds_t *G, const char *tbuf, int o);
static void float_begin(int bi, const cdelta *st);
static void float_seal(void);
static void float_close_scope(void);
static void flt_clear_check(const cdelta *st);
static int fx_measure(const char *p, const char *tag, const cdelta *par, int cbw, int depth);   /* o170 definition, fwd for float measuring */
static int cur_link;         /* link index or -1 */
static char cur_href[256];
static int pre_mode, in_title;
static char skip_tag[12];
static int skipping;
static char list_prefix[8];
static int textarea_mode;
static int in_select;

static bool tag_eq(const char *t, const char *name) { return ci_eq(t, name, slen(name)) && (int)slen(t) == slen(name); }
static bool is_block_tag(const char *t) {
    static const char *B[] = {"p","div","section","article","header","footer","main","nav","aside","h1","h2","h3","h4","h5","h6","ul","ol","li","table","tr","thead","tbody","tfoot","blockquote","pre","form","fieldset","figure","figcaption","address","hr","body","html","dl","dt","dd","center",0};
    for (int i = 0; B[i]; i++) if (tag_eq(t, B[i])) return true;
    return false;
}
static bool is_styled_inline(const char *t) {
    static const char *I[] = {"a","b","strong","i","em","span","font","u","s","small","sub","sup","code","abbr","mark","cite","q","button","label",0};
    for (int i = 0; I[i]; i++) if (tag_eq(t, I[i])) return true;
    return false;
}
static const cdelta *eff_style(void) { return ssp > 0 ? &sstack[ssp - 1].st : 0; }
static const cdelta *block_style(void) {
    for (int i = ssp - 1; i >= 0; i--) if (sstack[i].is_block) return &sstack[i].st;
    return 0;
}
static int box_bw(const cdelta *st) { return (st->bstyle == 1 && st->bw > 0) ? st->bw : 0; }
static const box_t *inner_block_box(void) {
    for (int i = ssp - 1; i >= 0; i--) if (sstack[i].is_block && sstack[i].boxidx >= 0) return &boxes[sstack[i].boxidx];
    return 0;
}
static int cur_content_x(void) {
    const box_t *b = inner_block_box();
    return b ? b->cx : 0;
}
static void flush_line(void) {
    if (cur_line >= MAXL) return;
    const cdelta *bs = block_style();
    line_y[cur_line] = (u32)page_y;
    linelen[cur_line] = slen(lines[cur_line]);
    linebg[cur_line] = (bs && bs->bg != 0xFFFFFFFFu) ? bs->bg : page_bg;
    linealign[cur_line] = (bs && bs->align >= 0) ? (u8)bs->align : 0;
    /* o175: the line carries its block's computed font size; the
       line height is the true px size unless line-height says so */
    { int bfs = (bs && bs->fspx > 0) ? bs->fspx : FS_DEFAULT; if (bfs > 4096) bfs = 4096; linefs[cur_line] = (u16)bfs; }
    { int nh = (bs && bs->lh > 0) ? bs->lh : font_lineheight(linefs[cur_line]);
      /* o169: on a shared table line a later cell must not shrink the
         height an earlier cell established */
      if (in_cell && cur_line < tbl_shared_end && lineh[cur_line] > nh) nh = lineh[cur_line];
      lineh[cur_line] = (u16)nh; }
    linex[cur_line] = (short)(in_cell ? tbl_row_cx : cur_content_x());
    /* o173: text-indent shifts the block's first content line */
    if (!in_cell && pend_indent > 0) linex[cur_line] = (short)(linex[cur_line] + pend_indent);
    pend_indent = 0; pend_indent_box = -1;
    linels[cur_line] = (bs && bs->lspx > 0) ? bs->lspx : 0;
    /* o178: the line carries its block's family/italic; spans that
       deviate get own-draw segs (see line_append) */
    linefam[cur_line] = (bs && bs->fam) ? (u8)bs->fam : 2;
    lineital[cur_line] = (bs && (bs->style == 2 || bs->style == 3)) ? 1 : 0;
    lineweb[cur_line] = (bs) ? (u8)bs->webface : 0;   /* o179 */
    linewfl[cur_line] = (bs) ? (u8)bs->webfl : 0;
    lineimg[cur_line] = -1; linevid[cur_line] = -1; linectl[cur_line] = -1;
    /* o173: every open block's first line is now complete */
    for (int i = 0; i < ssp; i++) if (sstack[i].is_block) sstack[i].fln_done = true;
    page_y += lineh[cur_line];
    if (cur_line < MAXL - 1) cur_line++;
    lines[cur_line][0] = 0; linelen[cur_line] = 0;
    pending_space = false;
}
static void flush_if_content(void) {
    if (cur_line < MAXL && (slen(lines[cur_line]) > 0 || lineimg[cur_line] >= 0)) flush_line();
}
/* o168: vertical space (block margin/padding/border) materialized as
   a spacer line of arbitrary px height inside the line stream. This
   replaces the old blank-line quantization (margins could only be
   whole 16px lines, and at most two). */
static void spacer_line(int px, u32 bg) {
    if (px <= 0 || cur_line >= MAXL) return;
    if (in_cell) return;              /* o169: shared table lines must not advance */
    if (linelen[cur_line] > 0 || lineimg[cur_line] >= 0) flush_line();
    if (cur_line >= MAXL) return;
    lines[cur_line][0] = 0; linelen[cur_line] = 0;
    linebg[cur_line] = bg; linealign[cur_line] = 0; linefs[cur_line] = FS_DEFAULT;
    linefam[cur_line] = 2; lineital[cur_line] = 0; lineweb[cur_line] = 0; linewfl[cur_line] = 0;   /* o178/o179 */
    lineh[cur_line] = (u16)px; lineimg[cur_line] = -1; linevid[cur_line] = -1; linectl[cur_line] = -1; linels[cur_line] = 0;
    linex[cur_line] = (short)cur_content_x();
    line_y[cur_line] = (u32)page_y;
    page_y += px;
    if (cur_line < MAXL - 1) cur_line++;
    lines[cur_line][0] = 0; linelen[cur_line] = 0; lineimg[cur_line] = -1; linevid[cur_line] = -1; linectl[cur_line] = -1;
    pending_space = false;
}
static void add_seg(int c0, int c1, int link, u32 color, u8 bold, u8 fam, u8 ital, u8 web, u8 wfl) {
    if (c1 <= c0 || nsegs >= MAXSEG) return;
    segs[nsegs].line = (short)cur_line;
    segs[nsegs].c0 = (short)c0; segs[nsegs].c1 = (short)c1;
    segs[nsegs].link = (short)link; segs[nsegs].color = color; segs[nsegs].bold = bold;
    segs[nsegs].fam = fam; segs[nsegs].ital = ital;
    segs[nsegs].web = web; segs[nsegs].wfl = wfl;
    nsegs++;
}
/* o173: the block element that owns the current line for
   ::first-line / ::first-letter purposes (nearest open block) */
static selem_t *txt_pseudo_elem(void) {
    for (int i = ssp - 1; i >= 0; i--) if (sstack[i].is_block) return &sstack[i];
    return 0;
}
static void line_append(const char *chunk, int n, int *col) {
    char *L = lines[cur_line];
    int pos = slen(L);
    const cdelta *es = eff_style();
    u32 color = (es && es->fg != 0xFFFFFFFFu) ? es->fg : 0;
    /* o178: bold level from the numeric weight; fam/ital ride the
       seg. The seg is created when this run deviates from the
       block (line) family/italic, so the renderer can own-draw it. */
    u8 bold = 0;
    if (es && es->weight >= 700) bold = 2;
    else if (es && es->weight >= 500) bold = 1;
    u8 fam = (es && es->fam) ? (u8)es->fam : 2;
    u8 ital = (es && (es->style == 2 || es->style == 3)) ? 1 : 0;
    u8 web = (es) ? (u8)es->webface : 0;   /* o179 */
    u8 wfl = (es) ? (u8)es->webfl : 0;
    int lfam = 2, lital = 0, lweb = 0, lwfl = 0;
    { const cdelta *bs2 = block_style(); if (bs2) { if (bs2->fam) lfam = bs2->fam; if (bs2->style == 2 || bs2->style == 3) lital = 1; lweb = bs2->webface; lwfl = bs2->webfl; } }
    int start = pos;
    for (int i = 0; i < n && pos < LINEBYTES - 5; i++) L[pos++] = chunk[i];
    L[pos] = 0;
    if (cur_link >= 0) {
        if (links[cur_link].line != cur_line) { links[cur_link].line = (short)cur_line; links[cur_link].c0 = (short)start; }
        links[cur_link].c1 = (short)pos;
    }
    /* Segments are an overlay for deviations only (link, explicit
       color, bold); plain runs are covered by the renderer's base
       pass. Allocating one per word exhausted MAXSEG on long pages
       and silently dropped later links/styling. */
    if (cur_link >= 0 || color != 0 || bold || fam != lfam || ital != lital || web != lweb || wfl != lwfl) add_seg(start, pos, cur_link, color, bold, fam, ital, web, wfl);
    /* o173: ::first-line / ::first-letter paint rides the seg
       channel. Shared-line contexts (table cells / flex / grid
       items) are skipped: a shared line is not one block's first
       line. fg==0 is encoded as 1 (near-black) because a seg color
       of 0 reads as "unset" in the renderer. */
    if (!in_cell) {
        selem_t *pe = txt_pseudo_elem();
        if (pe) {
            if (pe->st.has_pfn && !pe->fln_done && (pe->st.pfn_fg != 0xFFFFFFFFu || pe->st.pfn_bold == 1)) {
                u32 pc = pe->st.pfn_fg;
                if (pc == 0xFFFFFFFFu) pc = 0; else if (pc == 0) pc = 1;
                add_seg(start, pos, -1, pc, pe->st.pfn_bold == 1 ? 2 : 0, (u8)(pe->st.fam ? pe->st.fam : 2), (pe->st.style == 2 || pe->st.style == 3) ? 1 : 0, (u8)pe->st.webface, (u8)pe->st.webfl);
            }
            if (pe->st.has_pfl && !pe->pfl_done && (pe->st.pfl_fg != 0xFFFFFFFFu || pe->st.pfl_bold == 1)) {
                for (int k = 0; k < n; k++) {
                    if (chunk[k] == ' ' || chunk[k] == '\t' || chunk[k] == '\n' || chunk[k] == '\r') continue;
                    int adv = 1; utf8_at(chunk + k, &adv);
                    u32 pc = pe->st.pfl_fg;
                    if (pc == 0xFFFFFFFFu) pc = 0; else if (pc == 0) pc = 1;
                    add_seg(start + k, start + k + adv, -1, pc, pe->st.pfl_bold == 1 ? 2 : 0, (u8)(pe->st.fam ? pe->st.fam : 2), (pe->st.style == 2 || pe->st.style == 3) ? 1 : 0, (u8)pe->st.webface, (u8)pe->st.webfl);
                    pe->pfl_done = true;
                    break;
                }
            }
        }
    }
    *col += str_cols(chunk, n);
}
static void emit_text(const char *s, int n) {
    /* O41-3b: inside an element whose text was replaced by JS, swallow
       the original content (the replacement is emitted at close). */
    if (!emitting_patch) {
        for (int i = ssp - 1; i >= 0; i--)
            if (sstack[i].patch_idx >= 0 && patches[sstack[i].patch_idx].has_text) return;
    }
    /* capture text into the registry for all open elements */
    for (int i = 0; i < ssp; i++) {
        int ei = sstack[i].elidx;
        if (ei < 0) continue;
        char *t = els[ei].text;
        int tl = slen(t);
        for (int k = 0; k < n && tl < 220; k++) {
            char c = s[k];
            if (c == '\r' || c == '\n' || c == '\t') c = ' ';
            if (c == ' ' && (tl == 0 || t[tl - 1] == ' ')) continue;
            t[tl++] = c;
        }
        t[tl] = 0;
    }
    /* o173: the effective white-space / word-break of the innermost
       open element drives this text run */
    int ws = -1, wbrk = 0;
    { const cdelta *es3 = eff_style(); if (es3) { ws = es3->wsp; if (es3->wbrk > 0) wbrk = es3->wbrk; } }
    /* o175: this run's font size in px; wrap budgets below are
       converted from base columns (8px) into this run's own
       columns (a column is rfs/2 px). At 16px this is identity. */
    int rfs = FS_DEFAULT;
    { const cdelta *es4 = eff_style(); if (es4 && es4->fspx > 0) rfs = es4->fspx; }
    if (pre_mode || ws == 2 || ws == 3) {
        if (ws == 3 && !pre_mode) txt_part_n++;   /* o173: pre-wrap approximated by pre (spaces kept, no soft wrap) */
        int i = 0, col = str_cols(lines[cur_line], slen(lines[cur_line]));
        while (i < n) {
            if (s[i] == '\n') { flush_line(); col = 0; i++; continue; }
            int j = i;
            while (j < n && s[j] != '\n' && (col + str_cols(s + i, j - i + 1)) <= (cols_w + 30) * 16 / rfs) j++;   /* o175: own columns */
            if (j == i) j = i + 1;
            line_append(s + i, j - i, &col);
            i = j;
        }
        return;
    }
    int i = 0;
    while (i < n) {
        if (s[i] == '\n' && ws == 4) { flush_line(); pending_space = false; i++; continue; }   /* o173: pre-line keeps hard breaks, collapses spaces */
        if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') { pending_space = true; i++; continue; }
        int j = i;
        while (j < n && s[j] != ' ' && s[j] != '\t' && s[j] != '\n' && s[j] != '\r') j++;
        int wlen = j - i;
        int wcol = str_cols(s + i, wlen);
        /* o168: wrap at the innermost block box's content width; the
           indent itself is no longer padded into the line bytes, the
           renderer offsets the line by the box's content x (linex). */
        int wrap = cols_w;
        { const box_t *bb = inner_block_box(); if (bb && bb->cw >= 64) { wrap = bb->cw / 8; if (wrap > cols_w) wrap = cols_w; } }
        if (wrap < 8) wrap = 8;
        /* o173: beside an active float the wrap width narrows (the
           byte-column offset rides cur_cell_bcol); a block's first
           line also loses its text-indent; nowrap disables wrapping
           outright (the 208-byte line buffer stays the hard cap) */
        if (flt.act && flt.sealed && page_y < flt.bot) {
            if (flt.side == 1) { int w2 = wrap - flt.bcol; if (w2 >= 8) wrap = w2; }
            else { int fw2 = (flt.x0 - cur_content_x()) / 8; if (fw2 >= 8 && fw2 < wrap) wrap = fw2; }
        }
        if (pend_indent > 0) { int w2 = wrap - pend_indent / 8; if (w2 >= 8) wrap = w2; }
        if (ws == 1) wrap = 4096;
        /* o175: wrap budget in this run's own columns; the
           comparisons below all count own columns, so this one
           conversion keeps them exact at any font size */
        wrap = wrap * 16 / rfs; if (wrap < 1) wrap = 1;
        /* o169: inside a table cell, pad the shared line out to this
           cell's column and measure the position relative to the
           cell, so sibling cells never disturb each other's wrap */
        /* o173: once the stream passes the float's bottom, shared
           lines return to the full width */
        if (in_cell && flt.act && flt.sealed && page_y >= flt.bot) cur_cell_bcol = 0;
        if (in_cell) { char *L = lines[cur_line]; int pos = slen(L); while (pos < cur_cell_bcol && pos < LINEBYTES - 5) L[pos++] = ' '; L[pos] = 0; }
        int linecols = str_cols(lines[cur_line], slen(lines[cur_line]));
        int linecol;
        if (in_cell) {
            /* o173: measure this item's own columns from where it
               started writing on the shared line, not from the line
               start. An explicitly placed grid item can sit at a
               lower column than a sibling parsed earlier (e.g.
               grid-column:3 after an auto item landed in column 4);
               the sibling's text then extends past this item's bcol
               and the old (linecols - bcol) measure mistook it for
               this item's own overflow, flushing the shared line and
               inflating the item (and its row) by a phantom line.
               Monotonic contexts (tables, flex, auto placement) have
               linecols <= bcol at latch time, so cl_base == bcol and
               behavior is unchanged there. */
            if (cl_line != cur_line || cl_bcol != cur_cell_bcol) {
                cl_line = cur_line; cl_bcol = cur_cell_bcol;
                cl_base = linecols > cur_cell_bcol ? linecols : cur_cell_bcol;
            }
            linecol = linecols - cl_base;
        } else linecol = linecols;
        if (linecol < 0) linecol = 0;
        bool needsp = pending_space && linecol > 0;
        /* o173: word-break:break-all -- a word that does not fit the
           rest of the line fills it instead of moving wholesale */
        if (wbrk == 1 && linecol > 0 && wcol <= wrap && linecol + (needsp ? 1 : 0) + wcol > wrap) {
            if (needsp) { int dummy = 0; line_append(" ", 1, &dummy); }
            int room = wrap - linecol - (needsp ? 1 : 0);
            int k = i, c2 = 0;
            while (k < j) { int adv = 1; utf8_at(s + k, &adv); int cc = (adv >= 3) ? 2 : 1; if (c2 + cc > room) break; int dummy = 0; line_append(s + k, adv, &dummy); c2 += cc; k += adv; }
            if (k > i) {
                flush_line();
                i = k; wlen = j - i; wcol = str_cols(s + i, wlen); linecol = 0; needsp = false;
                if (wlen == 0) { pending_space = false; i = j; continue; }
            }
        }
        if (linecol + (needsp ? 1 : 0) + wcol > wrap && linecol > 0) { flush_line(); linecol = 0; needsp = false; }
        int col = linecol;
        if (needsp) { int dummy = 0; line_append(" ", 1, &dummy); col++; }
        if (wcol > wrap) {
            int k = i;
            int c2 = col;
            while (k < j) {
                int adv = 1; utf8_at(s + k, &adv);
                int cc = (adv >= 3) ? 2 : 1;
                if (c2 + cc > wrap && c2 > 0) { flush_line(); c2 = 0; }
                int dummy = 0; line_append(s + k, adv, &dummy);
                c2 += cc; k += adv;
            }
        } else {
            int dummy = 0; line_append(s + i, wlen, &dummy);
        }
        pending_space = false;
        i = j;
    }
}
static bool get_attr(const char *raw, const char *name, char *out, int cap) {
    int nl = slen(name);
    for (int i = 0; raw[i]; i++) {
        if ((i == 0 || raw[i - 1] == ' ' || raw[i - 1] == '\t' || raw[i - 1] == '\n') && ci_n_eq(raw + i, name) && raw[i + nl] == '=') {
            int j = i + nl + 1;
            if (raw[j] == '"' || raw[j] == '\'') {
                char q = raw[j]; j++;
                int k = 0;
                while (raw[j] && raw[j] != q && k < cap - 1) out[k++] = raw[j++];
                out[k] = 0;
                return true;
            }
            int k = 0;
            while (raw[j] && raw[j] != ' ' && raw[j] != '>' && k < cap - 1) out[k++] = raw[j++];
            out[k] = 0;
            return true;
        }
    }
    return false;
}
/* o187: valueless-attribute probe (get_attr needs name=). The name
 * must end at '=', whitespace, '>' or '/' so "downloadx" never matches. */
static bool has_attr(const char *raw, const char *name) {
    int nl = slen(name);
    for (int i = 0; raw[i]; i++) {
        if ((i == 0 || raw[i - 1] == ' ' || raw[i - 1] == '\t' || raw[i - 1] == '\n') && ci_n_eq(raw + i, name)) {
            char nx = raw[i + nl];
            if (nx == '=' || nx == ' ' || nx == '\t' || nx == '>' || nx == '/' || nx == 0) return true;
        }
    }
    return false;
}
/* ================= o192: MJPEG <video> =================
 * Row-level video surface: a <video> element owns one vids[] slot
 * with a front/back decoded-frame pair (its own buffers -- bimgs has
 * only 10 slots shared with static images and must not be crowded
 * out). do_video() registers the element, opens a line of height dh
 * and submits the stream (non-blocking); browser_video_pump() runs
 * from browser_tick, decodes at most one pending frame per beat
 * (img_decode is ~1.25 s under TCG) and swaps it to the front, then
 * asks for a redraw via the media dirty flag. Clicking the video
 * toggles pause/resume (no JS media API until o193). */
#define VID_MAX 2
typedef struct {
    bool used;
    int tag;            /* media tag, -1 = no stream */
    int elidx;          /* els[] index, -1 = none */
    int line;           /* frame line */
    int dw, dh;         /* display size */
    img_t front, back;  /* decoded frames (front = displayed) */
    bool has_front;
    bool paused;
    u32 seq;            /* frames decoded */
    u32 dropped;        /* frames that failed to decode */
    bool ended;         /* o193: finite stream finished (FIN seen) */
    bool error;         /* o193: stream failed (error event fired) */
    bool controls;      /* o193: <video controls> */
    int ctl_line;       /* o193: control-bar line, -1 = none */
    bool ctl_drawn;     /* o193: control bar painted at least once */
    char url[512];      /* o193: resolved stream URL (replay / src) */
} vid_t;
static vid_t vids[VID_MAX];
static bool vid_dirty;
extern void js_lock(void);
extern void js_unlock(void);

static u32 vid_fnv1a(const u8 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static void do_video(const char *rawtag) {
    char src[300];
    if (!get_attr(rawtag, "src", src, 300) || !src[0]) { emit_text("[video] ", 8); return; }
    int vi = -1;
    for (int i = 0; i < VID_MAX; i++) if (!vids[i].used) { vi = i; break; }
    if (vi < 0) { emit_text("[video] ", 8); return; }
    char full[512]; resolve_url(cur_url, src, full, 512);
    int tag = net_media_submit(full);
    if (tag < 0) { emit_text("[video] ", 8); return; }
    flush_if_content();
    vid_t *v = &vids[vi];
    img_release(&v->front); img_release(&v->back);
    v->used = true; v->tag = tag; v->line = cur_line;
    v->front.px = 0; v->front.w = 0; v->front.h = 0;
    v->back.px = 0; v->back.w = 0; v->back.h = 0;
    v->has_front = false; v->paused = false; v->seq = 0; v->dropped = 0;
    v->ended = false; v->error = false; v->ctl_line = -1; v->ctl_drawn = false;
    v->controls = has_attr(rawtag, "controls");
    scopy(v->url, full, 512);
    int dw = 320, dh = 240;
    char wbuf[16], hbuf[16];
    if (get_attr(rawtag, "width", wbuf, 16)) { int wv = atoi_s(wbuf, slen(wbuf)); if (wv > 0) dw = wv; }
    if (get_attr(rawtag, "height", hbuf, 16)) { int hv = atoi_s(hbuf, slen(hbuf)); if (hv > 0) dh = hv; }
    if (dw > 816) dw = 816; if (dh > 480) dh = 480;
    if (dw < 1) dw = 1; if (dh < 1) dh = 1;
    v->dw = dw; v->dh = dh;
    int elidx = -1;
    if (nels < MAXEL) {
        elidx = nels++;
        char cls[128] = "", id[64] = "";
        get_attr(rawtag, "class", cls, 128);
        get_attr(rawtag, "id", id, 64);
        scopy(els[elidx].id, id, 48);
        scopy(els[elidx].tag, "video", 14);
        scopy(els[elidx].cls, cls, 96);
        els[elidx].onclick[0] = 0;
        get_attr(rawtag, "onclick", els[elidx].onclick, 192);
        els[elidx].line0 = (short)cur_line; els[elidx].line1 = (short)cur_line;
        els[elidx].text[0] = 0;
        els[elidx].box = -1;
        els[elidx].link = -1;
        els[elidx].nat = 1;
        scopy(els[elidx].at_name[0], "src", 20); scopy(els[elidx].at_val[0], src, 48);
        els[elidx].cix = -1; els[elidx].tix = -1;
        delta_init(&els[elidx].st);
    } else el_over_n++;
    v->elidx = elidx;
    lines[cur_line][0] = 0; linelen[cur_line] = 0;
    linevid[cur_line] = (short)vi;
    lineh[cur_line] = (u16)dh;
    line_y[cur_line] = (u32)page_y; page_y += dh;
    linex[cur_line] = 0;
    linebg[cur_line] = page_bg; linealign[cur_line] = 0; linefs[cur_line] = FS_DEFAULT;
    linefam[cur_line] = 2; lineital[cur_line] = 0; lineweb[cur_line] = 0; linewfl[cur_line] = 0;
    if (v->controls && cur_line < MAXL - 1) {
        /* o193: 24px control bar directly under the frame. */
        cur_line++;
        v->ctl_line = cur_line;
        lines[cur_line][0] = 0; linelen[cur_line] = 0;
        lineimg[cur_line] = -1; linevid[cur_line] = -1; linectl[cur_line] = (short)vi;
        lineh[cur_line] = 24;
        line_y[cur_line] = (u32)page_y; page_y += 24;
        linex[cur_line] = 0;
        linebg[cur_line] = page_bg; linealign[cur_line] = 0; linefs[cur_line] = FS_DEFAULT;
        linefam[cur_line] = 2; lineital[cur_line] = 0; lineweb[cur_line] = 0; linewfl[cur_line] = 0;
        if (elidx >= 0) els[elidx].line1 = (short)cur_line;
        serial_text("[VID] controls tag="); serial_hex32((u32)tag);
        serial_text(" line="); serial_hex32((u32)v->ctl_line); serial_text("\r\n");
        if (cur_line < MAXL - 1) cur_line++;
        lines[cur_line][0] = 0; linelen[cur_line] = 0; lineimg[cur_line] = -1; linevid[cur_line] = -1; linectl[cur_line] = -1;
    } else {
        if (cur_line < MAXL - 1) cur_line++;
        lines[cur_line][0] = 0; linelen[cur_line] = 0; lineimg[cur_line] = -1; linevid[cur_line] = -1; linectl[cur_line] = -1;
    }
    serial_text("[VID] reg tag="); serial_hex32((u32)tag);
    serial_text(" el="); serial_hex32((u32)elidx);
    serial_text(" line="); serial_hex32((u32)v->line);
    serial_text(" dw="); serial_hex32((u32)dw);
    serial_text(" dh="); serial_hex32((u32)dh); serial_text("\r\n");
}

/* Decode at most one pending frame per beat (beat thread). Holds
   js_lock across peek+decode+done: fbuf is net.c-owned and layout()'s
   close_all (GUI thread) frees it under the same lock. */
static void browser_video_pump(void) {
    for (int i = 0; i < VID_MAX; i++) {
        vid_t *v = &vids[i];
        if (!v->used || v->tag < 0 || v->paused) continue;
        js_lock();
        const u8 *data = 0; u32 len = 0;
        if (!net_media_frame_peek(v->tag, &data, &len)) { js_unlock(); continue; }
        u64 t0 = sched_ticks_count();
        img_t tmp; tmp.px = 0; tmp.w = 0; tmp.h = 0;
        bool ok = img_decode(data, len, &tmp);
        u32 ms = (u32)((sched_ticks_count() - t0) * 10);
        if (!ok || !tmp.px) {
            if (tmp.px) img_release(&tmp);
            v->dropped++;
            serial_text("[VID] decode-fail tag="); serial_hex32((u32)v->tag);
            serial_text(" len="); serial_hex32(len); serial_text("\r\n");
            net_media_frame_done(v->tag);
            js_unlock();
            continue;
        }
        img_release(&v->back);
        v->back = tmp;
        img_t sw = v->front; v->front = v->back; v->back = sw;
        v->has_front = true;
        v->seq++;
        u32 sha = vid_fnv1a((const u8 *)v->front.px, v->front.w * v->front.h * 4);
        serial_text("[VID] frame tag="); serial_hex32((u32)v->tag);
        serial_text(" seq="); serial_hex32(v->seq);
        serial_text(" len="); serial_hex32(len);
        serial_text(" sha="); serial_hex32(sha);
        serial_text(" ms="); serial_hex32(ms); serial_text("\r\n");
        net_media_frame_done(v->tag);
        js_unlock();
        vid_dirty = true;
    }
    if (vid_dirty) { vid_dirty = false; wm_redraw(); }
}

/* ---------------- o193: JS media API bridge ----------------
 * State lives in vids[]; the engine record (med_tab) is only touched
 * through net_media_*. currentTime/duration are nominal seconds:
 * decoded frames x 1.0 s (TCG decode is ~1.25 s/frame, so this is an
 * estimate, not a clock). */
static vid_t *vid_by_el(int elidx) {
    if (elidx < 0) return 0;
    for (int i = 0; i < VID_MAX; i++)
        if (vids[i].used && vids[i].elidx == elidx) return &vids[i];
    return 0;
}

void browser_vid_replay(int elidx) {
    vid_t *v = vid_by_el(elidx);
    if (!v) return;
    if (v->tag >= 0) net_media_close_tag(v->tag);
    img_release(&v->front); img_release(&v->back);
    v->front.px = 0; v->front.w = 0; v->front.h = 0;
    v->back.px = 0; v->back.w = 0; v->back.h = 0;
    v->has_front = false; v->paused = false; v->ended = false; v->error = false;
    v->seq = 0; v->dropped = 0;
    int tag = net_media_submit(v->url);
    v->tag = tag;
    serial_text("[VID] replay tag="); serial_hex32((u32)tag); serial_text("\r\n");
    wm_redraw();
}

static void vid_set_paused(vid_t *v, bool paused) {
    if (!v->used) return;
    if (v->ended) { if (!paused) browser_vid_replay(v->elidx); return; }
    if (v->paused == paused) return;
    v->paused = paused;
    if (v->tag >= 0) net_media_pause(v->tag, paused);
    serial_text(paused ? "[VID] paused tag=" : "[VID] resumed tag=");
    serial_hex32((u32)v->tag); serial_text("\r\n");
    wm_redraw();
}

int browser_vid_by_el(int elidx) {
    vid_t *v = vid_by_el(elidx);
    return v ? (int)(v - vids) : -1;
}

void browser_vid_url(int elidx, char *out, int cap) {
    vid_t *v = vid_by_el(elidx);
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (!v) return;
    scopy(out, v->url, cap);
}

int browser_vid_elidx_by_tag(int tag) {
    for (int i = 0; i < VID_MAX; i++)
        if (vids[i].used && vids[i].tag == tag) return vids[i].elidx;
    return -1;
}

void browser_vid_note_ended(int tag) {
    for (int i = 0; i < VID_MAX; i++)
        if (vids[i].used && vids[i].tag == tag) { vids[i].ended = true; return; }
}

void browser_vid_note_error(int tag) {
    for (int i = 0; i < VID_MAX; i++)
        if (vids[i].used && vids[i].tag == tag) { vids[i].error = true; return; }
}

bool browser_vid_get(int elidx, int *tag, bool *paused, bool *ended, bool *error,
                     u32 *seq, bool *has_front, int *vw, int *vh, bool *controls) {
    vid_t *v = vid_by_el(elidx);
    if (!v) return false;
    if (tag) *tag = v->tag;
    if (paused) *paused = v->paused;
    if (ended) *ended = v->ended;
    if (error) *error = v->error;
    if (seq) *seq = v->seq;
    if (has_front) *has_front = v->has_front;
    if (vw) *vw = v->has_front ? v->front.w : 0;
    if (vh) *vh = v->has_front ? v->front.h : 0;
    if (controls) *controls = v->controls;
    return true;
}

void browser_vid_play(int elidx) {
    vid_t *v = vid_by_el(elidx);
    if (!v) return;
    if (v->ended) { browser_vid_replay(elidx); return; }
    vid_set_paused(v, false);
}

void browser_vid_pause(int elidx) {
    vid_t *v = vid_by_el(elidx);
    if (!v) return;
    vid_set_paused(v, true);
}

void browser_vid_toggle(int elidx) {
    vid_t *v = vid_by_el(elidx);
    if (!v) return;
    vid_set_paused(v, !v->paused);
}

int browser_vid_set_src(int elidx, const char *src) {
    vid_t *v = vid_by_el(elidx);
    if (!v || !src || !src[0]) return -1;
    char full[512]; resolve_url(cur_url, src, full, 512);
    if (v->tag >= 0) net_media_close_tag(v->tag);
    img_release(&v->front); img_release(&v->back);
    v->front.px = 0; v->front.w = 0; v->front.h = 0;
    v->back.px = 0; v->back.w = 0; v->back.h = 0;
    v->has_front = false; v->paused = false; v->ended = false; v->error = false;
    v->seq = 0; v->dropped = 0;
    scopy(v->url, full, 512);
    int tag = net_media_submit(full);
    if (tag < 0) { v->tag = -1; return -1; }
    v->tag = tag;
    serial_text("[VID] src tag="); serial_hex32((u32)tag);
    serial_text(" "); serial_text(full); serial_text("\r\n");
    return 0;
}

static void do_image(const char *rawtag) {
    char src[300], alt[64] = "";
    if (!get_attr(rawtag, "src", src, 300) || !src[0]) return;
    get_attr(rawtag, "alt", alt, 64);
    char full[512]; resolve_url(cur_url, src, full, 512);
    flush_if_content();
    if (nbimgs < MAXIMG) {
        u32 n = fetch_binary(full, imgfetch, (u32)sizeof imgfetch);
        img_t im;
        u64 t0 = sched_ticks_count();
        if (n && img_decode(imgfetch, n, &im)) {
            u64 dtms = (sched_ticks_count() - t0) * 10;
            serial_text("[IMG] decode ms="); serial_hex32((u32)dtms);
            serial_text(" bytes="); serial_hex32(n); serial_text("\r\n");
            int dw = im.w, dh = im.h;
            char wbuf[16], hbuf[16];
            if (get_attr(rawtag, "width", wbuf, 16)) { int wv = atoi_s(wbuf, slen(wbuf)); if (wv > 0) { dh = dh * wv / dw; dw = wv; } }
            if (get_attr(rawtag, "height", hbuf, 16)) { int hv = atoi_s(hbuf, slen(hbuf)); if (hv > 0) dh = hv; }
            if (dw > 816) { dh = dh * 816 / dw; dw = 816; }
            if (dh > 480) { dw = dw * 480 / dh; dh = 480; }
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
            bimgs[nbimgs].im = im; bimgs[nbimgs].dw = dw; bimgs[nbimgs].dh = dh;
            lines[cur_line][0] = 0; linelen[cur_line] = 0;
            lineimg[cur_line] = (short)nbimgs;
            lineh[cur_line] = (u16)dh;
            line_y[cur_line] = (u32)page_y; page_y += dh;
            linex[cur_line] = 0;
            linebg[cur_line] = page_bg; linealign[cur_line] = 0; linefs[cur_line] = FS_DEFAULT;
            linefam[cur_line] = 2; lineital[cur_line] = 0; lineweb[cur_line] = 0; linewfl[cur_line] = 0;   /* o178/o179 */
            nbimgs++;
            if (cur_line < MAXL - 1) cur_line++;
            lines[cur_line][0] = 0; linelen[cur_line] = 0;
            serial_text("[IMG] "); serial_hex32((u32)im.w); serial_text("x"); serial_hex32((u32)im.h); serial_text(" "); serial_text(full); serial_text("\r\n");
            return;
        }
    }
    if (alt[0]) { char t[80]; scopy(t, "[img: ", 80); scat(t, alt, 80); scat(t, "]", 80); emit_text(t, slen(t)); }
    else emit_text("[img]", 5);
    flush_line();
}
static void do_title(const char *raw, int n) {
    char *t = pagetitle;
    int o = 0, i = 0;
    while (i < n && o < 118) {
        if (raw[i] == '&') {
            u32 cp; int adv = decode_entity(raw + i, &cp);
            if (adv) { char tmp[8]; u32 oo = 0; utf8_put(tmp, &oo, 8, cp); tmp[oo] = 0; for (u32 k = 0; k < oo && o < 118; k++) t[o++] = tmp[k]; i += adv; continue; }
        }
        if (raw[i] == ' ' || raw[i] == '\n' || raw[i] == '\t' || raw[i] == '\r') { if (o && t[o - 1] != ' ') t[o++] = ' '; i++; continue; }
        int adv = 1; utf8_at(raw + i, &adv);
        for (int k = 0; k < adv && o < 118; k++) t[o++] = raw[i + k];
        i += adv;
    }
    while (o && t[o - 1] == ' ') o--;
    t[o] = 0;
    serial_text("[BROWSE] title "); serial_text(pagetitle); serial_text("\r\n");
}

/* find the matching close for an element whose content starts at p;
   returns pointer just past the close tag's '>' (depth-aware). */
static const char *skip_element(const char *p, const char *tag) {
    int depth = 1;
    int tl = slen(tag);
    while (*p) {
        if (*p == '<') {
            if (p[1] == '/' && ci_n_eq(p + 2, tag) && (p[2 + tl] == '>' || p[2 + tl] == ' ')) {
                depth--;
                const char *q = p + 2;
                while (*q && *q != '>') q++;
                if (depth == 0) return *q ? q + 1 : q;
                p = *q ? q + 1 : q;
                continue;
            }
            if (ci_n_eq(p + 1, tag) && (p[1 + tl] == '>' || p[1 + tl] == ' ' || p[1 + tl] == '/' || p[1 + tl] == '\t')) {
                /* not a self-closing open: deepen */
                const char *q = p + 1;
                while (*q && *q != '>') q++;
                if (q > p + 1 && q[-1] != '/') depth++;
                p = *q ? q + 1 : q;
                continue;
            }
        }
        p++;
    }
    return p;
}

/* ---------------- o172: parse-time context (families) ----------------
 * ctxstk[] mirrors sstack[] 1:1 (same pushes/pops, via ctx_note_push /
 * ctx_note_pop below). famstk[i] tracks the element children of
 * sstack[i] as they stream past: counts, same-tag counts and the last
 * few children's sdat -- everything combinators and structural
 * pseudo-classes need that a streaming parser can know at open time.
 * Totals (nsib/ntib) become final only when the parent closes; the
 * last child's style is then recomputed with final counts and its
 * paint-level results patched (see ctx_fixup_last, called from
 * pop_elem BEFORE the truncation). */
typedef struct {
    short nchild;
    char tagn[10][14]; short tagc[10]; short ntagn;
    sdat_t last[SEL_PSIB];     /* most recent children, newest first */
    short nlast;
    short last_elidx;
    char last_inl[512];
    short lastt_el[10];        /* most recent child per tag (last-of-type fixup) */
    char lastt_inl[10][160];
} fam_t;
static fam_t famstk[40];
static void sdat_init(sdat_t *d, const char *tag) {
    scopy(d->tag, tag, 14); d->cls[0] = 0; d->id[0] = 0; d->nat = 0;
    d->cix = -1; d->tix = -1; d->nsib = -1; d->ntib = -1; d->empty = true;
}
static void sdat_from(const char *rawtag, const char *tag, sdat_t *d) {
    sdat_init(d, tag);
    get_attr(rawtag, "class", d->cls, 96);
    get_attr(rawtag, "id", d->id, 48);
    /* generic attributes: walk the raw tag once, keep name=value
       pairs other than class/id/style (those have their own paths) */
    const char *r = rawtag + slen(tag);
    while (*r && d->nat < 6) {
        while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '/') r++;
        if (!*r || *r == '>') break;
        const char *ns = r;
        while (*r && *r != '=' && *r != ' ' && *r != '\t' && *r != '>' && *r != '/') r++;
        int nl = (int)(r - ns);
        if (nl <= 0) { r++; continue; }
        while (*r == ' ' || *r == '\t') r++;
        if (*r != '=') continue;   /* bare attribute: presence only */
        r++;
        while (*r == ' ' || *r == '\t') r++;
        char vb[48]; int vo = 0;
        if (*r == '"' || *r == '\'') {
            char q = *r; r++;
            while (*r && *r != q && vo < 47) vb[vo++] = *r++;
            if (*r) r++;
        } else {
            while (*r && *r != ' ' && *r != '\t' && *r != '>' && vo < 47) vb[vo++] = *r++;
        }
        vb[vo] = 0;
        char nm[20]; int no = 0;
        for (int k = 0; k < nl && no < 19; k++) { char c = ns[k]; if (c >= 'A' && c <= 'Z') c += 32; nm[no++] = c; }
        nm[no] = 0;
        if (ci_eq(nm, "class", no) || ci_eq(nm, "id", no) || ci_eq(nm, "style", no)) continue;
        scopy(d->at_name[d->nat], nm, 20);
        scopy(d->at_val[d->nat], vb, 48);
        d->nat++;
    }
}
/* presence marker for bare attributes (checked, hidden, ...) */
static void sdat_bare(const char *rawtag, const char *tag, sdat_t *d) {
    const char *r = rawtag + slen(tag);
    while (*r && d->nat < 6) {
        while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '/') r++;
        if (!*r || *r == '>') break;
        const char *ns = r;
        while (*r && *r != '=' && *r != ' ' && *r != '\t' && *r != '>' && *r != '/') r++;
        int nl = (int)(r - ns);
        const char *save = r;
        while (*r == ' ' || *r == '\t') r++;
        if (*r == '=') {   /* valued attribute: skip its value */
            r++;
            while (*r == ' ' || *r == '\t') r++;
            if (*r == '"' || *r == '\'') { char q = *r; r++; while (*r && *r != q) r++; if (*r) r++; }
            else while (*r && *r != ' ' && *r != '\t' && *r != '>') r++;
            continue;
        }
        r = save;
        if (nl <= 0) { r++; continue; }
        char nm[20]; int no = 0;
        for (int k = 0; k < nl && no < 19; k++) { char c = ns[k]; if (c >= 'A' && c <= 'Z') c += 32; nm[no++] = c; }
        nm[no] = 0;
        if (ci_eq(nm, "class", no) || ci_eq(nm, "id", no) || ci_eq(nm, "style", no)) continue;
        bool dup = false;
        for (int k = 0; k < d->nat; k++) if (ci_eq(d->at_name[k], nm, no) && (int)slen(d->at_name[k]) == no) dup = true;
        if (dup) continue;
        scopy(d->at_name[d->nat], nm, 20);
        d->at_val[d->nat][0] = 0;
        d->nat++;
    }
}
/* register a new element child in its parent's family; fills the
   child's sdat sibling fields and previous-sibling snapshots */
static void fam_child(fam_t *F, sdat_t *d) {
    d->cix = F->nchild;
    d->nsib = -1; d->ntib = -1;
    d->tix = 0;
    int ti = -1;
    for (int k = 0; k < F->ntagn; k++) if (tag_eq(F->tagn[k], d->tag)) { ti = k; break; }
    if (ti < 0 && F->ntagn < 10) { ti = F->ntagn++; scopy(F->tagn[ti], d->tag, 14); F->tagc[ti] = 0; }
    if (ti >= 0) { d->tix = F->tagc[ti]; F->tagc[ti]++; }
    F->nchild++;
}
static void fam_note_child(fam_t *F, const sdat_t *d, int elidx, const char *inl) {
    for (int k = SEL_PSIB - 1; k > 0; k--) F->last[k] = F->last[k - 1];
    F->last[0] = *d;
    if (F->nlast < SEL_PSIB) F->nlast++;
    F->last_elidx = (short)elidx;
    scopy(F->last_inl, inl ? inl : "", 512);
    for (int k = 0; k < F->ntagn; k++) if (tag_eq(F->tagn[k], d->tag)) {
        F->lastt_el[k] = (short)elidx;
        scopy(F->lastt_inl[k], inl ? inl : "", 160);
        break;
    }
}
static void ctx_push(const sdat_t *d) {
    if (ctxdepth >= 40) return;
    cctx_t *c = &ctxstk[ctxdepth];
    c->s = *d; c->npsib = 0; c->ncust = 0; c->nicust = 0;
    ctxdepth++;
    fam_t *F = &famstk[ctxdepth - 1];
    F->nchild = 0; F->ntagn = 0; F->nlast = 0; F->last_elidx = -1; F->last_inl[0] = 0;
    for (int k = 0; k < 10; k++) { F->lastt_el[k] = -1; F->lastt_inl[k][0] = 0; }
}
/* when stack frame `par` closes, its most recent child is final:
   recompute that child's style with the true sibling totals and
   patch paint-level results. Lines/boxes already emitted keep the
   provisional geometry (flow positions cannot be redone); the els[]
   computed style, the box border and matching line backgrounds --
   all read at render time -- do get the corrected values. */
static void fixup_write(int par, int el, cdelta *nst, const sdat_t *d);
static void ctx_fixup_last(int par) {
    fam_t *F = &famstk[par];
    if (F->last_elidx < 0 || F->nlast == 0) return;
    int el = F->last_elidx;
    if (el >= nels) return;
    sdat_t d = F->last[0];
    d.nsib = F->nchild;
    int ti = -1;
    for (int k = 0; k < F->ntagn; k++) if (tag_eq(F->tagn[k], d.tag)) { ti = k; break; }
    d.ntib = ti >= 0 ? F->tagc[ti] : d.tix + 1;
    /* full chain for the recompute: real ancestors + patched target */
    static cctx_t ch2[41];
    int dep = 0;
    for (int k = 0; k <= par && dep < 40; k++) ch2[dep++] = ctxstk[k];
    ch2[dep].s = d; ch2[dep].npsib = 0; ch2[dep].ncust = 0; ch2[dep].nicust = 0;
    for (int k = 0; k < F->nlast - 1 && k < SEL_PSIB; k++) ch2[dep].psib[ch2[dep].npsib++] = F->last[k + 1];
    dep++;
    const cdelta *par_st = par > 0 ? &sstack[par - 1].st : 0;
    cdelta nst;
    style_for(&nst, ch2, dep, F->last_inl[0] ? F->last_inl : 0, par_st);
    fixup_write(par, el, &nst, &d);
}
/* write a fixup-recomputed style back: JS patch merge, els[] record,
   box border and line backgrounds (all render-time reads) */
static void fixup_write(int par, int el, cdelta *nst, const sdat_t *d) {
    { int pfs = par > 0 ? sstack[par - 1].fspx : FS_DEFAULT; if (pfs <= 0) pfs = FS_DEFAULT; style_resolve(nst, pfs); }
    cdelta old = els[el].st;
    elpatch_t *pt = patch_find(els[el].id[0] ? els[el].id : 0, layout_gen, el, false);
    if (pt && pt->has_st) { delta_apply(nst, &pt->st); webface_resolve(nst); }   /* o179: JS patch lands after style_resolve */
    els[el].st = *nst;
    els[el].cix = d->cix; els[el].tix = d->tix;
    int bi = els[el].box;
    if (bi >= 0 && bi < nboxes) {
        box_t *b = &boxes[bi];
        b->bc = nst->bc;
        b->bw = (short)box_bw(nst);
        b->bstyle = nst->bstyle;
    }
    if (old.bg != nst->bg && nst->bg != 0xFFFFFFFFu && els[el].line0 >= 0) {
        int l1 = els[el].line1 >= els[el].line0 ? els[el].line1 : els[el].line0;
        for (int l = els[el].line0; l <= l1 && l < MAXL; l++)
            if (linebg[l] == old.bg || old.bg == 0xFFFFFFFFu) linebg[l] = nst->bg;
    }
}
/* last-of-type candidates: the most recent child of each tag is
   final when the parent closes, even if other tags follow it. The
   sdat is rebuilt from the els[] record (its :empty is approximated
   by "no text captured"; previous siblings are not replayed on this
   path, so sibling combinators do not re-match here). */
static void ctx_fixup_types(int par) {
    fam_t *F = &famstk[par];
    for (int ti = 0; ti < F->ntagn; ti++) {
        int el = F->lastt_el[ti];
        if (el < 0 || el >= nels || el == F->last_elidx) continue;
        elrec_t *er = &els[el];
        sdat_t d; sdat_init(&d, er->tag);
        scopy(d.cls, er->cls, 96); scopy(d.id, er->id, 48);
        d.nat = er->nat;
        for (int k = 0; k < er->nat; k++) { scopy(d.at_name[k], er->at_name[k], 20); scopy(d.at_val[k], er->at_val[k], 48); }
        d.cix = er->cix; d.tix = er->tix;
        d.nsib = F->nchild; d.ntib = F->tagc[ti];
        d.empty = er->text[0] == 0;
        static cctx_t ch3[41];
        int dep = 0;
        for (int k = 0; k <= par && dep < 40; k++) ch3[dep++] = ctxstk[k];
        ch3[dep].s = d; ch3[dep].npsib = 0; ch3[dep].ncust = 0; ch3[dep].nicust = 0;
        dep++;
        const cdelta *par_st = par > 0 ? &sstack[par - 1].st : 0;
        cdelta nst;
        style_for(&nst, ch3, dep, F->lastt_inl[ti][0] ? F->lastt_inl[ti] : 0, par_st);
        fixup_write(par, el, &nst, &d);
    }
}

static void ctx_note_elem_child(void) {
    /* the element just pushed is a child of ctxstk[depth-2]: that
       element is no longer :empty, in its live ctx and in the copy
       its own parent family keeps of it */
    if (ctxdepth >= 2) {
        ctxstk[ctxdepth - 2].s.empty = false;
        if (ctxdepth >= 3 && famstk[ctxdepth - 3].nlast > 0) famstk[ctxdepth - 3].last[0].empty = false;
    }
}
static void ctx_note_text(void) {
    /* a non-whitespace text run inside the innermost open element */
    if (ctxdepth > 0) ctxstk[ctxdepth - 1].s.empty = false;
    if (ctxdepth >= 2 && famstk[ctxdepth - 2].nlast > 0) famstk[ctxdepth - 2].last[0].empty = false;
}
static void push_elem(const char *tag, const cdelta *st, bool is_block) {
    if (ssp >= 40) return;
    scopy(sstack[ssp].tag, tag, 14);
    sstack[ssp].st = *st;
    sstack[ssp].is_block = is_block;
    sstack[ssp].elidx = -1;
    sstack[ssp].patch_idx = -1;
    sstack[ssp].txt_done = false;
    sstack[ssp].fln_done = false; sstack[ssp].pfl_done = false;   /* o173 */
    sstack[ssp].boxidx = -1;
    { int pfs = ssp > 0 ? sstack[ssp - 1].fspx : FS_DEFAULT;
      if (pfs <= 0) pfs = FS_DEFAULT;
      style_resolve(&sstack[ssp].st, pfs);
      sstack[ssp].fspx = sstack[ssp].st.fspx;
      if (ssp == 0) g_root_fs = sstack[ssp].fspx > 0 ? sstack[ssp].fspx : FS_DEFAULT; }
    ssp++;
}
static bool pop_elem(const char *tag, cdelta *closed_out) {
    for (int i = ssp - 1; i >= 0; i--) {
        if (tag_eq(sstack[i].tag, tag)) {
            if (closed_out) *closed_out = sstack[i].st;
            /* o172: parents being closed finalize their last child
               (and last-of-type children) -- only on pages whose
               stylesheet uses last-family pseudo-classes */
            if (g_fixup_needed) for (int k = i; k < ssp; k++) { ctx_fixup_last(k); ctx_fixup_types(k); }
            ctxdepth = i;
            bool was_block = sstack[i].is_block;
            for (int k = i; k < ssp; k++) {
                if (sstack[k].elidx >= 0) els[sstack[k].elidx].line1 = (short)cur_line;
                if (sstack[k].boxidx >= 0) boxes[sstack[k].boxidx].bcol1 = (short)(cur_line < MAXL ? slen(lines[cur_line]) : 0); /* o170: live byte count (linelen is flush-time) */
            }
            ssp = i;
            return was_block;
        }
    }
    return false;
}
/* ---- o169: table layout state -----------------------------------
 * A table keeps a small state on a stack (nested tables inside cells
 * push their own). Column widths are computed by a prescan of the
 * first row (fixed layout: definite columns from <col>/first-row cell
 * width specs, percentage columns of the table's content width, the
 * rest split equally among auto columns -- see tbl_prescan).
 * Rows share line indices across cells: every cell of a row starts
 * writing at the row's first line; when a cell closes the stream
 * rewinds to that line and the next cell pads its text to its column
 * byte offset. Row height = max cell outer height; all cell boxes
 * are patched to it at row end. Cell vertical padding/border do not
 * enter the line stream (they only count into the row height), and
 * rendering is effectively vertical-align:top for cell text.
 * Border model is border-separate with zero spacing: adjacent cell
 * borders simply abut. rowspan is not honored (cells stay in their
 * row); colspan is. */
#define MAXTCOL 32
#define MAXTSPAN 32
#define TBL_DEPTH 4
typedef struct {
    bool active;
    int colw[MAXTCOL]; int ncols;
    int cols_l[MAXTCOL];       /* prescan length specs per column, -1 auto */
    int cols_span[MAXTCOL];    /* colspan of the cell covering this column */
    int table_box, row_box;
    int row_top_y, row_start_line;
    int cur_col;               /* column index of the next cell */
    int cur_cell_box;          /* box of the cell being laid out, -1 */
    int cell_pt, cell_pb;      /* current cell's vertical padding */
    int shared_end;            /* first line index not shared by this row */
    int row_lines;             /* line indices the row occupies (from content) */
    int row_hmax;              /* max cell outer height (px) */
    int cell_boxes[MAXTSPAN]; int cell_ptb[MAXTSPAN]; int cell_pbb[MAXTSPAN]; int ncells;
    bool saved_incell; int saved_cx, saved_cy, saved_top, saved_end, saved_bcol;
    int row_fallback_mt;       /* non-cell children spilled: pending mt */
} tbl_t;
static tbl_t tbls[TBL_DEPTH];
static int tblsp;
static int cell_first_line;    /* first line index of the current cell */
/* display dispatch outcomes recorded per box_begin call */
static int pend_tbl_hook;      /* 0 none, 7 table, 8 row, 9 cell */
static bool pend_row_spill_mt; /* row's first line came from a non-cell child */
/* ---- o170: flex layout state -------------------------------------
 * A flex container is planned before its children are parsed: a
 * prescan of the container's inner HTML (same technique as the table
 * prescan) measures every direct child into a plan (base main size,
 * grow/shrink factors, resolved margins/padding), the plan is then
 * finalized per flex line (line breaking, free-space distribution,
 * justification) so each item's border-box x and content main size
 * are known BEFORE the item is laid out. Item layout itself reuses
 * the table shared-line machinery: a row flex line is written onto
 * shared line indices, each item padded to its byte column, exactly
 * like table cells in a row; the fx state saves/restores the shared
 * globals (in_cell, tbl_row_cx, tbl_shared_end, cur_cell_bcol) the
 * same way nested tables do. Column containers keep their items in
 * normal flow (main axis == the flow axis) and only need the plan
 * for widths, definite heights and justify spacers. */
#define MAXFITEM 24
#define FX_DEPTH 4
typedef struct {
    bool is_text;              /* anonymous item (bare text run) */
    int grow, shrink;          /* x100 factors */
    int base;                  /* flex base content main size, -1 = auto */
    int base_c;                /* base after auto->measure substitution (row) */
    int measure;               /* max-content width estimate (px) */
    int cross_spec;            /* column direction: resolved width spec, -1 = auto */
    int main_c;                /* final content main size (row: width; column: height, -1 = natural) */
    int cw;                    /* column direction: final content width */
    int x;                     /* final border-box x */
    int ml, mr, mt, mb;        /* resolved margins (row main margins are final: auto already distributed) */
    bool mla, mra;             /* margin-left/right: auto */
    int pl, pr, pt, pb, bw;    /* resolved padding / border width */
    int minw, maxw, minh, maxh;
    short line;                /* flex line index (row direction) */
    short fself;               /* align-self, -1 = auto */
    int box;                   /* laid-out box index, -1 until begun */
} fxitem_t;
typedef struct {
    bool active, row, wrap;
    int cont_box;
    int just, align;
    int gap_m, gap_x;          /* main-axis gap / cross-axis gap (px) */
    int cont_cx, cont_cw, cont_cy, cont_defh;
    cdelta cst;                /* container computed style (gap spacers) */
    fxitem_t items[MAXFITEM];
    int n_items, next_item, matched, overflow, part;
    int cur_item_box, cur_item_plan;
    int line_start_line, shared_end, line_top, line_cross;
    int cur_line_idx;
    int line_items[MAXFITEM]; int line_plans[MAXFITEM]; int n_line_items;
    int lead, extra_between;   /* column justify results */
    bool saved_incell; int saved_cx, saved_end, saved_bcol;
} fxs_t;
static fxs_t fxs[FX_DEPTH];
static int fxsp;
static int pend_fx_cont, pend_fx_item; /* display dispatch outcomes (o170) */
/* o171: inset (top/right/bottom/left) length parsing. Inset values
   may be negative, which the shared length machinery rejects, so the
   sign is stashed in bit 27 of the packed spec (free: len_spec masks
   tenths to 28 bits; values >= 2^27 tenths = 13.4M px are rejected
   on parse). "auto" maps to -2, unset stays -1. */
#define OFF_NEG (1 << 27)
static bool parse_off_len(const char *V, int vlen, int *spec) {
    int i = 0;
    while (i < vlen && V[i] == ' ') i++;
    bool neg = false;
    if (i < vlen && V[i] == '-') { neg = true; i++; }
    int sp;
    if (!parse_len(V + i, vlen - i, &sp)) return false;
    if (neg) {
        if ((sp & 0x0FFFFFFF) >= OFF_NEG) return false;
        sp |= OFF_NEG;
    }
    *spec = sp;
    return true;
}
/* resolve an inset spec against a base size (cbw for left/right,
   cbh for top/bottom; a -1 base makes % resolve to -1 = unset) */
static int off_resolve(int spec, int base, int fs, bool vert) {
    if (spec < 0) return -1;
    bool neg = (spec & OFF_NEG) != 0;
    int mag = spec & ~OFF_NEG;
    int v = len_resolve(mag, base, base, fs, vert);
    if (v < 0) return -1;
    return neg ? -v : v;
}
/* resolve a margin/padding/width/height spec side for box layout.
   cbw/cbh are the containing block's content size (cbh -1 if auto). */
static int res_len(int spec, int cbw, int cbh, int fs, bool vert) {
    int v = len_resolve(spec, cbw, cbh, fs, vert);
    return v < 0 ? 0 : v;
}
/* o169: create a box for an element. Geometry is dispatched on the
   computed display value: flex/grid fall through to block layout and
   are counted as degraded here (the o170/o173 dispatch point is this
   switch); table/table-row/table-cell set pend_tbl_hook for the
   parse_content hooks; everything else is normal flow. Horizontal
   geometry resolves the o169 length specs against the containing
   block (nearest block ancestor's box) including min/max clamping
   and auto-margin distribution; vertical definite height (def_h) is
   resolved too (percentages need the parent's def_h). */
static int line_text_px(const char *s, int n, int fspx, int fam);   /* o170: fwd (defined with the renderer) */
static int line_text_px_run(const char *s, int n, int fspx, int li);   /* o178: fwd (defined with the renderer) */
static int line_text_px_run2(const char *s, int n, int fspx, int li, int base);   /* o178: fwd */
static int box_begin(int elidx, const char *tag, const cdelta *st, bool blk) {
    if (nboxes >= MAXBOX) return -1;
    pend_tbl_hook = 0;
    pend_fx_cont = 0; pend_fx_item = 0;
    pend_grid_cont = 0; pend_gd_item = 0; pend_flt = 0;
    if (st->lspx > 0) lsp_n++;
    if (st->wsp == 1) ws_n++;
    if (st->has_pfl) pfl_n++;
    if (st->has_pfn) pfn_n++;
    int pb = -1;
    for (int i = ssp - 1; i >= 0; i--) if (sstack[i].is_block) { pb = sstack[i].boxidx; break; }
    int pcx = 0, pcw = cols_w * 8, pdefh = -1;
    if (pb >= 0) { pcx = boxes[pb].cx; pcw = boxes[pb].cw; pdefh = boxes[pb].def_h; }
    box_t *b = &boxes[nboxes];
    int fs = st->fspx > 0 ? st->fspx : FS_DEFAULT;
    int ml = res_len(st->marl_l, pcw, -1, fs, false);
    int mr = res_len(st->marr_l, pcw, -1, fs, false);
    int pl = res_len(st->padl_l, pcw, -1, fs, false);
    int pr = res_len(st->padr_l, pcw, -1, fs, false);
    int bw = box_bw(st);
    b->elidx = (short)elidx; b->parent = (short)pb; b->bcol0 = -1; b->bcol1 = -1;
    b->bx0 = (short)(cur_line < MAXL ? slen(lines[cur_line]) : 0); b->xoff = -1;
    scopy(b->tag, tag, 14);
    b->mt = 0; b->mb = 0;
    b->bw = (short)bw; b->bstyle = st->bstyle;
    b->bc = st->bc != 0xFFFFFFFFu ? st->bc : (st->fg != 0xFFFFFFFFu ? st->fg : FG);
    b->is_block = blk ? 1 : 0; b->disp = st->disp;
    /* o171: positioning fields, resolved against the parent box now
       (percentages: horizontal insets vs parent content width,
       vertical insets vs parent definite height). visx/visy start
       as the flow position; the layout epilogue overwrites them
       for positioned boxes. */
    b->pos = st->pos > 0 ? st->pos : 0;
    b->zord = (b->pos > 0 && st->zset) ? st->zidx : 0;
    b->ovf = st->ovf >= 0 ? st->ovf : 0;
    b->poff_l = off_resolve(st->off_l, -1, fs, false);
    b->poff_r = off_resolve(st->off_r, -1, fs, false);
    b->poff_t = off_resolve(st->off_t, pdefh, fs, true);
    b->poff_b = off_resolve(st->off_b, pdefh, fs, true);
    b->pos_sx = pcx; b->pos_sy = page_y;
    if (b->pos >= 2 && pos_reparse && !pos_entry_taken) {
        /* the deferred subtree's root: its static position is the
           one recorded when it was diverted out of the main flow */
        b->pos_sx = pos_cur_sx; b->pos_sy = pos_cur_sy;
        pos_entry_taken = true;
    }
    b->flt = st->flt > 0 ? st->flt : 0;
    b->clr = st->clr > 0 ? st->clr : 0;
    b->deferred_ctx = pos_reparse ? 1 : 0;
    b->pos_done = 0; b->sub_hi = -1;
    b->visx = 0; b->visy = 0;
    /* o173: disp==4 is a real grid container now; pend_grid_cont is
       set on the flow paths below and degradation is accounted by
       the gd lifecycle (container begin failure / item overflow) */
    /* o170: disp==3 is real flex now; degradation is accounted by the
       fx lifecycle (container begin failure / item overflow) */
    /* ---- table-cell geometry comes from the column table ---- */
    if (tblsp > 0 && tbls[tblsp - 1].active && tbls[tblsp - 1].row_box >= 0 && st->disp == 9) {
        tbl_t *T = &tbls[tblsp - 1];
        int ci = T->cur_col;
        int span = ci >= 0 && ci < T->ncols ? T->cols_span[ci] : 1;
        if (span < 1) span = 1;
        int cwid = 0, coff = 0;
        for (int k = 0; k < T->ncols; k++) {
            if (k < ci) coff += T->colw[k];
            if (k >= ci && k < ci + span) cwid += T->colw[k];
        }
        if (ci < 0 || ci >= T->ncols) { cwid = 0; coff = 0; }
        b->ml = 0; b->mr = 0;
        b->x = boxes[T->row_box].cx + coff;
        b->cw = cwid - (pl + pr + 2 * bw);
        if (b->cw < 0) b->cw = 0;
        b->w = cwid;
        b->cx = b->x + bw + pl;
        b->def_h = -1;
        b->y = page_y; b->cy = page_y; b->ch = 0; b->h = blk ? -1 : 0;
        b->line0 = (short)cur_line; b->line1 = -1;
        T->cur_cell_box = nboxes;
        pend_tbl_hook = 9;
        return nboxes++;
    }
    /* ---- o173: grid item geometry comes from the container plan ----
       Same contract as flex items: the element is a grid item when
       the element on top of the stack is an active grid container.
       Text items in the plan are skipped here; the text hook
       consumes them. Placement (track x, content width, track row)
       was finalized at container begin. */
    if (gdsp > 0 && ssp > 0 && gds[gdsp - 1].active && sstack[ssp - 1].boxidx == gds[gdsp - 1].cont_box) {
        gds_t *G = &gds[gdsp - 1];
        while (G->next_item < G->n_items && G->items[G->next_item].is_text) G->next_item++;
        if (G->next_item < G->n_items) {
            gditem_t *it = &G->items[G->next_item];
            G->cur_item_plan = G->next_item;
            G->next_item++; G->matched++;
            b->ml = (short)it->ml; b->mr = (short)it->mr;
            b->x = it->x;
            b->cw = it->cw;
            b->w = b->cw + pl + pr + 2 * bw;
            b->cx = b->x + bw + pl;
            int dh = it->defh;
            if (dh < 0) dh = len_resolve(st->h_l, pcw, pdefh, fs, true);
            if (dh >= 0) {
                int mnh = len_resolve(st->minh, pcw, pdefh, fs, true);
                int mxh = len_resolve(st->maxh, pcw, pdefh, fs, true);
                if (mxh >= 0 && dh > mxh) dh = mxh;
                if (mnh >= 0 && dh < mnh) dh = mnh;
            }
            b->def_h = dh;
            b->y = page_y; b->cy = page_y; b->ch = 0; b->h = blk ? -1 : 0;
            b->line0 = (short)cur_line; b->line1 = -1;
            pend_gd_item = 1;
            if (st->disp == 3) pend_fx_cont = 1;
            if (st->disp == 4) pend_grid_cont = 1;
            if (st->disp == 7) pend_tbl_hook = 7;
            else if (st->disp == 8) pend_tbl_hook = 8;
            return nboxes++;
        }
    }
    /* ---- o170: flex item geometry comes from the container plan ----
       The element is a flex item when the element on top of the stack
       is an active flex container (i.e. it is a direct child). Text
       items in the plan are skipped here; the text hook consumes
       them. Widths/heights were finalized at container begin. */
    if (fxsp > 0 && ssp > 0 && fxs[fxsp - 1].active && sstack[ssp - 1].boxidx == fxs[fxsp - 1].cont_box) {
        fxs_t *F = &fxs[fxsp - 1];
        while (F->next_item < F->n_items && F->items[F->next_item].is_text) F->next_item++;
        if (F->next_item < F->n_items) {
            fxitem_t *it = &F->items[F->next_item];
            F->cur_item_plan = F->next_item;
            F->next_item++; F->matched++;
            b->ml = (short)it->ml; b->mr = (short)it->mr;
            b->x = it->x;
            b->cw = F->row ? it->main_c : it->cw;
            b->w = b->cw + pl + pr + 2 * bw;
            b->cx = b->x + bw + pl;
            int dh;
            if (!F->row && it->main_c >= 0) dh = it->main_c;
            else dh = len_resolve(st->h_l, pcw, pdefh, fs, true);
            if (dh >= 0) {
                int mnh = len_resolve(st->minh, pcw, pdefh, fs, true);
                int mxh = len_resolve(st->maxh, pcw, pdefh, fs, true);
                if (mxh >= 0 && dh > mxh) dh = mxh;
                if (mnh >= 0 && dh < mnh) dh = mnh;
            }
            b->def_h = dh;
            b->y = page_y; b->cy = page_y; b->ch = 0; b->h = blk ? -1 : 0;
            b->line0 = (short)cur_line; b->line1 = -1;
            pend_fx_item = 1;
            if (st->disp == 3) pend_fx_cont = 1;
            if (st->disp == 4) pend_grid_cont = 1;
            if (st->disp == 7) pend_tbl_hook = 7;
            else if (st->disp == 8) pend_tbl_hook = 8;
            return nboxes++;
        }
    }
    /* ---- normal flow ---- */
    bool lauto = st->mlauto == 1, rauto = st->mrauto == 1;
    if (lauto) ml = 0;
    if (rauto) mr = 0;
    /* inside a table cell the cell box itself is the containing block;
       margins of block children stay inside the cell (they cannot
       spill the text stream sideways) */
    int ws = len_resolve(st->w_l, pcw, -1, fs, false);
    int cw;
    bool definite = ws >= 0;
    if (definite) cw = ws;
    else cw = pcw - (ml + mr + pl + pr + 2 * bw);
    /* min/max-width clamping (CSS 2.1: min wins over max on conflict) */
    int mnw = len_resolve(st->minw, pcw, -1, fs, false);
    int mxw = len_resolve(st->maxw, pcw, -1, fs, false);
    if (mxw >= 0 && cw > mxw) cw = mxw;
    if (mnw >= 0 && cw < mnw) cw = mnw;
    if (cw < 0) cw = 0;
    /* auto margins absorb the leftover when the width is definite or
       was clamped (block centering: margin-left/right auto) */
    if ((lauto || rauto) && blk) {
        int leftover = pcw - (cw + pl + pr + 2 * bw + (lauto ? 0 : ml) + (rauto ? 0 : mr));
        if (leftover < 0) leftover = 0;
        if (lauto && rauto) { ml = leftover / 2; mr = leftover - ml; }
        else if (lauto) ml = leftover;
        else mr = leftover;
    }
    b->ml = (short)ml; b->mr = (short)mr;
    b->x = pcx + ml;
    b->cw = cw;
    b->w = cw + pl + pr + 2 * bw;
    b->cx = b->x + bw + pl;
    if (!blk && st->disp == 2 && ws < 0 && mnw < 0) b->cw = 0;  /* o169: auto inline-block -> post-pass shrink-to-fit */
    /* definite content height: height spec (+min/max) vs parent def_h */
    int dh = len_resolve(st->h_l, pcw, pdefh, fs, true);
    int mnh = len_resolve(st->minh, pcw, pdefh, fs, true);
    int mxh = len_resolve(st->maxh, pcw, pdefh, fs, true);
    if (dh >= 0) {
        if (mxh >= 0 && dh > mxh) dh = mxh;
        if (mnh >= 0 && dh < mnh) dh = mnh;
    }
    b->def_h = dh;
    b->y = page_y; b->cy = page_y; b->ch = 0; b->h = blk ? -1 : 0;
    b->line0 = (short)cur_line; b->line1 = -1;
    if (!blk) {
        b->bcol0 = (short)(cur_line < MAXL ? slen(lines[cur_line]) : 0);   /* o170: inline content start (live count) */
        /* o170: inside a table cell or flex item the line's byte
           columns are compressed (cells pad lazily), so a byte column
           does not map to x through linex; anchor on the containing
           block's content x plus the bytes emitted since it began */
        if (in_cell && pb >= 0 && boxes[pb].line0 == (short)cur_line && b->bx0 >= boxes[pb].bx0)
            b->xoff = boxes[pb].cx + line_text_px_run2(lines[cur_line] + boxes[pb].bx0, b->bx0 - boxes[pb].bx0, st->fspx > 0 ? st->fspx : FS_DEFAULT, cur_line, boxes[pb].bx0);   /* o178: prefix per segment */
    }
    /* o173: float geometry. A floated block leaves the flow: its
       width is the definite width or the max-content estimate (the
       flex measuring pass, no new recursion), and it hugs the
       containing block's content edge on its side. Inside shared-
       line contexts (table / flex / grid) a float cannot be hosted
       and stays in flow, counted. */
    if (blk && st->flt > 0) {
        if (!in_cell && tblsp == 0 && fxsp == 0 && gdsp == 0) {
            if (ws < 0) {
                int m2 = g_box_content ? fx_measure(g_box_content, tag, st, pcw, 1) : 0;
                int fw2 = m2 - (pl + pr + 2 * bw);
                if (fw2 < 0) fw2 = 0;
                if (fw2 > pcw) fw2 = pcw;
                if (mxw >= 0 && fw2 > mxw) fw2 = mxw;
                if (mnw >= 0 && fw2 < mnw) fw2 = mnw;
                b->cw = fw2; b->w = fw2 + pl + pr + 2 * bw;
            }
            b->x = st->flt == 1 ? pcx + ml : pcx + pcw - mr - b->w;
            b->cx = b->x + bw + pl;
            pend_flt = st->flt;
        } else flt_part++;
    }
    if (st->disp == 7) pend_tbl_hook = 7;
    else if (st->disp == 8) pend_tbl_hook = 8;
    if (st->disp == 3) pend_fx_cont = 1;
    if (st->disp == 4) pend_grid_cont = 1;
    return nboxes++;
}
/* block open: margin-top + border/padding-top enter the flow.
   Margin-top keeps the legacy drop semantics (it materializes only
   after content, so a block at the top of its parent gets no top
   margin — the behavior the old blank-line engine had, and the one
   the o153/o157 click geometry depends on). o169: the values are the
   resolved length specs (percentages against the containing block
   WIDTH per CSS, em against the element font-size). Inside a table
   cell nothing enters the shared line stream: it would corrupt the
   other cells' lines, so cell children keep their margins in the
   box only (x/cx already account for margin-left via box_begin). */
static void box_block_open(int bi, const cdelta *st) {
    if (bi < 0) return;
    box_t *b = &boxes[bi];
    /* o173: a grid item's cross position comes from its grid row,
       exactly like a row flex item (shared lines, no flow entry) */
    if (gdsp > 0 && gds[gdsp - 1].active && gds[gdsp - 1].cur_item_box == bi) {
        gds_t *G = &gds[gdsp - 1];
        gditem_t *it = &G->items[G->cur_item_plan];
        int pcw2 = b->parent >= 0 ? boxes[b->parent].cw : cols_w * 8;
        int pdefh2 = b->parent >= 0 ? boxes[b->parent].def_h : -1;
        int fs2 = st->fspx > 0 ? st->fspx : FS_DEFAULT;
        int pt = res_len(st->padt_l, pcw2, pdefh2, fs2, false);
        b->mt = (short)it->mt;
        b->y = G->line_top + it->mt;
        b->cy = b->y + box_bw(st) + pt;
        page_y = b->cy;
        return;
    }
    /* o170: a row flex item's cross position comes from its flex
       line, not from the stream: its top margin/padding live in the
       box only (materializing them would corrupt the shared lines
       the other items of the line are written onto). */
    if (fxsp > 0 && fxs[fxsp - 1].active && fxs[fxsp - 1].row && fxs[fxsp - 1].cur_item_box == bi) {
        fxs_t *F = &fxs[fxsp - 1];
        fxitem_t *it = &F->items[F->cur_item_plan];
        int pcw2 = b->parent >= 0 ? boxes[b->parent].cw : cols_w * 8;
        int pdefh2 = b->parent >= 0 ? boxes[b->parent].def_h : -1;
        int fs2 = st->fspx > 0 ? st->fspx : FS_DEFAULT;
        int pt = res_len(st->padt_l, pcw2, pdefh2, fs2, false);
        b->mt = (short)it->mt;
        b->y = F->line_top + it->mt;
        b->cy = b->y + box_bw(st) + pt;
        page_y = b->cy;
        return;
    }
    int fs = st->fspx > 0 ? st->fspx : FS_DEFAULT;
    int pcw = b->parent >= 0 ? boxes[b->parent].cw : cols_w * 8;
    int pdefh = b->parent >= 0 ? boxes[b->parent].def_h : -1;
    int mt = res_len(st->mart_l, pcw, -1, fs, false);
    int pt = res_len(st->padt_l, pcw, -1, fs, false);
    b->mt = (short)mt;
    /* o173: a float box enters no flow: its content lays out on the
       shared lines float_begin set up against its containing block */
    if (flt.act && flt.box == bi && !flt.sealed) { b->y = page_y; b->cy = b->y + box_bw(st) + pt; return; }
    if (in_cell) {
        if (tblsp > 0 && bi == tbls[tblsp - 1].cur_cell_box) { b->y = tbl_row_top_y; b->cy = tbl_row_cy + box_bw(st) + pt; page_y = b->cy; }
        else { b->y = page_y; b->cy = b->y + box_bw(st) + pt; }
        return;
    }
    if (mt > 0 && cur_line > 0 && (linelen[cur_line - 1] > 0 || lineimg[cur_line - 1] >= 0) && linelen[cur_line] == 0) {
        spacer_line(mt, st->bg != 0xFFFFFFFFu ? st->bg : page_bg);
    } else b->mt = 0;
    b->y = page_y;
    int top = box_bw(st) + pt;
    b->cy = b->y + top;
    if (top > 0) spacer_line(top, st->bg != 0xFFFFFFFFu ? st->bg : page_bg);
    /* o173: text-indent arms on this block's first content line */
    if (st->tind_l >= 0) { pend_indent = res_len(st->tind_l, pcw, -1, fs, false); pend_indent_box = bi; }
}
/* block close: content height from the flow cursor, or the definite
   height resolved in box_begin (o169: height/min-height/max-height);
   bottom border/padding enter the flow; margin-bottom keeps the
   legacy semantics (decided on the pre-padding line state, applied
   after). Inside a table cell the flow actions are skipped for the
   same reason as in box_block_open. */
static void pos_place_block(int bi, const cdelta *st);   /* o171: defined with the positioning machinery */
static void box_block_close(int bi, const cdelta *st) {
    if (bi < 0) return;
    box_t *b = &boxes[bi];
    if (pend_indent_box == bi) { pend_indent = 0; pend_indent_box = -1; }   /* o173: an empty block must not leak its indent */
    b->line1 = (short)cur_line;   /* o171: last line owned by this box (overflow ranges, abs subtree ranges) */
    int fs = st->fspx > 0 ? st->fspx : FS_DEFAULT;
    int pcw = b->parent >= 0 ? boxes[b->parent].cw : cols_w * 8;
    int pdefh = b->parent >= 0 ? boxes[b->parent].def_h : -1;
    int mb = res_len(st->marb_l, pcw, -1, fs, false);
    int pb = res_len(st->padb_l, pcw, -1, fs, false);
    /* o170: a row flex item closes without touching the stream (no
       spacer advance, no margin materialization -- shared lines) */
    if (fxsp > 0 && fxs[fxsp - 1].active && fxs[fxsp - 1].row && fxs[fxsp - 1].cur_item_box == bi) {
        /* content height: flushed lines advanced page_y; the item's
           last line is usually still pending in the shared line
           buffer (the close-path flush is suppressed inside items),
           so count it at this item's own line height */
        int pend = 0;
        if (b->def_h < 0 && cur_line < MAXL && slen(lines[cur_line]) > 0)
            pend = st->lh > 0 ? st->lh : font_lineheight(st->fspx > 0 ? st->fspx : FS_DEFAULT);
        b->ch = b->def_h >= 0 ? b->def_h : page_y - b->cy + pend;
        if (b->ch < 0) b->ch = 0;
        if (b->def_h < 0) {
            int mnh = len_resolve(st->minh, pcw, pdefh, fs, true);
            int mxh = len_resolve(st->maxh, pcw, pdefh, fs, true);
            if (mxh >= 0 && b->ch > mxh) b->ch = mxh;
            if (mnh >= 0 && b->ch < mnh) b->ch = mnh;
        }
        b->mb = (short)mb;
        b->h = (b->cy - b->y) + b->ch + box_bw(st) + pb;
        return;
    }
    /* o173: a grid item closes without touching the stream (same
       contract as a row flex item: shared lines) */
    if (gdsp > 0 && gds[gdsp - 1].active && gds[gdsp - 1].cur_item_box == bi) {
        int pend = 0;
        if (b->def_h < 0 && cur_line < MAXL && slen(lines[cur_line]) > 0)
            pend = st->lh > 0 ? st->lh : font_lineheight(st->fspx > 0 ? st->fspx : FS_DEFAULT);
        b->ch = b->def_h >= 0 ? b->def_h : page_y - b->cy + pend;
        if (b->ch < 0) b->ch = 0;
        if (b->def_h < 0) {
            int mnh = len_resolve(st->minh, pcw, pdefh, fs, true);
            int mxh = len_resolve(st->maxh, pcw, pdefh, fs, true);
            if (mxh >= 0 && b->ch > mxh) b->ch = mxh;
            if (mnh >= 0 && b->ch < mnh) b->ch = mnh;
        }
        b->mb = (short)mb;
        b->h = (b->cy - b->y) + b->ch + box_bw(st) + pb;
        return;
    }
    /* o173: a float box closes without advancing the parent flow;
       float_seal (parse close path) rewinds the stream so the
       following content shares the float's lines */
    if (flt.act && flt.box == bi && !flt.sealed) {
        b->ch = b->def_h >= 0 ? b->def_h : page_y - b->cy;
        if (b->ch < 0) b->ch = 0;
        b->mb = 0;
        b->h = (b->cy - b->y) + b->ch + box_bw(st) + pb;
        return;
    }
    /* o171: an out-of-flow block box closes without touching the
       parent flow (no spacer advance, no margin materialization) */
    if (b->pos >= 2 && b->deferred_ctx) { pos_place_block(bi, st); return; }
    if (in_cell) {
        b->ch = b->def_h >= 0 ? b->def_h : page_y - b->cy;
        if (b->ch < 0) b->ch = 0;
        int mnh = len_resolve(st->minh, pcw, pdefh, fs, true);
        int mxh = len_resolve(st->maxh, pcw, pdefh, fs, true);
        if (b->def_h < 0) {
            if (mxh >= 0 && b->ch > mxh) b->ch = mxh;
            if (mnh >= 0 && b->ch < mnh) b->ch = mnh;
        }
        b->mb = 0;
        b->h = (b->cy - b->y) + b->ch + box_bw(st) + pb;
        return;
    }
    bool want_mb = mb > 0 && cur_line > 0 && (linelen[cur_line - 1] > 0 || lineimg[cur_line - 1] >= 0) && linelen[cur_line] == 0;
    b->ch = b->def_h >= 0 ? b->def_h : page_y - b->cy;
    if (b->ch < 0) b->ch = 0;
    if (b->def_h < 0) {
        /* auto height: min/max-height still clamp (CSS) */
        int mnh = len_resolve(st->minh, pcw, pdefh, fs, true);
        int mxh = len_resolve(st->maxh, pcw, pdefh, fs, true);
        if (mxh >= 0 && b->ch > mxh) b->ch = mxh;
        if (mnh >= 0 && b->ch < mnh) b->ch = mnh;
    }
    int bot = box_bw(st) + pb;
    b->h = (b->cy - b->y) + b->ch + bot;
    /* o169: flow advance -- bottom border/padding enter as a spacer;
       a definite height taller than the content extends the flow to
       the box's bottom edge so following siblings start below it */
    { int adv = b->y + b->h - page_y;
      if (adv > 0) spacer_line(adv, st->bg != 0xFFFFFFFFu ? st->bg : page_bg); }
    if (want_mb) {
        const cdelta *pbs = block_style();
        spacer_line(mb, (pbs && pbs->bg != 0xFFFFFFFFu) ? pbs->bg : page_bg);
        b->mb = (short)mb;
    } else b->mb = 0;
}
/* ---- o169: table lifecycle --------------------------------------
 * Column widths (fixed layout first): a prescan of the raw document
 * reads <col> specs and the first row's cell width specs (style width
 * wins over the width attribute). Definite columns take their size
 * (% of the table's content width), the remaining width is split
 * equally among auto columns (8px floor). Content-based auto layout
 * is NOT attempted: no shrink-to-fit measuring pass exists yet, so a
 * fully-auto table simply splits evenly -- predictable, and stated. */
static bool tbl_spec_from(const char *rawtag, int *spec_out) {
    char inl[512] = "", wbuf[32] = "";
    get_attr(rawtag, "style", inl, 512);
    /* o172: chain = live parse chain + this cell as target (its
       sibling position inside the row is not tracked here) */
    static cctx_t ch3[41];
    int dep = 0;
    for (int k = 0; k < ctxdepth && dep < 40; k++) ch3[dep++] = ctxstk[k];
    { sdat_t sd; sdat_from(rawtag, "td", &sd); sdat_bare(rawtag, "td", &sd);
      ch3[dep].s = sd; ch3[dep].npsib = 0; ch3[dep].ncust = 0; ch3[dep].nicust = 0; dep++; }
    cdelta cst; style_for(&cst, ch3, dep, inl[0] ? inl : 0, 0);
    style_resolve(&cst, FS_DEFAULT);
    if (cst.w_l >= 0) { *spec_out = cst.w_l; return true; }
    if (get_attr(rawtag, "width", wbuf, 32)) {
        /* width attribute: bare number = px, trailing % = percent */
        int L = slen(wbuf);
        if (L > 1 && wbuf[L - 1] == '%') { int v = atoi_s(wbuf, L - 1); if (v > 0) { *spec_out = len_spec(LU_PC, v * 10); return true; } }
        int v = atoi_s(wbuf, L);
        if (v > 0) { *spec_out = len_spec(LU_PX, v * 10); return true; }
    }
    return false;
}
static void tbl_prescan(const char *p, tbl_t *T, int tcw) {
    int depth = 1; bool inrow = false; int colidx = 0; int cellidx = 0;  /* content starts INSIDE the table */
    static char rawtag[1024];
    while (*p) {
        if (*p != '<') { p++; continue; }
        const char *q = p + 1; bool cl = false;
        if (*q == '/') { cl = true; q++; }
        char tg[14]; int ti = 0;
        while (*q && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9')) && ti < 13) { char c = *q; if (c >= 'A' && c <= 'Z') c += 32; tg[ti++] = c; q++; }
        tg[ti] = 0;
        const char *rawe = q; while (*rawe && *rawe != '>') rawe++;
        const char *after = *rawe ? rawe + 1 : rawe;
        if (!tg[0]) { p = after; continue; }
        if (!cl && tag_eq(tg, "table")) {
            depth++;
            if (depth > 1) { p = skip_element(after, "table"); continue; }
            p = after; continue;
        }
        if (cl && tag_eq(tg, "table")) { depth--; if (depth <= 0) break; p = after; continue; }
        if (depth == 1) {
            if (!cl && tag_eq(tg, "col")) {
                int rl = (int)(rawe - (p + 1)); if (rl > 1020) rl = 1020;
                for (int i = 0; i < rl; i++) rawtag[i] = p[1 + i];
                rawtag[rl] = 0;
                char sp2[16] = ""; int span = 1;
                if (get_attr(rawtag, "span", sp2, 16)) { span = atoi_s(sp2, slen(sp2)); if (span < 1) span = 1; }
                int spec = -1; bool have = tbl_spec_from(rawtag, &spec);
                for (int k = 0; k < span && colidx < MAXTCOL; k++) { if (have) T->cols_l[colidx] = spec; colidx++; }
                p = after; continue;
            }
            if (!cl && tag_eq(tg, "tr")) { if (inrow) break; inrow = true; p = after; continue; }
            if (cl && tag_eq(tg, "tr")) break;
            if (!cl && (tag_eq(tg, "td") || tag_eq(tg, "th"))) {
                if (inrow && cellidx < MAXTCOL) {
                    int rl = (int)(rawe - (p + 1)); if (rl > 1020) rl = 1020;
                    for (int i = 0; i < rl; i++) rawtag[i] = p[1 + i];
                    rawtag[rl] = 0;
                    if (T->cols_l[cellidx] < 0) { int spec; if (tbl_spec_from(rawtag, &spec)) T->cols_l[cellidx] = spec; }
                    char sp2[16] = ""; int span = 1;
                    if (get_attr(rawtag, "colspan", sp2, 16)) { span = atoi_s(sp2, slen(sp2)); if (span < 1) span = 1; }
                    T->cols_span[cellidx] = span;
                    cellidx += span;
                }
                p = after; continue;
            }
        }
        p = after;
    }
    int ncols = cellidx > colidx ? cellidx : colidx;
    if (ncols < 1) ncols = 1;
    if (ncols > MAXTCOL) ncols = MAXTCOL;
    T->ncols = ncols;
    int fixed = 0, nauto = 0;
    for (int i = 0; i < ncols; i++) {
        int v = -1;
        if (T->cols_l[i] >= 0) v = len_resolve(T->cols_l[i], tcw, -1, FS_DEFAULT, false);
        if (v >= 0) { T->colw[i] = v; fixed += v; }
        else { T->colw[i] = -1; nauto++; }
    }
    int rest = tcw - fixed; if (rest < 0) rest = 0;
    int per = nauto ? rest / nauto : 0, rem = nauto ? rest % nauto : 0;
    for (int i = 0; i < ncols; i++) if (T->colw[i] < 0) { T->colw[i] = per + (rem > 0 ? (rem--, 1) : 0); if (T->colw[i] < 8) T->colw[i] = 8; }
}
static void tbl_table_begin(const char *content, int bi) {
    if (tblsp >= TBL_DEPTH || bi < 0) return;
    tbl_t *T = &tbls[tblsp];
    for (int i = 0; i < MAXTCOL; i++) { T->cols_l[i] = -1; T->cols_span[i] = 1; T->colw[i] = 0; }
    T->active = true; T->table_box = bi; T->row_box = -1; T->cur_cell_box = -1;
    T->ncells = 0; T->ncols = 0; T->cur_col = 0;
    T->saved_incell = in_cell; T->saved_cx = tbl_row_cx; T->saved_cy = tbl_row_cy;
    T->saved_top = tbl_row_top_y; T->saved_end = tbl_shared_end; T->saved_bcol = cur_cell_bcol;
    in_cell = false; cur_cell_bcol = 0;
    tbl_prescan(content, T, boxes[bi].cw);
    tblsp++;
}
static void tbl_table_end(int bi) {
    if (tblsp == 0) return;
    tbl_t *T = &tbls[tblsp - 1];
    if (!T->active || T->table_box != bi) return;
    T->active = false;
    tblsp--;
    in_cell = T->saved_incell; tbl_row_cx = T->saved_cx; tbl_row_cy = T->saved_cy;
    tbl_row_top_y = T->saved_top; tbl_shared_end = T->saved_end; cur_cell_bcol = T->saved_bcol;
    if (cur_line < MAXL) { lines[cur_line][0] = 0; linelen[cur_line] = 0; }
}
static void tbl_row_begin(int bi) {
    if (tblsp == 0 || bi < 0) return;
    tbl_t *T = &tbls[tblsp - 1];
    if (!T->active) return;
    T->row_box = bi; T->cur_col = 0; T->ncells = 0; T->row_hmax = 0; T->cur_cell_box = -1;
    T->row_top_y = boxes[bi].y;
    T->row_start_line = cur_line; T->shared_end = cur_line;
    tbl_row_cx = boxes[bi].cx; tbl_row_cy = boxes[bi].cy; tbl_row_top_y = boxes[bi].y; tbl_shared_end = cur_line;
    if (cur_line < MAXL) { lines[cur_line][0] = 0; linelen[cur_line] = 0; lineimg[cur_line] = -1; linevid[cur_line] = -1; linectl[cur_line] = -1; }
}
static void tbl_row_end(int bi) {
    if (tblsp == 0) return;
    tbl_t *T = &tbls[tblsp - 1];
    if (!T->active || T->row_box < 0 || T->row_box != bi) return;
    if (cur_line > T->shared_end) T->shared_end = cur_line;   /* spilled row-level content */
    box_t *rb = &boxes[bi];
    int bot = rb->h - ((rb->cy - rb->y) + rb->ch); if (bot < 0) bot = 0;
    rb->ch = T->row_hmax;
    rb->h = (rb->cy - rb->y) + T->row_hmax + bot;
    for (int i = 0; i < T->ncells; i++) {
        box_t *cb = &boxes[T->cell_boxes[i]];
        int inner = T->row_hmax - T->cell_ptb[i] - T->cell_pbb[i] - 2 * cb->bw;
        cb->ch = inner < 0 ? 0 : inner;
        cb->h = T->row_hmax;
    }
    page_y = rb->y + rb->h;
    cur_line = T->shared_end;
    T->row_box = -1; T->cur_cell_box = -1;
}
static void tbl_cell_begin(int bi, const cdelta *st) {
    if (tblsp == 0 || bi < 0) return;
    tbl_t *T = &tbls[tblsp - 1];
    if (!T->active || T->row_box < 0) return;
    box_t *cb = &boxes[bi];
    int tcw = boxes[T->table_box].cw;
    int fs = st->fspx > 0 ? st->fspx : FS_DEFAULT;
    T->cell_pt = res_len(st->padt_l, tcw, -1, fs, false);
    T->cell_pb = res_len(st->padb_l, tcw, -1, fs, false);
    if (T->ncells < MAXTSPAN) { T->cell_boxes[T->ncells] = bi; T->cell_ptb[T->ncells] = T->cell_pt; T->cell_pbb[T->ncells] = T->cell_pb; T->ncells++; }
    in_cell = true;
    cur_cell_bcol = (cb->cx - tbl_row_cx) / 8; if (cur_cell_bcol < 0) cur_cell_bcol = 0;
    cell_first_line = T->row_start_line;
    cur_line = T->row_start_line;
    tbl_shared_end = T->shared_end;
}
static void tbl_cell_end(int bi) {
    if (tblsp == 0 || bi < 0) return;
    tbl_t *T = &tbls[tblsp - 1];
    if (!T->active || T->cur_cell_box != bi) return;
    box_t *cb = &boxes[bi];
    int outer = (cb->cy - cb->y) + cb->ch + cb->bw + T->cell_pb;
    if (outer > T->row_hmax) T->row_hmax = outer;
    if (cur_line > T->shared_end) T->shared_end = cur_line;
    int span = (T->cur_col >= 0 && T->cur_col < T->ncols) ? T->cols_span[T->cur_col] : 1;
    if (span < 1) span = 1;
    T->cur_col += span;
    T->cur_cell_box = -1;
    in_cell = false; cur_cell_bcol = 0;
    cur_line = T->shared_end;
    page_y = T->row_top_y + T->row_hmax;
}
/* malformed-HTML recovery: a new cell/row or a row/table close first
   closes whatever cell (then row) is still open in this table */
static void tbl_close_cell_if_open(void) {
    if (tblsp == 0) return;
    tbl_t *T = &tbls[tblsp - 1];
    if (!T->active || T->cur_cell_box < 0) return;
    for (int i = ssp - 1; i >= 0; i--) {
        if (tag_eq(sstack[i].tag, "td") || tag_eq(sstack[i].tag, "th")) {
            int cb = sstack[i].boxidx;
            char tg[14]; scopy(tg, sstack[i].tag, 14);
            flush_if_content();
            cdelta cl; delta_init(&cl);
            pop_elem(tg, &cl);
            box_block_close(cb, &cl);
            tbl_cell_end(cb);
            return;
        }
        if (tag_eq(sstack[i].tag, "tr") || tag_eq(sstack[i].tag, "table")) return;
    }
}
static void tbl_close_row_if_open(void) {
    tbl_close_cell_if_open();
    if (tblsp == 0) return;
    tbl_t *T = &tbls[tblsp - 1];
    if (!T->active || T->row_box < 0) return;
    for (int i = ssp - 1; i >= 0; i--) {
        if (tag_eq(sstack[i].tag, "tr")) {
            int rb = sstack[i].boxidx;
            flush_if_content();
            cdelta cl; delta_init(&cl);
            pop_elem("tr", &cl);
            box_block_close(rb, &cl);
            tbl_row_end(rb);
            return;
        }
        if (tag_eq(sstack[i].tag, "table")) return;
    }
}


static int line_text_px(const char *s, int n, int fspx, int fam);   /* defined with the renderer; used by the layout post-pass (o170 link boxes) */
/* ---- o170: flex machinery ---------------------------------------
 * Two-phase within the streaming parse: fx_container_begin prescans
 * and finalizes the plan (below), then each item is placed from the
 * plan as the parse reaches it. The measuring pass is the only
 * recursive piece and is depth-capped at 6 with small frames (the
 * box machinery itself stays iterative, per the o168 stack rule). */
static bool fx_is_void(const char *tg) {
    return tag_eq(tg, "img") || tag_eq(tg, "input") || tag_eq(tg, "br") || tag_eq(tg, "hr")
        || tag_eq(tg, "link") || tag_eq(tg, "meta") || tag_eq(tg, "base");
}
/* max-content width of an element's content: inline runs sum, block
   children take the max; a child's own margins/padding/border add
   to its contribution. Approximation notes: text is measured
   unwrapped with collapsed-space accounting, and every descendant
   inherits the item's style for want of a real parent chain. */
static int fx_measure(const char *p, const char *tag, const cdelta *par, int cbw, int depth) {
    int maxw = 0, runw = 0;
    int pfs = par && par->fspx > 0 ? par->fspx : FS_DEFAULT;   /* o175: max-content at the item's true font size */
    static char rawtag[1024];
    while (*p) {
        if (*p == '<') {
            if (p[1] == '!' && p[2] == '-' && p[3] == '-') {
                const char *e = p + 4;
                while (*e && !(e[0] == '-' && e[1] == '-' && e[2] == '>')) e++;
                p = *e ? e + 3 : e;
                continue;
            }
            const char *q = p + 1; bool cl = false;
            if (*q == '/') { cl = true; q++; }
            char tg[14]; int ti = 0;
            while (*q && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9')) && ti < 13) { char c = *q; if (c >= 'A' && c <= 'Z') c += 32; tg[ti++] = c; q++; }
            tg[ti] = 0;
            const char *rawe = q; while (*rawe && *rawe != '>') rawe++;
            const char *after = *rawe ? rawe + 1 : rawe;
            if (!tg[0]) { p = after; continue; }
            if (cl) { if (tag_eq(tg, tag)) break; p = after; continue; }
            if (tag_eq(tg, "script") || tag_eq(tg, "style") || tag_eq(tg, "noscript")) { p = skip_element(after, tg); continue; }
            if (tag_eq(tg, "br")) { if (runw > maxw) maxw = runw; runw = 0; p = after; continue; }
            int rl = (int)(rawe - (p + 1)); if (rl > 1020) rl = 1020;
            for (int i2 = 0; i2 < rl; i2++) rawtag[i2] = p[1 + i2];
            rawtag[rl] = 0;
            bool selfclose = rl > 0 && rawtag[rl - 1] == '/';
            char cls[128] = "", id[64] = "", inl[512] = "";
            get_attr(rawtag, "class", cls, 128);
            get_attr(rawtag, "id", id, 64);
            get_attr(rawtag, "style", inl, 512);
            /* o172: chain = live parse chain + this child as target.
               The prescan does not push intermediate elements, so
               selectors reaching across prescan levels lose the
               intermediate ancestors here; the main flow restyles
               every element with the full chain. */
            static cctx_t ch4[41];
            int dep = 0;
            for (int k = 0; k < ctxdepth && dep < 40; k++) ch4[dep++] = ctxstk[k];
            { sdat_t sd; sdat_from(rawtag, tg, &sd); sdat_bare(rawtag, tg, &sd);
              ch4[dep].s = sd; ch4[dep].npsib = 0; ch4[dep].ncust = 0; ch4[dep].nicust = 0; dep++; }
            cdelta ist; style_for(&ist, ch4, dep, inl[0] ? inl : 0, par);
            int pfs = par && par->fspx > 0 ? par->fspx : FS_DEFAULT;
            style_resolve(&ist, pfs);
            int ifs = ist.fspx > 0 ? ist.fspx : FS_DEFAULT;
            int extra = res_len(ist.marl_l, cbw, -1, ifs, false) + res_len(ist.marr_l, cbw, -1, ifs, false)
                      + res_len(ist.padl_l, cbw, -1, ifs, false) + res_len(ist.padr_l, cbw, -1, ifs, false) + 2 * box_bw(&ist);
            bool blk = is_block_tag(tg) || tag_eq(tg, "td") || tag_eq(tg, "th") || ist.disp == 0 || ist.disp == 3 || ist.disp == 7;
            int cw2 = 0;
            if (tag_eq(tg, "img")) { char wb[16] = ""; if (get_attr(rawtag, "width", wb, 16)) cw2 = atoi_s(wb, slen(wb)); }
            else if (!selfclose && !fx_is_void(tg) && depth < 6) cw2 = fx_measure(after, tg, &ist, cbw, depth + 1);
            if (blk) { if (runw > maxw) maxw = runw; runw = 0; int tot = cw2 + extra; if (tot > maxw) maxw = tot; }
            else runw += cw2 + extra;
            p = (selfclose || fx_is_void(tg)) ? after : skip_element(after, tg);
            continue;
        }
        while (*p && *p != '<') {
            if (*p == '&') { u32 cp; int adv = decode_entity(p, &cp); if (adv) { runw += font_advance_fam(cp, pfs, famx_of(par)); p += adv; continue; } }
            int adv = 1; u32 cp = utf8_at(p, &adv);
            runw += font_advance_fam(cp, pfs, famx_of(par));
            p += adv;
        }
    }
    return maxw > runw ? maxw : runw;
}
/* prescan the container's direct children into the plan. Children
   are consumed atomically (skip_element), so any close tag met at
   this level is the container's own. Elements the engine gives no
   box (img/input) cannot be flexed and are counted partial. */
static void fx_prescan(const char *content, fxs_t *F, const cdelta *cst) {
    const char *p = content;
    static char rawtag[1024];
    int ccw = F->cont_cw, cdh = F->cont_defh;
    int cfs = cst->fspx > 0 ? cst->fspx : FS_DEFAULT;
    while (*p) {
        if (*p == '<') {
            if (p[1] == '!' && p[2] == '-' && p[3] == '-') {
                const char *e = p + 4;
                while (*e && !(e[0] == '-' && e[1] == '-' && e[2] == '>')) e++;
                p = *e ? e + 3 : e;
                continue;
            }
            const char *q = p + 1; bool cl = false;
            if (*q == '/') { cl = true; q++; }
            char tg[14]; int ti = 0;
            while (*q && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9')) && ti < 13) { char c = *q; if (c >= 'A' && c <= 'Z') c += 32; tg[ti++] = c; q++; }
            tg[ti] = 0;
            const char *rawe = q; while (*rawe && *rawe != '>') rawe++;
            const char *after = *rawe ? rawe + 1 : rawe;
            if (!tg[0]) { p = after; continue; }
            if (cl) break;   /* container's own close: children were consumed atomically */
            if (tag_eq(tg, "script") || tag_eq(tg, "style") || tag_eq(tg, "noscript") || tag_eq(tg, "title")) { p = skip_element(after, tg); continue; }
            if (tag_eq(tg, "link") || tag_eq(tg, "meta") || tag_eq(tg, "base") || tag_eq(tg, "br") || tag_eq(tg, "hr")) { p = after; continue; }
            int rl = (int)(rawe - (p + 1)); if (rl > 1020) rl = 1020;
            for (int i2 = 0; i2 < rl; i2++) rawtag[i2] = p[1 + i2];
            rawtag[rl] = 0;
            bool selfclose = rl > 0 && rawtag[rl - 1] == '/';
            if (tag_eq(tg, "img") || tag_eq(tg, "input")) { F->part++; p = after; continue; }
            if (!(is_block_tag(tg) || is_styled_inline(tg) || tag_eq(tg, "a") || tag_eq(tg, "td") || tag_eq(tg, "th"))) { p = selfclose ? after : skip_element(after, tg); continue; }
            char cls[128] = "", id[64] = "", inl[512] = "";
            get_attr(rawtag, "class", cls, 128);
            get_attr(rawtag, "id", id, 64);
            get_attr(rawtag, "style", inl, 512);
            static cctx_t ch5[41];
            int dep = 0;
            for (int k = 0; k < ctxdepth && dep < 40; k++) ch5[dep++] = ctxstk[k];
            { sdat_t sd; sdat_from(rawtag, tg, &sd); sdat_bare(rawtag, tg, &sd);
              ch5[dep].s = sd; ch5[dep].npsib = 0; ch5[dep].ncust = 0; ch5[dep].nicust = 0; dep++; }
            cdelta ist; style_for(&ist, ch5, dep, inl[0] ? inl : 0, cst);
            style_resolve(&ist, cfs);
            if (ist.hide == 1 || ist.disp == 5) { p = selfclose ? after : skip_element(after, tg); continue; }
            if (F->n_items >= MAXFITEM) { F->overflow++; p = selfclose ? after : skip_element(after, tg); continue; }
            fxitem_t *it = &F->items[F->n_items];
            int ifs = ist.fspx > 0 ? ist.fspx : FS_DEFAULT;
            it->is_text = false; it->box = -1; it->line = 0;
            it->grow = ist.fgrow >= 0 ? ist.fgrow : 0;
            it->shrink = ist.fshrink >= 0 ? ist.fshrink : 100;
            it->mla = ist.mlauto == 1; it->mra = ist.mrauto == 1;
            it->ml = it->mla ? 0 : res_len(ist.marl_l, ccw, -1, ifs, false);
            it->mr = it->mra ? 0 : res_len(ist.marr_l, ccw, -1, ifs, false);
            it->mt = res_len(ist.mart_l, ccw, -1, ifs, false);
            it->mb = res_len(ist.marb_l, ccw, -1, ifs, false);
            it->pl = res_len(ist.padl_l, ccw, -1, ifs, false);
            it->pr = res_len(ist.padr_l, ccw, -1, ifs, false);
            it->pt = res_len(ist.padt_l, ccw, -1, ifs, false);
            it->pb = res_len(ist.padb_l, ccw, -1, ifs, false);
            it->bw = box_bw(&ist);
            it->minw = len_resolve(ist.minw, ccw, -1, ifs, false);
            it->maxw = len_resolve(ist.maxw, ccw, -1, ifs, false);
            it->minh = len_resolve(ist.minh, ccw, cdh, ifs, true);
            it->maxh = len_resolve(ist.maxh, ccw, cdh, ifs, true);
            it->fself = ist.fself;
            it->cross_spec = len_resolve(ist.w_l, ccw, -1, ifs, false);
            if (ist.fbasis >= 0) it->base = len_resolve(ist.fbasis, ccw, cdh, ifs, !F->row);
            else if (F->row) it->base = it->cross_spec;
            else it->base = len_resolve(ist.h_l, ccw, cdh, ifs, true);
            it->measure = 0;
            if (!selfclose && ((F->row && it->base < 0) || (!F->row && it->cross_spec < 0)))
                it->measure = fx_measure(after, tg, &ist, ccw, 1);
            F->n_items++;
            p = selfclose ? after : skip_element(after, tg);
            continue;
        }
        /* bare text run: an anonymous item */
        int cols = 0; bool nonws = false;
        const char *s = p;
        while (*s && *s != '<') {
            if (*s == '&') { u32 cp; int adv = decode_entity(s, &cp); if (adv) { cols += (cp < 0x800 ? 1 : 2); nonws = true; s += adv; continue; } }
            int adv = 1; u32 cp = utf8_at(s, &adv);
            if (!(cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r')) nonws = true;
            cols += (cp < 0x800 ? 1 : 2);
            s += adv;
        }
        p = s;
        if (nonws) {
            if (F->n_items >= MAXFITEM) { F->overflow++; continue; }
            fxitem_t *it = &F->items[F->n_items];
            it->is_text = true; it->box = -1; it->line = 0;
            it->grow = 0; it->shrink = 100;
            it->mla = false; it->mra = false;
            it->ml = 0; it->mr = 0; it->mt = 0; it->mb = 0;
            it->pl = 0; it->pr = 0; it->pt = 0; it->pb = 0; it->bw = 0;
            it->minw = -1; it->maxw = -1; it->minh = -1; it->maxh = -1;
            it->fself = -1; it->cross_spec = -1;
            it->base = -1; it->measure = cols * cfs / 2;   /* o175: px per column is cfs/2 */
            F->n_items++;
        }
    }
}
static void fx_clamp_main_row(fxitem_t *it) {
    if (it->maxw >= 0 && it->main_c > it->maxw) it->main_c = it->maxw;
    if (it->minw >= 0 && it->main_c < it->minw) it->main_c = it->minw;
    if (it->main_c < 0) it->main_c = 0;
}
/* row: break items into flex lines, then per line distribute free
   space (grow wins over auto margins, which win over justify) or
   shrink on overflow, and assign final x positions. */
static void fx_finalize_row(fxs_t *F) {
    int n = F->n_items;
    for (int i = 0; i < n; i++) {
        fxitem_t *it = &F->items[i];
        int bc = it->base >= 0 ? it->base : it->measure;
        if (it->maxw >= 0 && bc > it->maxw) bc = it->maxw;
        if (it->minw >= 0 && bc < it->minw) bc = it->minw;
        if (bc < 0) bc = 0;
        it->base_c = bc;
    }
    int line = 0, cnt = 0, used = 0;
    for (int i = 0; i < n; i++) {
        fxitem_t *it = &F->items[i];
        int ob = it->base_c + it->pl + it->pr + 2 * it->bw + it->ml + it->mr;
        if (F->wrap && cnt > 0 && used + F->gap_m + ob > F->cont_cw) { line++; cnt = 0; used = 0; }
        it->line = (short)line;
        used += (cnt > 0 ? F->gap_m : 0) + ob;
        cnt++;
    }
    int nlines = n > 0 ? F->items[n - 1].line + 1 : 0;
    for (int L = 0; L < nlines; L++) {
        int first = -1, last = -1, c2 = 0;
        for (int i = 0; i < n; i++) if (F->items[i].line == L) { if (first < 0) first = i; last = i; c2++; }
        if (first < 0) continue;
        int sumob = 0, sumgrow = 0, nauto = 0;
        for (int i = first; i <= last; i++) {
            fxitem_t *it = &F->items[i];
            sumob += it->base_c + it->pl + it->pr + 2 * it->bw + it->ml + it->mr;
            sumgrow += it->grow;
            if (it->mla) nauto++;
            if (it->mra) nauto++;
        }
        int gaps = F->gap_m * (c2 - 1);
        int free = F->cont_cw - sumob - gaps;
        int lead = 0, extra = 0;
        if (free > 0 && sumgrow > 0) {
            int assigned = 0;
            for (int i = first; i <= last; i++) {
                fxitem_t *it = &F->items[i];
                int sh = it->grow > 0 ? free * it->grow / sumgrow : 0;
                it->main_c = it->base_c + sh;
                assigned += sh;
            }
            int rem = free - assigned;
            for (int i = first; i <= last && rem > 0; i++) if (F->items[i].grow > 0) { F->items[i].main_c++; rem--; }
            for (int i = first; i <= last; i++) fx_clamp_main_row(&F->items[i]);
        } else {
            for (int i = first; i <= last; i++) F->items[i].main_c = F->items[i].base_c;
            if (free < 0) {
                long W = 0;
                for (int i = first; i <= last; i++) W += (long)F->items[i].shrink * F->items[i].base_c;
                if (W > 0) {
                    int need = -free;
                    for (int i = first; i <= last; i++) {
                        fxitem_t *it = &F->items[i];
                        it->main_c = it->base_c - (int)((long)need * it->shrink * it->base_c / W);
                    }
                }
            }
            for (int i = first; i <= last; i++) fx_clamp_main_row(&F->items[i]);
            int sum2 = 0;
            for (int i = first; i <= last; i++) { fxitem_t *it = &F->items[i]; sum2 += it->main_c + it->pl + it->pr + 2 * it->bw + it->ml + it->mr; }
            int free2 = F->cont_cw - sum2 - gaps;
            if (free2 > 0) {
                if (nauto > 0) {
                    int per = free2 / nauto, rem = free2 % nauto;
                    for (int i = first; i <= last; i++) {
                        fxitem_t *it = &F->items[i];
                        if (it->mla) { it->ml += per; if (rem > 0) { it->ml++; rem--; } }
                        if (it->mra) { it->mr += per; if (rem > 0) { it->mr++; rem--; } }
                    }
                }
                else if (F->just == 1) lead = free2 / 2;
                else if (F->just == 2) lead = free2;
                else if (F->just == 3) { if (c2 > 1) extra = free2 / (c2 - 1); }
                else if (F->just == 4) { int unit = free2 / c2; lead = unit / 2; extra = unit; }
                else if (F->just == 5) { int unit = free2 / (c2 + 1); lead = unit; extra = unit; }
            }
        }
        int cursor = F->cont_cx + lead;
        for (int i = first; i <= last; i++) {
            fxitem_t *it = &F->items[i];
            it->x = cursor + it->ml;
            cursor += it->ml + it->main_c + it->pl + it->pr + 2 * it->bw + it->mr + F->gap_m + extra;
        }
    }
}
/* column: main sizes are only pre-computable when every item has a
   definite main size and the container has a definite height; then
   grow/justify distribute the free vertical space exactly like the
   row case. With any auto-height item the container stacks items
   naturally (justify/grow cannot be honored pre-layout and are
   counted partial when they were requested against a definite
   container height). Cross widths and x are always finalized here. */
static void fx_finalize_col(fxs_t *F) {
    int n = F->n_items;
    bool alldef = n > 0;
    int sumgrow = 0;
    for (int i = 0; i < n; i++) { if (F->items[i].base < 0) alldef = false; sumgrow += F->items[i].grow; }
    if (F->cont_defh >= 0 && alldef) {
        int sumob = 0;
        for (int i = 0; i < n; i++) { fxitem_t *it = &F->items[i]; sumob += it->base + it->pt + it->pb + 2 * it->bw + it->mt + it->mb; }
        int gaps = F->gap_m * (n - 1);
        int free = F->cont_defh - sumob - gaps;
        if (free > 0 && sumgrow > 0) {
            int assigned = 0;
            for (int i = 0; i < n; i++) {
                fxitem_t *it = &F->items[i];
                int sh = it->grow > 0 ? free * it->grow / sumgrow : 0;
                it->main_c = it->base + sh;
                assigned += sh;
            }
            int rem = free - assigned;
            for (int i = 0; i < n && rem > 0; i++) if (F->items[i].grow > 0) { F->items[i].main_c++; rem--; }
        } else {
            for (int i = 0; i < n; i++) F->items[i].main_c = F->items[i].base;
            if (free < 0) {
                long W = 0;
                for (int i = 0; i < n; i++) W += (long)F->items[i].shrink * F->items[i].base;
                if (W > 0) {
                    int need = -free;
                    for (int i = 0; i < n; i++) { fxitem_t *it = &F->items[i]; it->main_c = it->base - (int)((long)need * it->shrink * it->base / W); }
                }
            } else if (free > 0) {
                if (F->just == 1) F->lead = free / 2;
                else if (F->just == 2) F->lead = free;
                else if (F->just == 3) { if (n > 1) F->extra_between = free / (n - 1); }
                else if (F->just == 4) { int unit = free / n; F->lead = unit / 2; F->extra_between = unit; }
                else if (F->just == 5) { int unit = free / (n + 1); F->lead = unit; F->extra_between = unit; }
            }
        }
        for (int i = 0; i < n; i++) {
            fxitem_t *it = &F->items[i];
            if (it->maxh >= 0 && it->main_c > it->maxh) it->main_c = it->maxh;
            if (it->minh >= 0 && it->main_c < it->minh) it->main_c = it->minh;
            if (it->main_c < 0) it->main_c = 0;
        }
    } else {
        for (int i = 0; i < n; i++) F->items[i].main_c = F->items[i].base;
        if (F->cont_defh >= 0 && n > 0 && (F->just != 0 || sumgrow > 0)) F->part++;
    }
    for (int i = 0; i < n; i++) {
        fxitem_t *it = &F->items[i];
        int al = it->fself >= 0 ? it->fself : F->align;
        if (al == 4) al = 1;
        int cw;
        if (it->cross_spec >= 0) cw = it->cross_spec;
        else if (al == 0) cw = F->cont_cw - it->ml - it->mr - it->pl - it->pr - 2 * it->bw;
        else {
            cw = it->measure;
            int mx = F->cont_cw - it->ml - it->mr - it->pl - it->pr - 2 * it->bw;
            if (cw > mx) cw = mx;
        }
        if (it->maxw >= 0 && cw > it->maxw) cw = it->maxw;
        if (it->minw >= 0 && cw < it->minw) cw = it->minw;
        if (cw < 0) cw = 0;
        it->cw = cw;
        int ow = cw + it->pl + it->pr + 2 * it->bw + it->ml + it->mr;
        if (al == 2) it->x = F->cont_cx + (F->cont_cw - ow) / 2 + it->ml;
        else if (al == 3) it->x = F->cont_cx + F->cont_cw - ow + it->ml;
        else it->x = F->cont_cx + it->ml;
    }
}
/* close the current flex line: apply cross-axis alignment to the
   line's item boxes (and their subtrees). Returns the effective
   cross size of the line. Subtree ranges are the boxes between one
   item's box and the next item's box in this line; `limit` bounds
   the last item's range (the next line's first box may already
   exist when this runs from fx_item_begin). */
static int fx_line_close(fxs_t *F, int limit) {
    int eff = F->line_cross;
    if (!F->wrap && F->cont_defh >= 0 && eff < F->cont_defh) eff = F->cont_defh;
    for (int j = 0; j < F->n_line_items; j++) {
        int bi = F->line_items[j];
        fxitem_t *it = &F->items[F->line_plans[j]];
        box_t *b = &boxes[bi];
        int al = it->fself >= 0 ? it->fself : F->align;
        if (al == 4) al = 1;
        int outer = it->mt + b->h + it->mb;
        int dy = 0;
        if (al == 0) {   /* stretch: auto-height items take the line's cross size */
            if (b->def_h < 0) {
                int nh = eff - it->mt - it->mb; if (nh < 0) nh = 0;
                int top = b->cy - b->y;
                int bot = b->h - top - b->ch; if (bot < 0) bot = 0;
                b->h = nh;
                b->ch = nh - top - bot; if (b->ch < 0) b->ch = 0;
            }
        }
        else if (al == 2) dy = (eff - outer) / 2;
        else if (al == 3) dy = eff - outer;
        if (dy != 0) {
            int end = (j + 1 < F->n_line_items) ? F->line_items[j + 1] : limit;
            if (end > limit) end = limit;
            for (int k = bi; k < end; k++) { boxes[k].y += dy; boxes[k].cy += dy; }
        }
    }
    F->n_line_items = 0;
    return eff;
}
static void fx_container_begin(const char *content, int bi, const cdelta *st) {
    if (fxsp >= FX_DEPTH || bi < 0) { flex_deg++; return; }
    fxs_t *F = &fxs[fxsp];
    box_t *cb = &boxes[bi];
    F->cont_box = bi; F->cst = *st;
    int dir = st->fdir >= 0 ? st->fdir : 0;
    F->part = 0;
    if (dir == 1 || dir == 3) { F->part++; dir &= 2; }   /* reverse: normal direction, counted partial */
    F->row = (dir == 0);
    F->wrap = st->fwrap == 1;
    if (!F->row && F->wrap) { F->part++; F->wrap = false; }
    F->just = st->fjust >= 0 ? st->fjust : 0;
    F->align = st->falign >= 0 ? st->falign : 0;
    if (F->align == 4) { F->part++; F->align = 1; }      /* baseline -> flex-start */
    int fs = st->fspx > 0 ? st->fspx : FS_DEFAULT;
    int gapr = res_len(st->gapr_l, cb->cw, cb->def_h, fs, true);
    int gapc = res_len(st->gapc_l, cb->cw, cb->def_h, fs, false);
    F->gap_m = F->row ? gapc : gapr;
    F->gap_x = F->row ? gapr : gapc;
    F->cont_cx = cb->cx; F->cont_cw = cb->cw; F->cont_cy = cb->cy; F->cont_defh = cb->def_h;
    F->n_items = 0; F->next_item = 0; F->matched = 0; F->overflow = 0;
    F->cur_item_box = -1; F->cur_item_plan = -1;
    F->cur_line_idx = 0;
    F->line_start_line = cur_line; F->shared_end = cur_line;
    F->line_top = cb->cy; F->line_cross = 0; F->n_line_items = 0;
    F->lead = 0; F->extra_between = 0;
    F->saved_incell = in_cell; F->saved_cx = tbl_row_cx; F->saved_end = tbl_shared_end; F->saved_bcol = cur_cell_bcol;
    fx_prescan(content, F, st);
    if (F->row) fx_finalize_row(F); else fx_finalize_col(F);
    F->active = true;
    fxsp++;
    flex_used++;
    if (!F->row && F->lead > 0) spacer_line(F->lead, st->bg != 0xFFFFFFFFu ? st->bg : page_bg);
}
static void fx_item_begin(int bi, const cdelta *st) {
    (void)st;
    if (fxsp == 0 || bi < 0) return;
    fxs_t *F = &fxs[fxsp - 1];
    if (!F->active || F->cur_item_plan < 0) return;
    fxitem_t *it = &F->items[F->cur_item_plan];
    F->cur_item_box = bi;
    it->box = bi;
    if (!F->row) return;
    if (it->line != F->cur_line_idx) {
        int eff = fx_line_close(F, bi);
        F->line_top += eff + F->gap_x;
        F->cur_line_idx = it->line;
        F->line_start_line = F->shared_end;
        F->line_cross = 0;
    }
    /* the shared-line context (same globals the table code uses) */
    in_cell = true;
    tbl_row_cx = F->cont_cx;
    tbl_shared_end = F->shared_end;
    cur_cell_bcol = (boxes[bi].cx - F->cont_cx) / 8; if (cur_cell_bcol < 0) cur_cell_bcol = 0;
    cur_line = F->line_start_line;
    page_y = F->line_top;
    boxes[bi].bx0 = (short)slen(lines[cur_line]);
    boxes[bi].line0 = (short)cur_line;
    if (boxes[bi].elidx >= 0) els[boxes[bi].elidx].line0 = (short)cur_line;
    if (!boxes[bi].is_block) {   /* inline item: no box_block_open will run */
        boxes[bi].y = F->line_top + it->mt;
        boxes[bi].cy = boxes[bi].y + boxes[bi].bw + it->pt;
        page_y = boxes[bi].cy;
    }
}
static void fx_item_end(int bi) {
    if (fxsp == 0 || bi < 0) return;
    fxs_t *F = &fxs[fxsp - 1];
    if (!F->active || F->cur_item_box != bi || F->cur_item_plan < 0) return;
    fxitem_t *it = &F->items[F->cur_item_plan];
    box_t *b = &boxes[bi];
    if (F->row) {
        if (!b->is_block) {   /* inline item: height from the flow cursor */
            flush_if_content();
            b->ch = page_y - b->cy; if (b->ch < 0) b->ch = 0;
            b->h = (b->cy - b->y) + b->ch + b->bw + it->pb;
        } else if (b->h < 0) {   /* block item closed implicitly */
            b->ch = page_y - b->cy; if (b->ch < 0) b->ch = 0;
            b->h = (b->cy - b->y) + b->ch + b->bw + it->pb;
        }
        int outer = it->mt + b->h + it->mb;
        if (outer > F->line_cross) F->line_cross = outer;
        if (F->n_line_items < MAXFITEM) { F->line_items[F->n_line_items] = bi; F->line_plans[F->n_line_items] = F->cur_item_plan; F->n_line_items++; }
        if (cur_line > F->shared_end) F->shared_end = cur_line;
        cur_line = F->shared_end;
        page_y = F->line_top + F->line_cross;
    } else {
        /* column: the main-axis gap lands as a spacer after each
           item but the last (justify distribution rides along) */
        if (F->next_item < F->n_items && F->gap_m + F->extra_between > 0)
            spacer_line(F->gap_m + F->extra_between, F->cst.bg != 0xFFFFFFFFu ? F->cst.bg : page_bg);
    }
    F->cur_item_box = -1;
    F->cur_item_plan = -1;
}
static bool fx_text_is_ws(const char *s, int n) {
    for (int i = 0; i < n; i++) if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r') return false;
    return true;
}
/* an anonymous text item in a row container: written onto the
   shared lines at its planned byte column, like an element item */
static void fx_text_run(fxs_t *F, const char *tbuf, int o) {
    fxitem_t *it = &F->items[F->next_item];
    if (it->line != F->cur_line_idx) {
        int eff = fx_line_close(F, nboxes);
        F->line_top += eff + F->gap_x;
        F->cur_line_idx = it->line;
        F->line_start_line = F->shared_end;
        F->line_cross = 0;
    }
    in_cell = true;
    tbl_row_cx = F->cont_cx;
    tbl_shared_end = F->shared_end;
    cur_cell_bcol = (it->x - F->cont_cx) / 8; if (cur_cell_bcol < 0) cur_cell_bcol = 0;
    cur_line = F->line_start_line;
    page_y = F->line_top;
    emit_text(tbuf, o);
    flush_if_content();
    int h = page_y - F->line_top;
    if (h > F->line_cross) F->line_cross = h;
    if (cur_line > F->shared_end) F->shared_end = cur_line;
    cur_line = F->shared_end;
    page_y = F->line_top + F->line_cross;
    F->next_item++;
    F->matched++;
}
static void fx_container_end(int bi) {
    if (fxsp == 0 || bi < 0) return;
    fxs_t *F = &fxs[fxsp - 1];
    if (!F->active || F->cont_box != bi) return;
    if (F->cur_item_box >= 0) fx_item_end(F->cur_item_box);
    if (F->row) fx_line_close(F, nboxes);
    in_cell = F->saved_incell; tbl_row_cx = F->saved_cx; tbl_shared_end = F->saved_end; cur_cell_bcol = F->saved_bcol;
    /* o170: a definite-height container taller than its content
       extends the parent flow to its bottom edge (the o169 rule);
       box_block_close's own spacer was swallowed because the
       shared-line context (in_cell) is only restored here */
    if (!in_cell) {
        int adv = boxes[bi].y + boxes[bi].h - page_y;
        if (adv > 0) spacer_line(adv, F->cst.bg != 0xFFFFFFFFu ? F->cst.bg : page_bg);
    }
    if (F->overflow > 0) { if (F->matched == 0) flex_deg++; else F->part++; }
    flex_part += F->part;
    F->active = false;
    fxsp--;
}


/* ---- o173: grid machinery ---------------------------------------
 * Same two-phase contract as flex: gd_container_begin prescans the
 * container's direct children into a plan and finalizes placement
 * (tracks, auto-placement, item x/width) before any item is laid
 * out; items then share line indices per grid row through the
 * table/flex shared-line globals. Track sizing policy:
 *   definite tracks (px/%/em/...) resolve against the container;
 *   auto tracks take the widest single-span item's outer
 *   max-content estimate (multi-span items do not size tracks);
 *   fr tracks split what remains (after definite + auto + gaps)
 *   by weight, remainders +1 in order -- the flex distribution.
 * Rows: template-rows definite heights win; fr rows split the
 * container's definite height the same way (without one they fall
 * back to content height, counted); implicit rows size by content
 * (the row's tallest item outer height). Placement: items with a
 * definite column and/or row are placed first, then auto items
 * flow row-major from a cursor (grid-auto-flow: row). Overlaps and
 * capacity overflows are counted, never silently honored. */
static void gd_prescan(const char *content, gds_t *G, const cdelta *cst) {
    const char *p = content;
    static char rawtag[1024];
    int ccw = G->cont_cw, cdh = G->cont_defh;
    int cfs = cst->fspx > 0 ? cst->fspx : FS_DEFAULT;
    while (*p) {
        if (*p == '<') {
            if (p[1] == '!' && p[2] == '-' && p[3] == '-') {
                const char *e = p + 4;
                while (*e && !(e[0] == '-' && e[1] == '-' && e[2] == '>')) e++;
                p = *e ? e + 3 : e;
                continue;
            }
            const char *q = p + 1; bool cl = false;
            if (*q == '/') { cl = true; q++; }
            char tg[14]; int ti = 0;
            while (*q && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9')) && ti < 13) { char c = *q; if (c >= 'A' && c <= 'Z') c += 32; tg[ti++] = c; q++; }
            tg[ti] = 0;
            const char *rawe = q; while (*rawe && *rawe != '>') rawe++;
            const char *after = *rawe ? rawe + 1 : rawe;
            if (!tg[0]) { p = after; continue; }
            if (cl) break;   /* container's own close */
            if (tag_eq(tg, "script") || tag_eq(tg, "style") || tag_eq(tg, "noscript") || tag_eq(tg, "title")) { p = skip_element(after, tg); continue; }
            if (tag_eq(tg, "link") || tag_eq(tg, "meta") || tag_eq(tg, "base") || tag_eq(tg, "br") || tag_eq(tg, "hr")) { p = after; continue; }
            int rl = (int)(rawe - (p + 1)); if (rl > 1020) rl = 1020;
            for (int i2 = 0; i2 < rl; i2++) rawtag[i2] = p[1 + i2];
            rawtag[rl] = 0;
            bool selfclose = rl > 0 && rawtag[rl - 1] == '/';
            if (tag_eq(tg, "img") || tag_eq(tg, "input")) { G->part++; p = after; continue; }
            if (!(is_block_tag(tg) || is_styled_inline(tg) || tag_eq(tg, "a") || tag_eq(tg, "td") || tag_eq(tg, "th"))) { p = selfclose ? after : skip_element(after, tg); continue; }
            char cls[128] = "", id[64] = "", inl[512] = "";
            get_attr(rawtag, "class", cls, 128);
            get_attr(rawtag, "id", id, 64);
            get_attr(rawtag, "style", inl, 512);
            static cctx_t ch6[41];
            int dep = 0;
            for (int k = 0; k < ctxdepth && dep < 40; k++) ch6[dep++] = ctxstk[k];
            { sdat_t sd; sdat_from(rawtag, tg, &sd); sdat_bare(rawtag, tg, &sd);
              ch6[dep].s = sd; ch6[dep].npsib = 0; ch6[dep].ncust = 0; ch6[dep].nicust = 0; dep++; }
            cdelta ist; style_for(&ist, ch6, dep, inl[0] ? inl : 0, cst);
            style_resolve(&ist, cfs);
            if (ist.hide == 1 || ist.disp == 5) { p = selfclose ? after : skip_element(after, tg); continue; }
            if (G->n_items >= MAXGITEM) { G->overflow++; p = selfclose ? after : skip_element(after, tg); continue; }
            gditem_t *it = &G->items[G->n_items];
            int ifs = ist.fspx > 0 ? ist.fspx : FS_DEFAULT;
            it->is_text = false; it->box = -1;
            it->ml = res_len(ist.marl_l, ccw, -1, ifs, false);
            it->mr = res_len(ist.marr_l, ccw, -1, ifs, false);
            it->mt = res_len(ist.mart_l, ccw, -1, ifs, false);
            it->mb = res_len(ist.marb_l, ccw, -1, ifs, false);
            it->pl = res_len(ist.padl_l, ccw, -1, ifs, false);
            it->pr = res_len(ist.padr_l, ccw, -1, ifs, false);
            it->pt = res_len(ist.padt_l, ccw, -1, ifs, false);
            it->pb = res_len(ist.padb_l, ccw, -1, ifs, false);
            it->bw = box_bw(&ist);
            it->minw = len_resolve(ist.minw, ccw, -1, ifs, false);
            it->maxw = len_resolve(ist.maxw, ccw, -1, ifs, false);
            it->minh = len_resolve(ist.minh, ccw, cdh, ifs, true);
            it->maxh = len_resolve(ist.maxh, ccw, cdh, ifs, true);
            it->self = ist.fself;
            if (it->self == 4) { it->self = 1; G->part++; }   /* baseline -> start */
            it->cs = ist.gcol_s; it->ce = ist.gcol_e;
            it->rs = ist.grow_s; it->re = ist.grow_e;
            it->wspec = len_resolve(ist.w_l, ccw, -1, ifs, false);
            it->hspec = len_resolve(ist.h_l, ccw, cdh, ifs, true);
            it->col = -1; it->row = -1; it->cspan = 1; it->rspan = 1;
            it->x = 0; it->cw = 0; it->defh = it->hspec;
            it->measure = 0;
            if (!selfclose && it->wspec < 0)
                it->measure = fx_measure(after, tg, &ist, ccw, 1);
            G->n_items++;
            p = selfclose ? after : skip_element(after, tg);
            continue;
        }
        /* bare text run: an anonymous item */
        int cols = 0; bool nonws = false;
        const char *s = p;
        while (*s && *s != '<') {
            if (*s == '&') { u32 cp; int adv = decode_entity(s, &cp); if (adv) { cols += (cp < 0x800 ? 1 : 2); nonws = true; s += adv; continue; } }
            int adv = 1; u32 cp = utf8_at(s, &adv);
            if (!(cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r')) nonws = true;
            cols += (cp < 0x800 ? 1 : 2);
            s += adv;
        }
        p = s;
        if (nonws) {
            if (G->n_items >= MAXGITEM) { G->overflow++; continue; }
            gditem_t *it = &G->items[G->n_items];
            it->is_text = true; it->box = -1;
            it->ml = 0; it->mr = 0; it->mt = 0; it->mb = 0;
            it->pl = 0; it->pr = 0; it->pt = 0; it->pb = 0; it->bw = 0;
            it->minw = -1; it->maxw = -1; it->minh = -1; it->maxh = -1;
            it->self = -1;
            it->cs = -1; it->ce = -1; it->rs = -1; it->re = -1;
            it->wspec = -1; it->hspec = -1;
            it->col = -1; it->row = -1; it->cspan = 1; it->rspan = 1;
            it->x = 0; it->cw = 0; it->defh = -1;
            it->measure = cols * cfs / 2;   /* o175: px per column is cfs/2 */
            G->n_items++;
        }
    }
}
static void gd_finalize(gds_t *G, const cdelta *cst) {
    int n = G->n_items;
    int cfs = cst->fspx > 0 ? cst->fspx : FS_DEFAULT;
    /* spans + definite positions from the raw placement values */
    for (int i = 0; i < n; i++) {
        gditem_t *it = &G->items[i];
        if (it->cs >= 1 && it->ce >= 1) { it->col = it->cs - 1; it->cspan = it->ce - it->cs; }
        else if (it->cs >= 1) { it->col = it->cs - 1; it->cspan = it->ce <= -2 ? -it->ce : 1; }
        else if (it->ce <= -2) it->cspan = -it->ce;
        else if (it->cs <= -2) it->cspan = -it->cs;
        if (it->cspan < 1) it->cspan = 1;
        if (it->rs >= 1 && it->re >= 1) { it->row = it->rs - 1; it->rspan = it->re - it->rs; }
        else if (it->rs >= 1) { it->row = it->rs - 1; it->rspan = it->re <= -2 ? -it->re : 1; }
        else if (it->re <= -2) it->rspan = -it->re;
        else if (it->rs <= -2) it->rspan = -it->rs;
        if (it->rspan < 1) it->rspan = 1;
        if (it->rspan > 1) G->part++;   /* row spans are placed but their height merges into the first row's track (documented) */
    }
    int ncol = cst->ngtc;
    if (ncol == 0) {
        ncol = 1;
        for (int i = 0; i < n; i++) if (G->items[i].col >= 0) { int e = G->items[i].col + G->items[i].cspan; if (e > ncol) ncol = e; }
    } else {
        for (int i = 0; i < n; i++) if (G->items[i].col >= 0) { int e = G->items[i].col + G->items[i].cspan; if (e > ncol) ncol = e; }   /* implicit columns */
    }
    if (ncol > MAXGCOL) { ncol = MAXGCOL; G->part++; }
    G->ncol = ncol;
    for (int i = 0; i < n; i++) {
        gditem_t *it = &G->items[i];
        if (it->cspan > ncol) it->cspan = ncol;
        if (it->col >= 0 && it->col + it->cspan > ncol) { it->col = ncol - it->cspan; if (it->col < 0) it->col = 0; G->part++; }
        if (it->row >= MAXGROW) { it->row = MAXGROW - 1; G->part++; }
    }
    /* occupancy + placement */
    static u8 occ[MAXGROW][MAXGCOL];
    for (int r = 0; r < MAXGROW; r++) for (int c = 0; c < MAXGCOL; c++) occ[r][c] = 0;
    /* pass 1: both axes definite */
    for (int i = 0; i < n; i++) {
        gditem_t *it = &G->items[i];
        if (it->col < 0 || it->row < 0) continue;
        for (int r = it->row; r < it->row + it->rspan && r < MAXGROW; r++)
            for (int c = it->col; c < it->col + it->cspan && c < MAXGCOL; c++) { if (occ[r][c]) G->part++; occ[r][c] = 1; }
    }
    /* pass 2: definite row, auto column */
    for (int i = 0; i < n; i++) {
        gditem_t *it = &G->items[i];
        if (it->row < 0 || it->col >= 0) continue;
        int placed = -1;
        for (int c = 0; c + it->cspan <= ncol; c++) {
            bool free = true;
            for (int k = 0; k < it->cspan; k++) if (occ[it->row][c + k]) { free = false; break; }
            if (free) { placed = c; break; }
        }
        if (placed < 0) { placed = 0; G->part++; }
        it->col = placed;
        for (int k = 0; k < it->cspan; k++) occ[it->row][placed + k] = 1;
    }
    /* pass 3: definite column, auto row */
    for (int i = 0; i < n; i++) {
        gditem_t *it = &G->items[i];
        if (it->col < 0 || it->row >= 0) continue;
        int placed = -1;
        for (int r = 0; r < MAXGROW; r++) {
            bool free = true;
            for (int k = 0; k < it->cspan; k++) if (occ[r][it->col + k]) { free = false; break; }
            if (free) { placed = r; break; }
        }
        if (placed < 0) { placed = MAXGROW - 1; G->part++; }
        it->row = placed;
        for (int k = 0; k < it->cspan; k++) occ[placed][it->col + k] = 1;
    }
    /* pass 4: fully auto, row-major cursor */
    { int cr = 0, cc = 0;
      for (int i = 0; i < n; i++) {
        gditem_t *it = &G->items[i];
        if (it->col >= 0) continue;
        int pr = -1, pc = -1;
        for (int r = cr; r < MAXGROW && pr < 0; r++) {
            for (int c = (r == cr ? cc : 0); c + it->cspan <= ncol; c++) {
                bool free = true;
                for (int k = 0; k < it->cspan; k++) if (occ[r][c + k]) { free = false; break; }
                if (free) { pr = r; pc = c; break; }
            }
        }
        if (pr < 0) { pr = MAXGROW - 1; pc = 0; G->part++; }
        it->row = pr; it->col = pc;
        for (int k = 0; k < it->cspan; k++) occ[pr][pc + k] = 1;
        cr = pr; cc = pc + it->cspan;
        if (cc >= ncol) { cr++; cc = 0; }
      } }
    /* column track widths */
    int isfr[MAXGCOL]; int frw[MAXGCOL];
    int sumfix = 0, sumfr = 0;
    for (int c = 0; c < ncol; c++) {
        isfr[c] = 0; frw[c] = 0; G->colw[c] = 0;
        int spec = c < cst->ngtc ? cst->gtc[c] : -1;
        if (((spec >> 28) & 0xF) == LU_FR) { isfr[c] = 1; frw[c] = spec & 0x0FFFFFFF; sumfr += frw[c]; continue; }
        int v = spec >= 0 ? len_resolve(spec, G->cont_cw, -1, cfs, false) : -1;
        if (v >= 0) { G->colw[c] = v; sumfix += v; continue; }
        /* auto: widest single-span item's outer max-content */
        int mx = 0;
        for (int i = 0; i < n; i++) {
            gditem_t *it = &G->items[i];
            if (it->col != c || it->cspan != 1) continue;
            int need = (it->wspec >= 0 ? it->wspec : it->measure) + it->pl + it->pr + 2 * it->bw + it->ml + it->mr;
            if (need > mx) mx = need;
        }
        G->colw[c] = mx; sumfix += mx;
    }
    if (sumfr > 0) {
        int rem = G->cont_cw - sumfix - G->gap_c * (ncol - 1);
        if (rem < 0) rem = 0;
        int assigned = 0;
        for (int c = 0; c < ncol; c++) if (isfr[c]) { G->colw[c] = rem * frw[c] / sumfr; assigned += G->colw[c]; }
        int left = rem - assigned;
        for (int c = 0; c < ncol && left > 0; c++) if (isfr[c]) { G->colw[c]++; left--; }
    }
    /* definite row heights (px-like specs; fr handled below) */
    G->nrowdef = cst->ngtr;
    { int rfr[MAXGROW]; int sumrfr = 0, sumrfix = 0;
      for (int r = 0; r < MAXGROW; r++) {
          G->rowspec[r] = -1; rfr[r] = 0;
          if (r < cst->ngtr) {
              int spec = cst->gtr[r];
              if (((spec >> 28) & 0xF) == LU_FR) { rfr[r] = spec & 0x0FFFFFFF; sumrfr += rfr[r]; continue; }
              int v = spec >= 0 ? len_resolve(spec, G->cont_cw, G->cont_defh, cfs, true) : -1;
              if (v >= 0) { G->rowspec[r] = v; sumrfix += v; }
          }
      }
      if (sumrfr > 0) {
          if (G->cont_defh >= 0) {
              int nrows = 0;
              for (int i = 0; i < n; i++) { int e = G->items[i].row + 1; if (e > nrows) nrows = e; }
              int rem = G->cont_defh - sumrfix - G->gap_r * (nrows > 0 ? nrows - 1 : 0);
              if (rem < 0) rem = 0;
              int assigned = 0;
              for (int r = 0; r < MAXGROW; r++) if (rfr[r] > 0) { G->rowspec[r] = rem * rfr[r] / sumrfr; assigned += G->rowspec[r]; }
              int left = rem - assigned;
              for (int r = 0; r < MAXGROW && left > 0; r++) if (rfr[r] > 0) { G->rowspec[r]++; left--; }
          } else G->part++;   /* fr rows without a definite container height: content-sized */
      } }
    /* item x / content width within the spanned tracks */
    for (int i = 0; i < n; i++) {
        gditem_t *it = &G->items[i];
        int tx = G->cont_cx;
        for (int c = 0; c < it->col; c++) tx += G->colw[c] + G->gap_c;
        int spanw = 0;
        for (int c = it->col; c < it->col + it->cspan && c < ncol; c++) spanw += G->colw[c];
        spanw += G->gap_c * (it->cspan - 1);
        if (it->wspec >= 0) {
            int cw = it->wspec;
            if (it->maxw >= 0 && cw > it->maxw) cw = it->maxw;
            if (it->minw >= 0 && cw < it->minw) cw = it->minw;
            int boxw = cw + it->pl + it->pr + 2 * it->bw;
            int avail = spanw - it->ml - it->mr;
            int off = 0;
            if (G->jitems == 2) off = (avail - boxw) / 2;
            else if (G->jitems == 3) off = avail - boxw;
            if (off < 0) off = 0;
            it->x = tx + it->ml + off;
            it->cw = cw;
        } else {
            int cw = spanw - it->ml - it->mr - it->pl - it->pr - 2 * it->bw;
            if (it->maxw >= 0 && cw > it->maxw) cw = it->maxw;
            if (it->minw >= 0 && cw < it->minw) cw = it->minw;
            if (cw < 0) cw = 0;
            it->x = tx + it->ml;
            it->cw = cw;
        }
        /* x stores the BORDER-box x (box_begin adds border+padding) */
        it->x -= 0;   /* border x = track x + margin + justify offset (already in) */
    }
    /* item border-box x must be it->x; box_begin sets b->cx = b->x + bw + pl,
       so convert: plan x is border-box x */
}
static void gd_container_begin(const char *content, int bi, const cdelta *st) {
    if (gdsp >= GD_DEPTH || bi < 0) { grid_deg++; return; }
    gds_t *G = &gds[gdsp];
    box_t *cb = &boxes[bi];
    G->cont_box = bi; G->cst = *st;
    G->part = 0;
    G->align = st->falign >= 0 ? st->falign : 0;
    if (G->align == 4) { G->part++; G->align = 1; }      /* baseline -> start */
    G->jitems = st->jitems >= 0 ? st->jitems : 0;
    int fs = st->fspx > 0 ? st->fspx : FS_DEFAULT;
    G->gap_r = res_len(st->gapr_l, cb->cw, cb->def_h, fs, true);
    G->gap_c = res_len(st->gapc_l, cb->cw, cb->def_h, fs, false);
    G->cont_cx = cb->cx; G->cont_cw = cb->cw; G->cont_cy = cb->cy; G->cont_defh = cb->def_h;
    G->n_items = 0; G->next_item = 0; G->matched = 0; G->overflow = 0;
    G->cur_item_box = -1; G->cur_item_plan = -1;
    G->cur_row = 0;
    G->line_start_line = cur_line; G->shared_end = cur_line;
    G->line_top = cb->cy; G->line_cross = 0; G->n_line_items = 0;
    for (int r = 0; r < MAXGROW; r++) G->row_top[r] = -1;
    G->row_top[0] = cb->cy;
    G->saved_incell = in_cell; G->saved_cx = tbl_row_cx; G->saved_end = tbl_shared_end; G->saved_bcol = cur_cell_bcol;
    gd_prescan(content, G, st);
    gd_finalize(G, st);
    G->active = true;
    gdsp++;
    grid_used++;
}
/* close the current grid row: apply align-items to the row's item
   boxes (and their subtrees). Returns the row's effective track
   height (the definite rowspec when one exists). */
static int gd_line_close(gds_t *G, int limit) {
    int eff = G->line_cross;
    int defh = (G->cur_row >= 0 && G->cur_row < MAXGROW) ? G->rowspec[G->cur_row] : -1;
    if (defh >= 0) eff = defh;
    for (int j = 0; j < G->n_line_items; j++) {
        int bi = G->line_items[j];
        gditem_t *it = &G->items[G->line_plans[j]];
        box_t *b = &boxes[bi];
        int al = it->self >= 0 ? it->self : G->align;
        if (al == 4) al = 1;
        int outer = it->mt + b->h + it->mb;
        int dy = 0;
        if (al == 0) {   /* stretch: auto-height items take the row height */
            if (b->def_h < 0) {
                int nh = eff - it->mt - it->mb; if (nh < 0) nh = 0;
                int top = b->cy - b->y;
                int bot = b->h - top - b->ch; if (bot < 0) bot = 0;
                b->h = nh;
                b->ch = nh - top - bot; if (b->ch < 0) b->ch = 0;
            }
        }
        else if (al == 2) dy = (eff - outer) / 2;
        else if (al == 3) dy = eff - outer;
        if (dy != 0) {
            int end = (j + 1 < G->n_line_items) ? G->line_items[j + 1] : limit;
            if (end > limit) end = limit;
            for (int k = bi; k < end; k++) { boxes[k].y += dy; boxes[k].cy += dy; }
        }
    }
    G->n_line_items = 0;
    return eff;
}
static void gd_row_switch(gds_t *G, gditem_t *it, int limit_box) {
    if (it->row == G->cur_row) return;
    int eff = gd_line_close(G, limit_box);
    if (G->row_top[it->row] >= 0) {
        /* an out-of-order explicit placement revisits a closed row:
           its items append at the recorded top on fresh lines */
        G->line_top = G->row_top[it->row];
        G->part++;
    } else {
        G->line_top += eff + G->gap_r;
        G->row_top[it->row] = G->line_top;
    }
    G->cur_row = it->row;
    G->line_start_line = G->shared_end;
    G->line_cross = 0;
}
static void gd_item_begin(int bi, const cdelta *st) {
    (void)st;
    if (gdsp == 0 || bi < 0) return;
    gds_t *G = &gds[gdsp - 1];
    if (!G->active || G->cur_item_plan < 0) return;
    gditem_t *it = &G->items[G->cur_item_plan];
    G->cur_item_box = bi;
    it->box = bi;
    gd_row_switch(G, it, bi);
    /* the shared-line context (same globals the table code uses) */
    in_cell = true;
    tbl_row_cx = G->cont_cx;
    tbl_shared_end = G->shared_end;
    cur_cell_bcol = (boxes[bi].cx - G->cont_cx) / 8; if (cur_cell_bcol < 0) cur_cell_bcol = 0;
    cur_line = G->line_start_line;
    page_y = G->line_top;
    boxes[bi].bx0 = (short)slen(lines[cur_line]);
    boxes[bi].line0 = (short)cur_line;
    if (boxes[bi].elidx >= 0) els[boxes[bi].elidx].line0 = (short)cur_line;
    if (!boxes[bi].is_block) {   /* inline item: no box_block_open will run */
        boxes[bi].y = G->line_top + it->mt;
        boxes[bi].cy = boxes[bi].y + boxes[bi].bw + it->pt;
        page_y = boxes[bi].cy;
    }
}
static void gd_item_end(int bi) {
    if (gdsp == 0 || bi < 0) return;
    gds_t *G = &gds[gdsp - 1];
    if (!G->active || G->cur_item_box != bi || G->cur_item_plan < 0) return;
    gditem_t *it = &G->items[G->cur_item_plan];
    box_t *b = &boxes[bi];
    if (!b->is_block) {   /* inline item: height from the flow cursor */
        flush_if_content();
        b->ch = page_y - b->cy; if (b->ch < 0) b->ch = 0;
        b->h = (b->cy - b->y) + b->ch + b->bw + it->pb;
    } else if (b->h < 0) {   /* block item closed implicitly */
        b->ch = page_y - b->cy; if (b->ch < 0) b->ch = 0;
        b->h = (b->cy - b->y) + b->ch + b->bw + it->pb;
    }
    int outer = it->mt + b->h + it->mb;
    if (outer > G->line_cross) G->line_cross = outer;
    if (G->n_line_items < MAXGITEM) { G->line_items[G->n_line_items] = bi; G->line_plans[G->n_line_items] = G->cur_item_plan; G->n_line_items++; }
    if (cur_line > G->shared_end) G->shared_end = cur_line;
    cur_line = G->shared_end;
    page_y = G->line_top + G->line_cross;
    G->cur_item_box = -1;
    G->cur_item_plan = -1;
}
/* an anonymous text item in a grid container: written onto the
   shared lines at its planned byte column, like an element item */
static void gd_text_run(gds_t *G, const char *tbuf, int o) {
    gditem_t *it = &G->items[G->next_item];
    gd_row_switch(G, it, nboxes);
    in_cell = true;
    tbl_row_cx = G->cont_cx;
    tbl_shared_end = G->shared_end;
    cur_cell_bcol = (it->x - G->cont_cx) / 8; if (cur_cell_bcol < 0) cur_cell_bcol = 0;
    cur_line = G->line_start_line;
    page_y = G->line_top;
    emit_text(tbuf, o);
    flush_if_content();
    int h = page_y - G->line_top;
    if (h > G->line_cross) G->line_cross = h;
    if (cur_line > G->shared_end) G->shared_end = cur_line;
    cur_line = G->shared_end;
    page_y = G->line_top + G->line_cross;
    G->next_item++;
    G->matched++;
}
static void gd_container_end(int bi) {
    if (gdsp == 0 || bi < 0) return;
    gds_t *G = &gds[gdsp - 1];
    if (!G->active || G->cont_box != bi) return;
    if (G->cur_item_box >= 0) gd_item_end(G->cur_item_box);
    gd_line_close(G, nboxes);
    in_cell = G->saved_incell; tbl_row_cx = G->saved_cx; tbl_shared_end = G->saved_end; cur_cell_bcol = G->saved_bcol;
    /* a definite-height container taller than its content extends
       the parent flow to its bottom edge (the o169 rule), as flex */
    if (!in_cell) {
        int adv = boxes[bi].y + boxes[bi].h - page_y;
        if (adv > 0) spacer_line(adv, G->cst.bg != 0xFFFFFFFFu ? G->cst.bg : page_bg);
    }
    if (G->overflow > 0) { if (G->matched == 0) grid_deg++; else G->part++; }
    grid_part += G->part;
    G->active = false;
    gdsp--;
}

/* ---- o173: float machinery --------------------------------------
 * A float box is laid out on shared lines against its containing
 * block (the same globals as cells/items): left floats start at
 * byte column 0 of the band, right floats at their track column.
 * float_seal rewinds the stream onto the float's first line; from
 * then on following content in the parent block pads to the float's
 * far edge (left float) or wraps short of its near edge (right
 * float, in emit_text) until the stream passes the float's bottom
 * (byte column resets in emit_text), the parent block closes, or a
 * clear pushes the stream below the float (float_close_scope,
 * which materializes the remaining height as a spacer so box
 * geometry and the rendered flow stay in step). Scope is the
 * float's parent block; floats inside table/flex/grid shared-line
 * contexts stay in flow (counted at box_begin). */
static void float_begin(int bi, const cdelta *st) {
    (void)st;
    box_t *b = &boxes[bi];
    if (bi < 0) { flt_part++; return; }
    if (flt.act) {
        /* one active float at a time: a second float first closes
           the previous float's scope (it stacks below it, as CSS
           does for same-side floats; opposite-side pairs that could
           share a band are the counted approximation) */
        if (flt.sealed) float_close_scope();
        else { flt_part++; return; }
    }
    flt.act = true; flt.sealed = false;
    flt.side = boxes[bi].flt;
    flt.box = bi;
    flt.parent_box = b->parent;
    flt.x0 = b->x; flt.x1 = b->x + b->w;
    flt.bot = 0;
    flt.fl0 = cur_line; flt.fy = page_y;
    flt.band_end = cur_line; flt.bcol = 0;
    flt.saved_incell = in_cell; flt.saved_cx = tbl_row_cx; flt.saved_end = tbl_shared_end; flt.saved_bcol = cur_cell_bcol;
    in_cell = true;
    tbl_row_cx = b->parent >= 0 ? boxes[b->parent].cx : 0;
    tbl_shared_end = cur_line;
    cur_cell_bcol = flt.side == 1 ? 0 : (flt.x0 - tbl_row_cx) / 8;
    if (cur_cell_bcol < 0) cur_cell_bcol = 0;
    flt_n++;
}
static void float_seal(void) {
    if (!flt.act || flt.sealed) return;
    box_t *b = &boxes[flt.box];
    flt.bot = b->y + b->h;
    flt.band_end = cur_line;
    flt.sealed = true;
    tbl_shared_end = flt.band_end;
    /* rewind: following content shares the float's lines */
    cur_line = flt.fl0;
    page_y = flt.fy;
    cur_cell_bcol = flt.side == 1 ? (flt.x1 - tbl_row_cx) / 8 : 0;
    if (cur_cell_bcol < 0) cur_cell_bcol = 0;
    flt.bcol = cur_cell_bcol;
}
static void float_close_scope(void) {
    if (linelen[cur_line] > 0 || lineimg[cur_line] >= 0) flush_line();
    if (cur_line < flt.band_end) cur_line = flt.band_end;
    in_cell = flt.saved_incell; tbl_row_cx = flt.saved_cx; tbl_shared_end = flt.saved_end; cur_cell_bcol = flt.saved_bcol;
    if (page_y < flt.bot) spacer_line(flt.bot - page_y, page_bg);
    flt.act = false; flt.sealed = false; flt.box = -1;
}
static void flt_clear_check(const cdelta *st) {
    if (!flt.act) return;
    if (!flt.sealed) { flt_part++; return; }   /* a clear inside the float's own content: not supported */
    bool hit = st->clr == 3 || (st->clr == 1 && flt.side == 1) || (st->clr == 2 && flt.side == 2);
    if (!hit) return;
    clr_n++;
    float_close_scope();
}

/* o171: fx_in_row_item() removed -- dead since the o170 guard
   rollback (defined but never called; verified by full-tree grep) */


/* ---- o171: deferred positioning machinery ------------------------
 * Pass 1 (parse_content) diverts a generic element with
 * position:absolute/fixed (outside table/flex shared-line contexts)
 * into pos_defer: the element's subtree is snapshotted and skipped,
 * so the main flow is laid out as if the element were absent. After
 * the main stream is flushed, layout() runs pos_pass2: each snapshot
 * is reparsed inside a fake parent frame whose stack-top style and
 * box are the ones captured at defer time, so the subtree lays out
 * consecutively (boxes and lines) starting at the flow end. Block
 * boxes anchor at close (pos_place_block from box_block_close),
 * inline ones in the layout post-pass (pos_finalize): the whole
 * subtree range (boxes + their lines) is translated to the anchored
 * position and its lines are marked in linepos_arr so the renderer
 * draws them at their visual y instead of in flow order. Measuring
 * follows the flex discipline: no new recursion -- the subtree is
 * laid out once in placeholder flow (widths/heights resolve exactly
 * as in normal flow, including shrink-to-fit for auto inline-blocks),
 * then translated as one unit. */
static int pos_cb_of(int bi) {
    int p = boxes[bi].parent;
    while (p > 0) {
        if (boxes[p].pos == 1 || (boxes[p].pos >= 2 && boxes[p].deferred_ctx)) return p;
        p = boxes[p].parent;
    }
    return 0;
}
static void pos_shift_range(int bi, int dx, int dy) {
    box_t *b = &boxes[bi];
    int hi = b->sub_hi > bi ? b->sub_hi : nboxes;
    if (hi > nboxes) hi = nboxes;
    for (int k = bi; k < hi; k++) {
        boxes[k].x += dx; boxes[k].cx += dx;
        boxes[k].y += dy; boxes[k].cy += dy;
    }
    int l0 = b->line0, l1 = b->line1;
    if (l1 < 0) l1 = nlines > 0 ? nlines - 1 : l0;
    u8 mark = b->pos == 3 ? 2 : 1;
    for (int l = l0; l <= l1 && l < MAXL; l++) {
        line_y[l] = (u32)((int)line_y[l] + dy);
        linex[l] = (short)(linex[l] + dx);
        linepos_arr[l] = mark;
    }
}
/* anchor an out-of-flow box: absolute resolves against the PADDING
   box of its containing block (nearest positioned ancestor, else
   the root box = the page), fixed against the viewport (width =
   root content width, height = the 600px reference, same as vh).
   An axis with neither inset set falls back to the static position
   recorded at defer/begin time. */
static void pos_finalize(int bi) {
    box_t *b = &boxes[bi];
    if (b->pos_done) return;
    b->pos_done = 1;
    int tx, ty;
    if (b->pos == 3) {
        int vw = g_vp_w, vh = 600;
        if (b->poff_l >= 0) tx = b->poff_l;
        else if (b->poff_r >= 0) tx = vw - b->poff_r - b->w;
        else tx = b->pos_sx;
        if (b->poff_t >= 0) ty = b->poff_t;
        else if (b->poff_b >= 0) ty = vh - b->poff_b - b->h;
        else ty = b->pos_sy;
    } else {
        int cb = pos_cb_of(bi);
        box_t *C = &boxes[cb];
        int cbx = C->x + C->bw, cby = C->y + C->bw;
        int cbw2 = C->w - 2 * C->bw, cbh2 = C->h - 2 * C->bw;
        if (b->poff_l >= 0) tx = cbx + b->poff_l;
        else if (b->poff_r >= 0) tx = cbx + cbw2 - b->poff_r - b->w;
        else tx = b->pos_sx;
        if (b->poff_t >= 0) ty = cby + b->poff_t;
        else if (b->poff_b >= 0) ty = cby + cbh2 - b->poff_b - b->h;
        else ty = b->pos_sy;
    }
    pos_shift_range(bi, tx - b->x, ty - b->y);
    b->visx = b->x; b->visy = b->y;
}
/* block close for an out-of-flow box: finalize its height from the
   placeholder flow (definite height wins, min/max clamp as in the
   normal path), then anchor. The parent flow is NOT advanced. */
static void pos_place_block(int bi, const cdelta *st) {
    box_t *b = &boxes[bi];
    int fs = st->fspx > 0 ? st->fspx : FS_DEFAULT;
    int pcw = b->parent >= 0 ? boxes[b->parent].cw : cols_w * 8;
    int pdefh = b->parent >= 0 ? boxes[b->parent].def_h : -1;
    if (b->def_h >= 0) b->ch = b->def_h;
    else {
        b->ch = page_y - b->cy; if (b->ch < 0) b->ch = 0;
        int mnh = len_resolve(st->minh, pcw, pdefh, fs, true);
        int mxh = len_resolve(st->maxh, pcw, pdefh, fs, true);
        if (mxh >= 0 && b->ch > mxh) b->ch = mxh;
        if (mnh >= 0 && b->ch < mnh) b->ch = mnh;
    }
    int pb = res_len(st->padb_l, pcw, -1, fs, false);
    b->mb = 0;
    b->h = (b->cy - b->y) + b->ch + box_bw(st) + pb;
    b->line1 = (short)cur_line;
    pos_finalize(bi);
}
/* divert an out-of-flow element: snapshot "<tag>inner</tag>" and
   skip the subtree. Returns the position just past the element.
   The element registration made by parse_content is rolled back;
   the reparse registers it again (patches are found by id/gen). */
static const char *pos_defer(const char *rawtag, const char *tag, const char *after, const cdelta *st, int elidx) {
    const char *end = skip_element(after, tag);
    const char *cs = end;
    while (cs > after && cs[-1] != '<') cs--;
    if (cs > after) cs--;
    if (elidx >= 0 && elidx == nels - 1) nels--;
    if (nposq >= POSQ_MAX) { pos_part++; return end; }
    posent_t *E = &posq[nposq];
    int o = 0;
    E->snap[o++] = '<';
    for (const char *s = rawtag; *s && o < POSSNAP_CAP - 16; s++) E->snap[o++] = *s;
    if (o < POSSNAP_CAP - 2) E->snap[o++] = '>';
    const char *inner_end = cs > after ? cs : after;
    bool trunc = false;
    for (const char *s = after; s < inner_end; s++) {
        if (o >= POSSNAP_CAP - 16) { trunc = true; break; }
        E->snap[o++] = *s;
    }
    if (trunc) pos_part++;
    if (o < POSSNAP_CAP - 2) { E->snap[o++] = '<'; E->snap[o++] = '/'; }
    for (const char *s = tag; *s && o < POSSNAP_CAP - 2; s++) E->snap[o++] = *s;
    if (o < POSSNAP_CAP - 1) E->snap[o++] = '>';
    E->snap[o] = 0;
    const cdelta *par = ssp > 0 ? &sstack[ssp - 1].st : 0;
    if (par) E->pst = *par; else delta_init(&E->pst);
    const box_t *ib = inner_block_box();
    E->pbox = ib ? (int)(ib - boxes) : 0;
    int pfs = E->pst.fspx > 0 ? E->pst.fspx : FS_DEFAULT;
    int pcw2 = boxes[E->pbox].cw, pdefh2 = boxes[E->pbox].def_h;
    E->sx = boxes[E->pbox].cx + res_len(st->marl_l, pcw2, pdefh2, pfs, false);
    E->sy = page_y;
    if (cur_line < MAXL && slen(lines[cur_line]) > 0) {
        const cdelta *bs = block_style();
        E->sy += (bs && bs->lh > 0) ? bs->lh : font_lineheight((bs && bs->fspx > 0) ? bs->fspx : FS_DEFAULT);
    }
    E->box = -1;
    nposq++;
    return end;
}
static void pos_pass2(void) {
    pos_reparse = true;
    for (int qi = 0; qi < nposq; qi++) {
        posent_t *E = &posq[qi];
        int saved_ssp = ssp;
        int saved_ctx = ctxdepth;
        int nb0 = nboxes;
        if (ssp < 40) {
            selem_t *f = &sstack[ssp];
            scopy(f->tag, "div", 14);
            f->st = E->pst;
            f->is_block = true;
            f->elidx = -1; f->patch_idx = -1; f->txt_done = false;
            f->boxidx = (short)E->pbox;
            f->fspx = E->pst.fspx > 0 ? E->pst.fspx : FS_DEFAULT;
            ssp++;
        }
        pos_cur_sx = E->sx; pos_cur_sy = E->sy; pos_entry_taken = false;
        { sdat_t fd; sdat_init(&fd, "div"); fd.cix = 0; fd.tix = 0; fd.nsib = 1; fd.ntib = 1; ctx_push(&fd); }
        parse_content(E->snap);
        ssp = saved_ssp;
        ctxdepth = saved_ctx;
        E->box = -1;
        for (int k = nb0; k < nboxes; k++) {
            if (boxes[k].pos >= 2 && boxes[k].deferred_ctx) {
                E->box = k;
                boxes[k].sub_hi = nboxes;
                break;
            }
        }
    }
    pos_reparse = false;
}

static void layout(void) {
    if (cols_w < 20 || cols_w > 100) cols_w = 100;
    u64 lt0 = sched_ticks_count();   /* o168: [LAYOUT] timing */
    const char *doc = prepare_doc();
    css_prescan(doc);
    for (int i = 0; i < nbimgs; i++) img_release(&bimgs[i].im);
    nbimgs = 0;
    for (int i = 0; i < VID_MAX; i++) { img_release(&vids[i].front); img_release(&vids[i].back); vids[i].used = false; vids[i].tag = -1; vids[i].elidx = -1; vids[i].ended = false; vids[i].error = false; vids[i].controls = false; vids[i].ctl_line = -1; vids[i].ctl_drawn = false; vids[i].url[0] = 0; }
    net_media_close_all();   /* o192: page rebuild restarts streams; do_video re-submits during parse */
    nlines = 0; cur_line = 0; nsegs = 0; nlinks = 0;
    nforms = 0; cur_form = -1; /* o153 */
    nels = 0; nscripts = 0; layout_gen++;
    scroll_lines = 0;
    lines[0][0] = 0; linelen[0] = 0; lineimg[0] = -1;
    for (int i = 0; i < MAXL; i++) linevid[i] = -1;
    for (int i = 0; i < MAXL; i++) linectl[i] = -1;
    pagetitle[0] = 0;
    ssp = 0;
    nboxes = 0; page_y = 0; flex_deg = 0; grid_deg = 0; flex_part = 0; flex_used = 0; fxsp = 0;
    tblsp = 0; in_cell = false; cur_cell_bcol = 0; cl_line = -1; cl_bcol = -1; tbl_shared_end = 0; g_root_fs = FS_DEFAULT; g_vp_w = cols_w * 8;
    nposq = 0; pos_reparse = false; pos_part = 0;
    gdsp = 0; grid_used = 0; grid_part = 0;   /* o173 */
    flt.act = false; flt.sealed = false; flt.box = -1; pend_flt = 0;
    flt_n = 0; clr_n = 0; flt_part = 0;
    tov_n = 0; lsp_n = 0; ws_n = 0; pfl_n = 0; pfn_n = 0;
    pend_indent = 0; pend_indent_box = -1; g_ls_px = 0; g_box_content = 0;
    pos_rel_n = 0; pos_abs_n = 0; pos_fix_n = 0; pos_stky_n = 0; pos_clip_n = 0;
    el_over_n = 0;   /* o172: element overflow is per-layout; the
       selector/var/media counters are NOT reset here -- they are
       filled at stylesheet parse time (prescan runs before layout)
       and reset in css_parse_block */
    ctxdepth = 0; g_media_cols = cols_w; media_vw = cols_w * 8;
    for (int i = 0; i < MAXL; i++) { linepos_arr[i] = 0; lineclip_arr[i] = -1; linehide_arr[i] = 0; }
    {
        box_t *rb = &boxes[nboxes];
        rb->elidx = -1; rb->parent = -1; scopy(rb->tag, "body", 14);
        rb->x = 0; rb->y = 0; rb->cx = 0; rb->cy = 0;
        rb->cw = cols_w * 8; rb->w = rb->cw; rb->ch = 0; rb->h = -1;
        rb->mt = 0; rb->mr = 0; rb->mb = 0; rb->ml = 0;
        rb->bw = 0; rb->bc = 0; rb->bstyle = 0; rb->is_block = 1; rb->disp = 0;
        rb->line0 = 0; rb->line1 = -1; rb->def_h = -1;
        rb->pos = 0; rb->zord = 0; rb->ovf = 0;
        rb->poff_t = -1; rb->poff_r = -1; rb->poff_b = -1; rb->poff_l = -1;
        rb->visx = 0; rb->visy = 0; rb->pos_sx = 0; rb->pos_sy = 0;
        rb->flt = 0; rb->clr = 0;
        rb->deferred_ctx = 0; rb->pos_done = 0; rb->sub_hi = -1;
        nboxes++;
    }
    cdelta root; delta_init(&root);
    push_elem("body", &root, true);
    { sdat_t rd; sdat_init(&rd, "body"); rd.cix = 0; rd.tix = 0; rd.nsib = 1; rd.ntib = 1; ctx_push(&rd); }
    if (ssp > 0) sstack[ssp - 1].boxidx = 0;
    page_bg = PANEL_C;
    for (int i = 0; i < nrules; i++) {
        if (rules[i].d.bg != 0xFFFFFFFFu && (rule_is_tag(&rules[i], "body") || rule_is_tag(&rules[i], "html"))) page_bg = rules[i].d.bg;
    }
    cur_link = -1; pre_mode = 0; in_select = 0;
    pending_space = false;
    doc_base = doc;
    parse_content(doc);
    /* elements left open at EOF: emit their JS replacement content */
    for (int i = 1; i < ssp; i++) {
        if (sstack[i].patch_idx >= 0 && !sstack[i].txt_done) {
            elpatch_t *pt = &patches[sstack[i].patch_idx];
            if (pt->has_text) {
                sstack[i].txt_done = true;
                emitting_patch = true;
                if (pt->is_html) { if (frag_depth < 3) { frag_depth++; parse_content(pt->text); frag_depth--; } }
                else emit_text(pt->text, slen(pt->text));
                emitting_patch = false;
            }
        }
        if (sstack[i].elidx >= 0) els[sstack[i].elidx].line1 = (short)cur_line;
        if (sstack[i].boxidx >= 0) boxes[sstack[i].boxidx].bcol1 = (short)(cur_line < MAXL ? slen(lines[cur_line]) : 0); /* o170 */
    }
    /* o153 diag: submit-button geometry (line/col) for click calibration */
    for (int i = 0; i < nlinks; i++) {
        if (links[i].form >= 0) {
            serial_text("[FORM] submit link="); serial_hex32((u32)i);
            serial_text(" form="); serial_hex32((u32)links[i].form);
            serial_text(" line="); serial_hex32((u32)links[i].line);
            serial_text(" c0="); serial_hex32((u32)links[i].c0);
            serial_text(" c1="); serial_hex32((u32)links[i].c1);
            serial_text("\r\n");
        }
    }
    in_cell = false; tblsp = 0; fxsp = 0;   /* an unclosed table/flex must not leak state into the final flush */
    flush_line();
    /* o171: second pass for deferred out-of-flow subtrees; their
       lines append after the main stream and are re-anchored by
       pos_finalize (block boxes anchored at close, inline ones in
       the post-pass below) */
    if (nposq > 0) pos_pass2();
    in_cell = false; tblsp = 0; fxsp = 0;
    flush_line();
    nlines = cur_line;
    /* o168: finalize boxes. The root spans the whole page; unclosed
       block boxes are closed at the flow end; inline boxes are placed
       from their element line spans. */
    if (nboxes > 0) { boxes[0].ch = page_y; boxes[0].h = page_y; }
    for (int i = 0; i < nboxes; i++) {
        box_t *b = &boxes[i];
        if (b->is_block && b->h < 0) {
            b->ch = page_y - b->cy; if (b->ch < 0) b->ch = 0;
            b->h = (b->cy - b->y) + b->ch;
        }
    }
    for (int i = 0; i < nels; i++) {
        int bi = els[i].box;
        if (bi < 0 || bi >= nboxes) continue;
        box_t *b = &boxes[bi];
        if (b->is_block) continue;
        if (b->parent >= 0 && boxes[b->parent].disp == 3) continue;   /* o170: flex item geometry (incl. align shift) comes from the plan */
        int l0 = els[i].line0, l1 = els[i].line1;
        if (l0 < 0 || l0 >= nlines) { b->h = 0; continue; }
        if (l1 < l0) l1 = l0;
        if (l1 >= nlines) l1 = nlines - 1;
        b->y = (int)line_y[l0]; b->cy = b->y;
        int hh = 0, ww = 0;
        for (int l = l0; l <= l1; l++) {
            hh += lineh[l];
            int tw = line_text_px(lines[l], linelen[l], linefs[l], famx_line(l));
            if (tw > ww) ww = tw;
        }
        b->h = hh; b->ch = hh;
        int pcx = b->parent >= 0 ? boxes[b->parent].cx : 0;
        int lk = els[i].link;
        if (lk >= 0 && lk < nlinks && links[lk].line >= 0 && links[lk].line < nlines && links[lk].c1 > links[lk].c0) {
            /* o170: a link's box is its recorded line segment (the last
               segment for a multi-line link), so hit-testing a link in
               a horizontally composed line (flex item / table cell)
               resolves to the link itself, not the whole shared line */
            int ll = links[lk].line;
            int lfs = linefs[ll];
            int bx = linex[ll] + line_text_px_run(lines[ll], links[lk].c0, lfs, ll);   /* o178: prefix per segment */
            int bwp = line_text_px(lines[ll] + links[lk].c0, links[lk].c1 - links[lk].c0, lfs, famx_of(&els[i].st));   /* o178: the link's own family */
            b->x = bx; b->cx = bx; b->w = bwp; b->cw = bwp;
            b->y = (int)line_y[ll]; b->cy = b->y; b->h = lineh[ll]; b->ch = b->h;
            b->line0 = (short)ll; b->line1 = (short)ll;
        }
        else if (b->xoff >= 0) {
            /* o170: inline element inside a cell/flex item: exact x
               from its anchor block; width from its byte range */
            b->x = b->xoff; b->cx = b->xoff;
            if (l0 == l1 && b->bcol1 > b->bx0 && !(b->disp == 2 && b->cw > 0)) {
                int s0 = b->bx0;
                while (s0 < b->bcol1 && lines[l0][s0] == ' ') s0++;
                int wp = line_text_px(lines[l0] + s0, b->bcol1 - s0, linefs[l0], famx_of(&els[i].st));   /* o178: the element's own family */
                b->w = wp; b->cw = wp;
            }
        }
        else if (b->bcol0 >= 0 && l0 == l1 && b->bcol1 > b->bcol0) {
            /* o170: a single-line inline element knows its exact
               byte range on the line, so its box lands precisely --
               this is what puts a row of inline-blocks side by side
               (the same byte-range mechanism as link boxes above) */
            int lfs2 = linefs[l0];
            int bx = linex[l0] + line_text_px_run(lines[l0], b->bcol0, lfs2, l0);   /* o178: the prefix is measured per segment, not in this element's family */
            int bwp = line_text_px(lines[l0] + b->bcol0, b->bcol1 - b->bcol0, lfs2, famx_of(&els[i].st));   /* o178 */
            b->x = bx; b->cx = bx;
            if (!(b->disp == 2 && b->cw > 0)) { b->w = bwp; b->cw = bwp; }
        }
        else if (b->disp == 2 && b->cw > 0) { /* o169: definite-width inline-block keeps its spec geometry */ }
        else { b->x = pcx; b->cx = pcx; b->w = ww; b->cw = ww; }
        b->line0 = (short)l0; b->line1 = (short)l1;
        /* o171: an out-of-flow inline box anchors its whole line
           range now that its flow geometry is known */
        if (b->pos >= 2 && b->deferred_ctx) pos_finalize(bi);
    }
    /* o171: visual positions, overflow clipping, counters.
       - positioned boxes outside the reparse (table/flex fallbacks)
         normalize back to static flow geometry;
       - relative boxes keep flow geometry; only visx/visy shift;
       - absolute/fixed boxes were anchored by pos_finalize;
       - sticky is laid out as static (counted);
       - overflow:hidden/scroll/auto boxes clip their lines: lines
         starting at/below the content bottom are hidden, the rest
         get a right clip edge at the content right edge (positioned
         subtree lines are exempt: they are clipped by their own
         containing block's rules, a documented simplification). */
    for (int i = 0; i < nboxes; i++) {
        box_t *b = &boxes[i];
        if ((b->pos == 2 || b->pos == 3) && !b->deferred_ctx) b->pos = 0;
        if (b->pos == 4) { b->pos = 0; pos_stky_n++; }
        if (b->pos == 1) {
            int shx = b->poff_l >= 0 ? b->poff_l : (b->poff_r >= 0 ? -b->poff_r : 0);
            int shy = b->poff_t >= 0 ? b->poff_t : (b->poff_b >= 0 ? -b->poff_b : 0);
            b->visx = b->x + shx; b->visy = b->y + shy;
            pos_rel_n++;
        } else {
            b->visx = b->x; b->visy = b->y;
            if (b->pos == 2 && b->deferred_ctx) pos_abs_n++;
            else if (b->pos == 3 && b->deferred_ctx) pos_fix_n++;
        }
    }
    for (int i = 0; i < nboxes; i++) {
        box_t *b = &boxes[i];
        if (b->ovf < 1 || !b->is_block || b->h <= 0) continue;
        int l1 = b->line1 >= 0 ? b->line1 : nlines - 1;
        int clipx = b->cx + b->cw; if (clipx > 32767) clipx = 32767;
        for (int l = b->line0; l <= l1 && l < nlines; l++) {
            if (linepos_arr[l]) continue;
            if ((int)line_y[l] >= b->cy + b->ch) { if (!linehide_arr[l]) { linehide_arr[l] = 1; pos_clip_n++; } }
            else if (lineclip_arr[l] < 0 || clipx < lineclip_arr[l]) lineclip_arr[l] = (short)clipx;
        }
    }
    /* o173: vertical-align for inline boxes. The line model has a
       single baseline per line, so sub/super shift only the box's
       visual origin (hit geometry); top/middle/bottom coincide
       with the baseline position for a single-line box and are
       counted as partial when the box spans lines. */
    for (int i = 0; i < nboxes; i++) {
        box_t *b = &boxes[i];
        if (b->is_block || b->elidx < 0) continue;
        int va = els[b->elidx].st.valign;
        if (va == 4) b->visy += 4;
        else if (va == 5) b->visy -= 4;
        else if (va >= 1 && va <= 3 && b->line1 > b->line0) txt_part_n++;
    }
    /* o173: text-overflow:ellipsis -- a nowrap block with hidden
       overflow and a definite width gets its overflowing content
       lines truncated with U+2026 (glyph cell accounting identical
       to the renderer's clip pass) */
    for (int i = 0; i < nboxes; i++) {
        box_t *b = &boxes[i];
        if (!b->is_block || b->elidx < 0 || b->cw <= 0 || b->ovf < 1) continue;
        const cdelta *es = &els[b->elidx].st;
        if (es->tov != 1 || es->wsp != 1) continue;
        int l0 = b->line0, l1 = b->line1 >= 0 ? b->line1 : l0;
        for (int l = l0; l <= l1 && l < nlines; l++) {
            if (linepos_arr[l]) continue;
            int lfs = linefs[l];
            if (line_text_px(lines[l], linelen[l], lfs, famx_line(l)) <= b->cw) continue;
            int budget = b->cw - font_advance_fam(0x2026, lfs, famx_of(es));   /* o175: reserve one ellipsis cell */
            if (budget < font_advance_fam('x', lfs, famx_of(es))) continue;
            int dl = linelen[l];
            while (dl > 0 && line_text_px(lines[l], dl, lfs, famx_line(l)) > budget) dl--;
            if (dl >= linelen[l] || dl + 3 >= LINEBYTES) continue;
            lines[l][dl] = (char)0xE2; lines[l][dl + 1] = (char)0x80; lines[l][dl + 2] = (char)0xA6; lines[l][dl + 3] = 0;
            linelen[l] = (short)(dl + 3);
            tov_n++;
        }
    }
    if (diag_budget > 0) {
        diag_budget--;
        serial_text("[LAYOUT] ms="); serial_hex32((u32)((sched_ticks_count() - lt0) * 10));
        serial_text(" boxes="); serial_hex32((u32)nboxes); serial_text("\r\n");
        if (flex_deg || grid_deg || flex_part || flex_used || grid_used || grid_part) {
            serial_text("[CSS] display:flex degraded="); serial_hex32((u32)flex_deg);
            serial_text(" display:grid degraded="); serial_hex32((u32)grid_deg);
            if (flex_part) { serial_text(" flex-part="); serial_hex32((u32)flex_part); }
            if (grid_used) { serial_text(" grid="); serial_hex32((u32)grid_used); }
            if (grid_part) { serial_text(" grid-part="); serial_hex32((u32)grid_part); }
            serial_text("\r\n");
        }
        if (flt_n || clr_n || flt_part || tov_n || lsp_n || ws_n || pfl_n || pfn_n || gd_tpl_part || txt_part_n) {
            serial_text("[TXT] float="); serial_hex32((u32)flt_n);
            serial_text(" clear="); serial_hex32((u32)clr_n);
            serial_text(" flt-part="); serial_hex32((u32)flt_part);
            serial_text(" tov="); serial_hex32((u32)tov_n);
            serial_text(" lsp="); serial_hex32((u32)lsp_n);
            serial_text(" nowrap="); serial_hex32((u32)ws_n);
            serial_text(" fl="); serial_hex32((u32)pfl_n);
            serial_text(" fln="); serial_hex32((u32)pfn_n);
            serial_text(" tpl-part="); serial_hex32((u32)gd_tpl_part);
            serial_text(" txt-part="); serial_hex32((u32)txt_part_n);
            serial_text("\r\n");
        }
        if (pos_rel_n || pos_abs_n || pos_fix_n || pos_stky_n || pos_part || pos_clip_n) {
            serial_text("[CSS] position:relative="); serial_hex32((u32)pos_rel_n);
            serial_text(" absolute="); serial_hex32((u32)pos_abs_n);
            serial_text(" fixed="); serial_hex32((u32)pos_fix_n);
            serial_text(" sticky-part="); serial_hex32((u32)pos_stky_n);
            serial_text(" flow-part="); serial_hex32((u32)pos_part);
            serial_text(" clip="); serial_hex32((u32)pos_clip_n);
            serial_text("\r\n");
        }
        if (sel_desc_n || sel_child_n || sel_adj_n || sel_sib_n || sel_attr_n || sel_pseudo_n ||
            sel_dyn_n || sel_notx_n || sel_bad_n || el_over_n || var_used_n || var_fb_n || var_bad_n || var_cyc_n ||
            media_on_n || media_off_n || media_type_n || media_unk_n || imp_n || imp_miss_n ||
            webfont_ok_n || webfont_miss_n || webfont_woff2_n || webfont_big_n || webfont_bad_n) {
            serial_text("[SEL] desc="); serial_hex32((u32)sel_desc_n);
            serial_text(" child="); serial_hex32((u32)sel_child_n);
            serial_text(" adj="); serial_hex32((u32)sel_adj_n);
            serial_text(" sib="); serial_hex32((u32)sel_sib_n);
            serial_text(" attr="); serial_hex32((u32)sel_attr_n);
            serial_text(" pseudo="); serial_hex32((u32)sel_pseudo_n);
            serial_text(" dyn-part="); serial_hex32((u32)sel_dyn_n);
            serial_text(" notx-part="); serial_hex32((u32)sel_notx_n);
            serial_text(" bad="); serial_hex32((u32)sel_bad_n);
            serial_text(" elover="); serial_hex32((u32)el_over_n);
            serial_text(" var="); serial_hex32((u32)var_used_n);
            serial_text(" varfb="); serial_hex32((u32)var_fb_n);
            serial_text(" varbad="); serial_hex32((u32)var_bad_n);
            serial_text(" varcyc="); serial_hex32((u32)var_cyc_n);
            serial_text(" medon="); serial_hex32((u32)media_on_n);
            serial_text(" medoff="); serial_hex32((u32)media_off_n);
            serial_text(" medtype="); serial_hex32((u32)media_type_n);
            serial_text(" medunk="); serial_hex32((u32)media_unk_n);
            serial_text(" imp="); serial_hex32((u32)imp_n);
            serial_text(" impmiss="); serial_hex32((u32)imp_miss_n);
            serial_text(" webfont="); serial_hex32((u32)webfont_ok_n);
            serial_text(" webmiss="); serial_hex32((u32)webfont_miss_n);
            serial_text(" webwoff2="); serial_hex32((u32)webfont_woff2_n);
            serial_text(" webbig="); serial_hex32((u32)webfont_big_n);
            serial_text(" webbad="); serial_hex32((u32)webfont_bad_n);
            serial_text("\r\n");
        }
        /* o172: computed-style evidence for registered elements
           (covers inline elements and pages beyond the 64-box dump) */
        { int ne = nels < 96 ? nels : 96;
          for (int i = 0; i < ne; i++) {
            serial_text("[EL] i="); serial_hex32((u32)i);
            serial_text(" tag="); serial_text(els[i].tag);
            serial_text(" id="); serial_text(els[i].id[0] ? els[i].id : "-");
            serial_text(" fg="); serial_hex32(els[i].st.fg);
            serial_text(" bg="); serial_hex32(els[i].st.bg);
            serial_text(" bold="); serial_hex32((u32)(els[i].st.bold < 0 ? 0 : els[i].st.bold));
            serial_text(" cix="); serial_hex32((u32)els[i].cix);
            serial_text("\r\n");
          } }
        int nb = nboxes < 64 ? nboxes : 64;
        for (int i = 0; i < nb; i++) {
            box_t *b = &boxes[i];
            serial_text("[BOX] i="); serial_hex32((u32)i);
            serial_text(" tag="); serial_text(b->tag);
            serial_text(" id=");
            if (b->elidx >= 0 && els[b->elidx].id[0]) serial_text(els[b->elidx].id); else serial_text("-");
            serial_text(" x="); serial_hex32((u32)b->visx);
            serial_text(" y="); serial_hex32((u32)b->visy);
            serial_text(" w="); serial_hex32((u32)b->w);
            serial_text(" h="); serial_hex32((u32)b->h);
            serial_text(" cx="); serial_hex32((u32)b->cx);
            serial_text(" cy="); serial_hex32((u32)b->cy);
            serial_text(" cw="); serial_hex32((u32)b->cw);
            serial_text(" ch="); serial_hex32((u32)b->ch);
            serial_text(" d="); serial_hex32((u32)b->disp);
            if (b->pos > 0 || b->zord != 0) {
                serial_text(" pos="); serial_hex32((u32)b->pos);
                serial_text(" z="); serial_hex32((u32)b->zord);
            }
            serial_text("\r\n");
        }
    }
    if (!pagetitle[0]) scopy(pagetitle, cur_url, 128);
    if (scripts_pending) { scripts_pending = false; run_page_scripts(); }
}

static void parse_content(const char *doc) {
    const char *p = doc;
    static char tbuf[4096];
    while (*p) {
        if (*p == '<') {
            if (p[1] == '!' && p[2] == '-' && p[3] == '-') {
                const char *e = p + 4;
                while (*e && !(e[0] == '-' && e[1] == '-' && e[2] == '>')) e++;
                p = *e ? e + 3 : e;
                continue;
            }
            /* parse tag */
            const char *q = p + 1;
            bool close_tag = false;
            if (*q == '/') { close_tag = true; q++; }
            char tag[14]; int ti = 0;
            while (*q && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9')) && ti < 13) {
                char c = *q; if (c >= 'A' && c <= 'Z') c += 32;
                tag[ti++] = c; q++;
            }
            tag[ti] = 0;
            const char *rawstart = p + 1;
            const char *rawend = q;
            while (*rawend && *rawend != '>') rawend++;
            static char rawtag[1024]; int rl = (int)(rawend - rawstart);
            if (rl > 1020) rl = 1020;
            for (int i = 0; i < rl; i++) rawtag[i] = rawstart[i];
            rawtag[rl] = 0;
            const char *after = *rawend ? rawend + 1 : rawend;
            if (!tag[0]) { p = after; continue; }
            if (!close_tag && tag_eq(tag, "title")) {
                const char *e = after;
                while (*e && !ci_n_eq(e, "</title")) e++;
                do_title(after, (int)(e - after));
                p = *e ? skip_element(after, "title") : e;
                continue;
            }
            if (!close_tag && tag_eq(tag, "script")) {
                /* O41-3b: capture the script (inline body or src) in
                   document order; execution happens after layout. */
                if (frag_depth == 0 && nscripts < MAXSCRIPTS) {
                    char src[256] = "";
                    get_attr(rawtag, "src", src, 256);
                    const char *e = after;
                    while (*e && !ci_n_eq(e, "</script")) e++;
                    if (src[0]) {
                        script_t *sc = &pg_scripts[nscripts++];
                        sc->external = true; sc->off = 0; sc->len = 0;
                        resolve_url(cur_url, src, sc->src, 256);
                    } else if (e > after) {
                        script_t *sc = &pg_scripts[nscripts++];
                        sc->external = false; sc->src[0] = 0;
                        sc->off = (u32)(after - doc_base);
                        sc->len = (u32)(e - after);
                    }
                }
                p = skip_element(after, tag);
                continue;
            }
            if (!close_tag && (tag_eq(tag, "style") || tag_eq(tag, "noscript"))) {
                p = skip_element(after, tag);
                continue;
            }
            if (close_tag) {
                if (tag_eq(tag, "a")) cur_link = -1;
                /* o169: row/section/table closes first close an open cell (malformed HTML) */
                if (tag_eq(tag, "tr") || tag_eq(tag, "thead") || tag_eq(tag, "tbody") || tag_eq(tag, "tfoot")) tbl_close_cell_if_open();
                else if (tag_eq(tag, "table")) tbl_close_row_if_open();
                if (tag_eq(tag, "form")) cur_form = -1; /* o153 */
                if (tag_eq(tag, "pre")) pre_mode = 0;
                if (tag_eq(tag, "select")) { in_select = 0; flush_if_content(); }
                if (tag_eq(tag, "textarea")) { /* captured at open */ }
                if (is_block_tag(tag) || is_styled_inline(tag) || tag_eq(tag, "td") || tag_eq(tag, "th")) {
                    /* O41-3b: emit JS replacement content for the element
                       being closed, before the style-owning flush */
                    for (int i = ssp - 1; i >= 0; i--) {
                        if (tag_eq(sstack[i].tag, tag)) {
                            if (sstack[i].patch_idx >= 0 && !sstack[i].txt_done) {
                                elpatch_t *pt = &patches[sstack[i].patch_idx];
                                if (pt->has_text) {
                                    sstack[i].txt_done = true;
                                    emitting_patch = true;
                                    if (pt->is_html) { if (frag_depth < 3) { frag_depth++; parse_content(pt->text); frag_depth--; } }
                                    else emit_text(pt->text, slen(pt->text));
                                    emitting_patch = false;
                                }
                            }
                            break;
                        }
                    }
                    /* flush BEFORE popping: the closing block's style
                       (scale/align/bg) still owns the current line */
                    int close_box = -1;
                    for (int i = ssp - 1; i >= 0; i--) {
                        if (tag_eq(sstack[i].tag, tag)) { close_box = sstack[i].boxidx; if (sstack[i].is_block) flush_if_content(); break; }
                    }
                    cdelta closed; delta_init(&closed);
                    bool was_block = pop_elem(tag, &closed);
                    if (was_block) box_block_close(close_box, &closed);
                    /* o169: table lifecycle hooks (each guards its box) */
                    if (tag_eq(tag, "td") || tag_eq(tag, "th")) { if (close_box >= 0) tbl_cell_end(close_box); }
                    else if (tag_eq(tag, "tr")) tbl_row_end(close_box);
                    else if (tag_eq(tag, "table")) tbl_table_end(close_box);
                    /* o170: flex lifecycle: a nested container ends
                       before the item it forms in the outer one */
                    if (close_box >= 0 && fxsp > 0) {
                        if (fxs[fxsp - 1].cont_box == close_box) fx_container_end(close_box);
                        if (fxsp > 0 && fxs[fxsp - 1].cur_item_box == close_box) fx_item_end(close_box);
                    }
                    /* o173: grid lifecycle, same nesting rule as flex */
                    if (close_box >= 0 && gdsp > 0) {
                        if (gds[gdsp - 1].cont_box == close_box) gd_container_end(close_box);
                        if (gdsp > 0 && gds[gdsp - 1].cur_item_box == close_box) gd_item_end(close_box);
                    }
                    /* o173: float seal (the float itself closed) /
                       scope end (its parent block closed) */
                    if (close_box >= 0 && flt.act && !flt.sealed && flt.box == close_box) float_seal();
                    else if (close_box >= 0 && flt.act && flt.sealed && flt.parent_box == close_box) float_close_scope();
                }
                p = after;
                continue;
            }
            /* open tags */
            if (tag_eq(tag, "br")) { flush_line(); p = after; continue; }
            if (tag_eq(tag, "hr")) {
                flush_if_content();
                char rule[60]; for (int i = 0; i < 58; i++) rule[i] = '-'; rule[58] = 0;
                emit_text(rule, 58); flush_line(); p = after; continue;
            }
            if (tag_eq(tag, "img")) { do_image(rawtag); p = after; continue; }
            if (tag_eq(tag, "video")) { do_video(rawtag); p = after; continue; }
            if (tag_eq(tag, "form")) { /* o153: open a form context */
                if (nforms < MAXFORM) {
                    form_t *f = &forms[nforms];
                    f->action[0] = 0; f->method = 0; f->nfields = 0; f->enctype = 0;
                    get_attr(rawtag, "action", f->action, 256);
                    char m[16] = "get"; get_attr(rawtag, "method", m, 16);
                    f->method = tag_eq(m, "post") ? 1 : 0;
                    char ec[32] = ""; get_attr(rawtag, "enctype", ec, 32);
                    f->enctype = tag_eq(ec, "multipart/form-data") ? 1 : 0;
                    cur_form = nforms++;
                } else cur_form = -1;
                p = after; continue;
            }
            if (tag_eq(tag, "input")) {
                char type[20] = "text", val[48] = "", ph[48] = "", nm[32] = "";
                get_attr(rawtag, "type", type, 20);
                get_attr(rawtag, "value", val, 48);
                get_attr(rawtag, "placeholder", ph, 48);
                get_attr(rawtag, "name", nm, 32);
                if (!tag_eq(type, "hidden")) {
                    char t[112];
                    if (tag_eq(type, "submit") || tag_eq(type, "button")) {
                        /* o153: submit button -> clickable link bound to its form */
                        if (cur_form >= 0 && nlinks < MAXLINK) {
                            links[nlinks].url[0] = 0; links[nlinks].line = -1;
                            links[nlinks].c0 = -1; links[nlinks].c1 = -1;
                            links[nlinks].form = (short)cur_form;
                            links[nlinks].ffield = -1;
                            links[nlinks].dl = 0; links[nlinks].dlname[0] = 0;
                            cur_link = nlinks++;
                        }
                        scopy(t, "[", 112); scat(t, val[0] ? val : "Submit", 112); scat(t, "] ", 112);
                        emit_text(t, slen(t));
                        cur_link = -1;
                    }
                    else if (tag_eq(type, "file")) {
                        /* o186: file field — path typed by the user, never in value */
                        int fi2 = -1;
                        if (cur_form >= 0 && nm[0]) {
                            form_t *f = &forms[cur_form];
                            if (f->nfields < MAXFIELD) {
                                fi2 = f->nfields;
                                scopy(f->fields[fi2].name, nm, 32);
                                f->fields[fi2].value[0] = 0;
                                f->fields[fi2].kind = 1;
                                f->fields[fi2].path[0] = 0;
                                f->nfields++;
                            }
                        }
                        const char *pp = (fi2 >= 0) ? forms[cur_form].fields[fi2].path : "";
                        scopy(t, "[file: ", 112);
                        scat(t, pp[0] ? path_base(pp) : "type path...", 112);
                        scat(t, "] ", 112);
                        if (fi2 >= 0 && nlinks < MAXLINK) {
                            links[nlinks].url[0] = 0; links[nlinks].line = -1;
                            links[nlinks].c0 = -1; links[nlinks].c1 = -1;
                            links[nlinks].form = (short)cur_form;
                            links[nlinks].ffield = (short)fi2;
                            links[nlinks].dl = 0; links[nlinks].dlname[0] = 0;
                            cur_link = nlinks++;
                        }
                        emit_text(t, slen(t));
                        cur_link = -1;
                    }
                    else {
                        /* o153: named field joins the enclosing form */
                        if (cur_form >= 0 && nm[0]) {
                            form_t *f = &forms[cur_form];
                            if (f->nfields < MAXFIELD) {
                                scopy(f->fields[f->nfields].name, nm, 32);
                                scopy(f->fields[f->nfields].value, val, 64);
                                f->fields[f->nfields].kind = 0;
                                f->fields[f->nfields].path[0] = 0;
                                f->nfields++;
                            }
                        }
                        scopy(t, "[", 112); scat(t, val[0] ? val : (ph[0] ? ph : type), 112); scat(t, "] ", 112);
                        emit_text(t, slen(t));
                    }
                } else if (cur_form >= 0 && nm[0]) {
                    /* hidden fields submit too */
                    form_t *f = &forms[cur_form];
                    if (f->nfields < MAXFIELD) {
                        scopy(f->fields[f->nfields].name, nm, 32);
                        scopy(f->fields[f->nfields].value, val, 64);
                        f->fields[f->nfields].kind = 0;
                        f->fields[f->nfields].path[0] = 0;
                        f->nfields++;
                    }
                }
                p = after; continue;
            }
            if (tag_eq(tag, "textarea")) {
                const char *e = after;
                while (*e && !ci_n_eq(e, "</textarea")) e++;
                if (e > after) {
                    int saved = pre_mode; pre_mode = 1;
                    int n = (int)(e - after); if (n > 2000) n = 2000;
                    int o = 0;
                    for (int i = 0; i < n;) {
                        if (after[i] == '&') { u32 cp; int adv = decode_entity(after + i, &cp); if (adv) { u32 oo = 0; char tmp[8]; utf8_put(tmp, &oo, 8, cp); for (u32 k = 0; k < oo; k++) tbuf[o++] = tmp[k]; i += adv; continue; } }
                        tbuf[o++] = after[i++];
                    }
                    tbuf[o] = 0;
                    emit_text(tbuf, o);
                    pre_mode = saved;
                } else emit_text("[textarea] ", 11);
                p = *e ? skip_element(after, "textarea") : e;
                continue;
            }
            if (tag_eq(tag, "select")) { in_select = 1; p = after; continue; }
            if (tag_eq(tag, "option")) { if (in_select) emit_text(" | ", 3); p = after; continue; }
            if (tag_eq(tag, "iframe") || tag_eq(tag, "audio")) {
                char t[80]; scopy(t, "[", 80); scat(t, tag, 80); scat(t, "] ", 80);
                emit_text(t, slen(t));
                p = skip_element(after, tag);
                continue;
            }
            if (tag_eq(tag, "link") || tag_eq(tag, "meta") || tag_eq(tag, "base")) { p = after; continue; }
            if (is_block_tag(tag) || is_styled_inline(tag) || tag_eq(tag, "a") || tag_eq(tag, "td") || tag_eq(tag, "th")) {
                char cls[128] = "", id[64] = "", inl[512] = "";
                get_attr(rawtag, "class", cls, 128);
                get_attr(rawtag, "id", id, 64);
                get_attr(rawtag, "style", inl, 512);
                const cdelta *par = ssp > 0 ? &sstack[ssp - 1].st : 0;
                /* o172: build the element's selector context. The
                   parent's family assigns sibling positions; previous
                   siblings are snapshotted after the push. A trailing
                   '/' (self-closing syntax) starts out :empty;
                   content and children clear it as they stream. */
                sdat_t sd; sdat_from(rawtag, tag, &sd); sdat_bare(rawtag, tag, &sd);
                /* o172: sd starts :empty (sdat_init); content and
                   children clear it via ctx_note_text /
                   ctx_note_elem_child as they stream. (An earlier
                   draft force-cleared it for every non-self-closing
                   tag, which made :empty unmatchable; void elements
                   that never stream content keep empty=true.) */
                if (ctxdepth > 0 && ctxdepth <= 40) fam_child(&famstk[ctxdepth - 1], &sd);
                ctx_push(&sd);
                if (ctxdepth >= 2) {
                    fam_t *PF = &famstk[ctxdepth - 2];
                    cctx_t *nc = &ctxstk[ctxdepth - 1];
                    for (int k = 0; k < PF->nlast && k < SEL_PSIB; k++) nc->psib[nc->npsib++] = PF->last[k];
                }
                ctx_note_elem_child();
                cdelta st; style_for(&st, ctxstk, ctxdepth, inl[0] ? inl : 0, par);
                /* O41-3b: register the element, then merge any JS patch */
                int elidx = -1; elpatch_t *pt = 0;
                if (nels < MAXEL) {
                    elidx = nels++;
                    scopy(els[elidx].id, id, 48);
                    scopy(els[elidx].tag, tag, 14);
                    scopy(els[elidx].cls, cls, 96);
                    els[elidx].onclick[0] = 0;
                    get_attr(rawtag, "onclick", els[elidx].onclick, 192);
                    els[elidx].line0 = (short)cur_line; els[elidx].line1 = -1;
                    els[elidx].text[0] = 0;
                    els[elidx].box = -1;
                    els[elidx].link = -1;
                    els[elidx].nat = sd.nat;
                    for (int k = 0; k < sd.nat; k++) { scopy(els[elidx].at_name[k], sd.at_name[k], 20); scopy(els[elidx].at_val[k], sd.at_val[k], 48); }
                    els[elidx].cix = sd.cix; els[elidx].tix = sd.tix;
                    pt = patch_find(id[0] ? id : 0, layout_gen, elidx, false);
                    if (pt) {
                        if (pt->has_st) delta_apply(&st, &pt->st);
                    }
                    els[elidx].st = st;
                }
                else el_over_n++;
                /* o169: resolve now (box_begin needs the computed
                   font-size and px caches); push_elem re-resolves
                   idempotently on the stack copy */
                { int pfs = ssp > 0 ? sstack[ssp - 1].fspx : FS_DEFAULT;
                  if (pfs <= 0) pfs = FS_DEFAULT;
                  style_resolve(&st, pfs);
                  if (elidx >= 0) els[elidx].st = st; }
                if (ctxdepth >= 2) fam_note_child(&famstk[ctxdepth - 2], &sd, elidx, inl);
                if (st.hide == 1) { p = skip_element(after, tag); continue; }
                /* o171: out-of-flow elements leave the stream here:
                   their subtree is snapshotted and reparsed after
                   the main flow (pos_defer / pos_pass2). Inside
                   table cells / flex items the shared-line machinery
                   cannot host them, so they stay in flow (counted). */
                if ((st.pos == 2 || st.pos == 3) && !pos_reparse) {
                    bool fx_item_ctx = fxsp > 0 && fxs[fxsp - 1].active && ssp > 0 && sstack[ssp - 1].boxidx == fxs[fxsp - 1].cont_box;
                    if (!in_cell && tblsp == 0 && !fx_item_ctx) { p = pos_defer(rawtag, tag, after, &st, elidx); continue; }
                    pos_part++;
                }
                /* o169: flex/grid degradation is counted in box_begin
                   (the display dispatch point), not here */
                bool blk = is_block_tag(tag) || tag_eq(tag, "td") || tag_eq(tag, "th") || st.disp == 3 || st.disp == 4 || st.flt > 0; /* o170/o173: flex and grid containers are block-level; a float blockifies its element */
                int boxidx = -1;
                if (blk) {
                    /* o169: a new cell/row implicitly closes the open one */
                    if (tag_eq(tag, "td") || tag_eq(tag, "th")) tbl_close_cell_if_open();
                    else if (tag_eq(tag, "tr") || tag_eq(tag, "thead") || tag_eq(tag, "tbody") || tag_eq(tag, "tfoot")) tbl_close_row_if_open();
                    flush_if_content();
                    if (st.clr > 0) flt_clear_check(&st);   /* o173: clear pushes the stream below the float first */
                    g_box_content = after;
                    boxidx = box_begin(elidx, tag, &st, true);
                    if (pend_tbl_hook == 9) tbl_cell_begin(boxidx, &st);
                    if (pend_fx_item) fx_item_begin(boxidx, &st);
                    if (pend_gd_item) gd_item_begin(boxidx, &st);
                    if (pend_flt) float_begin(boxidx, &st);
                    push_elem(tag, &st, true);
                    box_block_open(boxidx, &st);
                    if (pend_fx_cont) fx_container_begin(after, boxidx, &st);
                    if (pend_grid_cont) gd_container_begin(after, boxidx, &st);
                    if (pend_tbl_hook == 7) tbl_table_begin(after, boxidx);
                    else if (pend_tbl_hook == 8) tbl_row_begin(boxidx);
                    if (tag_eq(tag, "html")) g_root_fs = st.fspx > 0 ? st.fspx : FS_DEFAULT;
                    if (tag_eq(tag, "li")) emit_text("* ", 2);
                    if (tag_eq(tag, "pre")) { pre_mode = 1; }
                } else {
                    g_box_content = after;
                    boxidx = box_begin(elidx, tag, &st, false);
                    if (pend_fx_item) fx_item_begin(boxidx, &st);
                    if (pend_gd_item) gd_item_begin(boxidx, &st);
                    push_elem(tag, &st, false);
                }
                if (elidx >= 0) els[elidx].box = (short)boxidx;
                if (ssp > 0) { sstack[ssp - 1].elidx = (short)elidx; sstack[ssp - 1].patch_idx = (short)patch_index_of(pt); sstack[ssp - 1].boxidx = (short)boxidx; }
                if (tag_eq(tag, "a")) {
                    char href[256];
                    if (get_attr(rawtag, "href", href, 256) && href[0] && nlinks < MAXLINK) {
                        resolve_url(cur_url, href, links[nlinks].url, 256);
                        links[nlinks].line = -1; links[nlinks].c0 = -1; links[nlinks].c1 = -1;
                        links[nlinks].form = -1; /* o153: plain navigation link */
                        links[nlinks].ffield = -1;
                        links[nlinks].dl = 0; links[nlinks].dlname[0] = 0;
                        if (has_attr(rawtag, "download")) {
                            links[nlinks].dl = 1;
                            char dn[96];
                            if (get_attr(rawtag, "download", dn, 96) && dn[0]) scopy(links[nlinks].dlname, dn, 96);
                        }
                        cur_link = nlinks++;
                        if (elidx >= 0) els[elidx].link = (short)cur_link; /* o170 */
                        scopy(cur_href, href, 256);
                    }
                }
                p = after;
                continue;
            }
            p = after;
            continue;
        }
        /* text run */
        {
            int o = 0;
            const char *s = p;
            while (*s && *s != '<') {
                if (*s == '&') {
                    u32 cp; int adv = decode_entity(s, &cp);
                    if (adv) {
                        char tmp[8]; u32 oo = 0; utf8_put(tmp, &oo, 8, cp);
                        if (o + (int)oo >= 4000) break;
                        for (u32 k = 0; k < oo; k++) tbuf[o++] = tmp[k];
                        s += adv; continue;
                    }
                }
                if (o >= 4000) break;
                tbuf[o++] = *s++;
            }
            p = s;
            if (o) {
                tbuf[o] = 0;
                for (int k = 0; k < o; k++) if (tbuf[k] != ' ' && tbuf[k] != '\t' && tbuf[k] != '\n' && tbuf[k] != '\r') { ctx_note_text(); break; }
                /* o170: a non-whitespace text run directly inside a
                   row flex container is an anonymous flex item */
                if (fxsp > 0 && ssp > 0 && fxs[fxsp - 1].active && fxs[fxsp - 1].row
                    && sstack[ssp - 1].boxidx == fxs[fxsp - 1].cont_box
                    && fxs[fxsp - 1].cur_item_box < 0
                    && fxs[fxsp - 1].next_item < fxs[fxsp - 1].n_items
                    && fxs[fxsp - 1].items[fxs[fxsp - 1].next_item].is_text
                    && !fx_text_is_ws(tbuf, o)) {
                    fx_text_run(&fxs[fxsp - 1], tbuf, o);
                } else if (gdsp > 0 && ssp > 0 && gds[gdsp - 1].active
                    && sstack[ssp - 1].boxidx == gds[gdsp - 1].cont_box
                    && gds[gdsp - 1].cur_item_box < 0
                    && gds[gdsp - 1].next_item < gds[gdsp - 1].n_items
                    && gds[gdsp - 1].items[gds[gdsp - 1].next_item].is_text
                    && !fx_text_is_ws(tbuf, o)) {
                    gd_text_run(&gds[gdsp - 1], tbuf, o);
                } else emit_text(tbuf, o);
            }
        }
    }
}

/* ---------------- loading ---------------- */
static const char *START_HTML =
    "<html><head><title>Alex OS Browser</title></head><body>"
    "<h1>Alex OS Browser</h1>"
    "<p>Welcome to the web, Alex OS style. Type a URL in the address bar "
    "and press Enter, click a link, or use the back and forward buttons.</p>"
    "<p>Try the local test server:</p>"
    "<p><a href=\"http://10.0.2.2:8123/index.html\">Local test server home</a></p>"
    "<p><a href=\"https://10.0.2.2:8443/index.html\">Local test server (HTTPS)</a></p>"
    "<p>Or read a page stored on this machine:</p>"
    "<p><a href=\"file:///README.HTM\">README.HTM on disk</a></p>"
    "</body></html>";
static void load_start(void) {
    scopy((char *)page, START_HTML, PAGE_CAP);
    pagelen = slen(page);
    layout();
    scopy(status, "Start page", 96);
}
static void set_status_loaded(void) {
    scopy(status, "Loaded, bytes: ", 96);
    int v = (int)pagelen, i = 0, o = slen(status);
    char rev[16];
    while (v) { rev[i++] = (char)('0' + v % 10); v /= 10; }
    if (!i) rev[i++] = '0';
    while (i) status[o++] = rev[--i];
    status[o] = 0;
}
static int nav_chain;          /* consecutive script-triggered navigations */
static bool in_script_nav;
static void patches_clear(void) { for (int i = 0; i < MAXPATCH; i++) patches[i].used = false; }
static void show_download_page(dl_result_t *dl, int st); /* o187: defined below browser_click helpers */
static void browser_load_inner(const char *url) {
    scopy(cur_url, url, 512);
    serial_text("[BROWSE] open "); serial_text(cur_url); serial_text("\r\n");
    if (!in_script_nav) nav_chain = 0;
    in_script_nav = false;
    patches_clear();
    js_dirty = false;
    scripts_pending = true; diag_budget = 6; /* o168 */
    if (ci_n_eq(url, "about:")) { load_start(); return; }
    if (ci_n_eq(url, "file://")) {
        u64 got = 0;
        if (fs_read_file(url + 7, page, PAGE_CAP - 1, &got)) {
            pagelen = (u32)got; page[pagelen] = 0;
            layout();
            scopy(status, "Loaded from disk", 96);
        } else {
            scopy((char *)page, "<h1>File not found</h1><p>The file in the file:// URL does not exist.</p>", PAGE_CAP);
            pagelen = slen(page);
            layout();
            scopy(status, "file: not found", 96);
        }
        return;
    }
    char u[512];
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://")) {
        scopy(u, "http://", 512); scat(u, url, 512);
    } else scopy(u, url, 512);
    bool https = is_https(u);
    scopy(status, https ? "Loading (HTTPS)..." : "Loading...", 96);
    wm_redraw();
    int st = 0;
    dl_result_t dl;
    dl.active = false; dl.failed = false; dl.filename[0] = 0; dl.path[0] = 0; dl.sha[0] = 0; dl.bytes = 0;
    if (fetch_url(u, &st, &dl, 0)) {
        if (dl.active) { show_download_page(&dl, st); return; }
        layout();
        if (https) scopy(status, net_https_unpinned() ? "HTTPS loaded (unverified, TOFU)" : "HTTPS loaded (certificate verified)", 96);
        else if (st == 200 || st == 0) set_status_loaded();
        else {
            scopy(status, "HTTP ", 96);
            int v = st, i = 0, o = slen(status); char rev[8];
            while (v) { rev[i++] = (char)('0' + v % 10); v /= 10; }
            if (!i) rev[i++] = '0';
            while (i) status[o++] = rev[--i];
            status[o] = 0;
        }
        serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
#if FONT_VECTOR
        ttf_stats_print();   /* o176: glyph cache hits/miss/bytes */
#endif
    } else if (https) {
        const char *e = net_https_error();
        scopy((char *)page, "<h1>HTTPS load failed</h1><p>The TLS handshake or transfer failed.</p><p>Error: ", PAGE_CAP);
        int pl = slen(page);
        if (e) { int q = 0; while (e[q] && pl < PAGE_CAP - 64) page[pl++] = e[q++]; page[pl] = 0; }
        scat((char *)page, "</p>", PAGE_CAP);
        pagelen = slen(page);
        layout();
        scopy(status, "Error: TLS failed", 96);
    } else {
        scopy((char *)page, "<h1>Load failed</h1><p>Could not fetch this page. Check the URL and the network (try ping in the kernel shell).</p>", PAGE_CAP);
        pagelen = slen(page);
        layout();
        scopy(status, "Error: fetch failed", 96);
    }
}
extern void js_lock(void);
extern void js_unlock(void);
static void browser_load(const char *url) { js_lock(); browser_load_inner(url); js_unlock(); }
static void browser_navigate(const char *url) {
    char resolved[512];
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://") && !ci_n_eq(url, "about:")) {
        scopy(resolved, "http://", 512); scat(resolved, url, 512);
    } else scopy(resolved, url, 512);
    if (hpos < hcount - 1) hcount = hpos + 1;
    if (hcount < 10) { scopy(hist[hcount], resolved, 256); hpos = hcount++; }
    else {
        for (int i = 0; i < 9; i++) scopy(hist[i], hist[i + 1], 256);
        scopy(hist[9], resolved, 256); hpos = 9;
    }
    browser_load(resolved);
}
static void browser_back(void) { if (hpos > 0) { hpos--; browser_load(hist[hpos]); } }
static void browser_forward(void) { if (hpos < hcount - 1) { hpos++; browser_load(hist[hpos]); } }

/* ---------------- O41-3b: script execution + DOM API for jsdom ---------------- */
static void run_page_scripts(void) {
    serial_text("[L151] bgp\r\n");
    jsdom_begin_page();
    serial_text("[L151] bgp-done\r\n");
    for (int i = 0; i < nscripts; i++) {
        if (pg_scripts[i].external) {
            u32 got = fetch_binary(pg_scripts[i].src, imgfetch, (u32)sizeof(imgfetch));
            if (got) {
                imgfetch[got < sizeof(imgfetch) ? got : sizeof(imgfetch) - 1] = 0;
                jsdom_eval((const char *)imgfetch, got, pg_scripts[i].src);
            } else {
                serial_text("[JS] script load failed: "); serial_text(pg_scripts[i].src); serial_text("\r\n");
            }
        } else {
            serial_text("[L151] ev\r\n");
            jsdom_eval(doc_base + pg_scripts[i].off, pg_scripts[i].len, "inline");
            serial_text("[L151] ev-done\r\n");
        }
        char nav[512];
        if (jsdom_nav_pending(nav, 512)) {
            if (nav_chain < 4) {
                nav_chain++;
                in_script_nav = true;
                browser_navigate(nav);
            } else {
                serial_text("[JS] nav chain too deep, ignored\r\n");
            }
            return;
        }
    }
    if (js_dirty) { js_dirty = false; layout(); }
}

const char *browser_cur_url(void) { return cur_url; }
const char *browser_page_title(void) { return pagetitle; }

/* Periodic pump from the desktop beat thread: fires due JS timers and
   applies pending patches even when the browser window is idle (no
   renders are happening to drive jsdom_pump). */
void browser_tick(void) {
    if (!started) return;
    /* o182: an outstanding async transfer also keeps the beat alive
       (its pump advances the state machine; its settle runs inside
       jsdom_pump below, under js_lock). */
    if (!jsdom_timers_pending() && !js_dirty && !jsdom_nav_peek() && !net_async_pending() && !net_ws_pending() && !net_media_pending() && !net_media_events_pending()) return;
    net_async_pump();   /* o182: no js_lock held here (pump takes net_rx_lock only) */
    net_ws_pump();      /* o184: WebSocket pump (takes js_lock for Parts B+C) */
    net_media_pump();   /* o192: MJPEG stream pump (takes js_lock for Parts B+C) */
    browser_video_pump();   /* o192: decode at most one pending frame per beat */
    jsdom_pump();
    char nav[512];
    if (jsdom_nav_pending(nav, 512)) {
        if (nav_chain < 8) {
            in_script_nav = true;
            nav_chain++;
            browser_navigate(nav);
        }
        return;
    }
    if (js_dirty) { js_dirty = false; layout(); wm_redraw(); }
}
void browser_resolve(const char *rel, char *out, int cap) { resolve_url(cur_url, rel, out, cap); }
void browser_resolve_base(const char *base, const char *rel, char *out, int cap) { resolve_url(base, rel, out, cap); }
void browser_set_title(const char *t) { scopy(pagetitle, t, 128); }
int browser_layout_gen(void) { return layout_gen; }
int browser_el_count(void) { return nels; }
static bool id_eq(const char *a, const char *b) { return ci_eq(a, b, slen(b)) && slen(a) == slen(b); }
int browser_el_by_id(const char *id) {
    if (!id || !id[0]) return -1;
    for (int i = 0; i < nels; i++) if (els[i].id[0] && id_eq(els[i].id, id)) return i;
    return -1;
}
/* o172: querySelector shares the CSS engine's selector parser and
   matcher (o167 3.o172: one selector dialect, not two). The chain is
   rebuilt from the box tree; previous siblings are not reconstructed
   on this path, so sibling combinators do not match here (counted
   nowhere -- the [SEL] counters describe stylesheet parsing only). */
static bool sel_match(const elrec_t *e, const char *sel) {
    static crule tmp;
    int sv0 = sel_desc_n, sv1 = sel_child_n, sv2 = sel_adj_n, sv3 = sel_sib_n, sv4 = sel_attr_n, sv5 = sel_pseudo_n;
    int pr = sel_parse_complex(sel, slen(sel), &tmp);
    sel_desc_n = sv0; sel_child_n = sv1; sel_adj_n = sv2; sel_sib_n = sv3; sel_attr_n = sv4; sel_pseudo_n = sv5;
    if (pr != 1) return false;
    if (tmp.ncp == 1) {
        sdat_t d; sdat_init(&d, e->tag);
        scopy(d.cls, e->cls, 96); scopy(d.id, e->id, 48);
        d.nat = e->nat;
        for (int k = 0; k < e->nat; k++) { scopy(d.at_name[k], e->at_name[k], 20); scopy(d.at_val[k], e->at_val[k], 48); }
        d.cix = e->cix; d.tix = e->tix;
        return comp_match(&tmp.cp[0], &d);
    }
    int bi = e->box;
    if (bi < 0 || bi >= nboxes) return false;
    static cctx_t ch6[41];
    int path[41]; int np = 0;
    for (int b = bi; b >= 0 && np < 41; b = boxes[b].parent) path[np++] = b;
    int dep = 0;
    for (int k = np - 1; k >= 0 && dep < 41; k--) {
        box_t *b = &boxes[path[k]];
        cctx_t *c = &ch6[dep];
        c->npsib = 0; c->ncust = 0; c->nicust = 0;
        if (b->elidx >= 0 && b->elidx < nels) {
            elrec_t *er = &els[b->elidx];
            sdat_init(&c->s, er->tag);
            scopy(c->s.cls, er->cls, 96); scopy(c->s.id, er->id, 48);
            c->s.nat = er->nat;
            for (int m = 0; m < er->nat; m++) { scopy(c->s.at_name[m], er->at_name[m], 20); scopy(c->s.at_val[m], er->at_val[m], 48); }
            c->s.cix = er->cix; c->s.tix = er->tix;
        } else sdat_init(&c->s, b->tag);
        dep++;
    }
    return sel_match_chain(&tmp, ch6, dep);
}
int browser_el_by_selector(const char *sel, int nth) {
    if (!sel || !sel[0]) return -1;
    for (int i = 0; i < nels; i++) if (sel_match(&els[i], sel)) { if (nth-- == 0) return i; }
    return -1;
}
bool browser_el_info(int idx, char *tag, int tc, char *id, int ic, char *cls, int cc, char *onclick, int oc) {
    if (idx < 0 || idx >= nels) return false;
    if (tag) scopy(tag, els[idx].tag, tc);
    if (id) scopy(id, els[idx].id, ic);
    if (cls) scopy(cls, els[idx].cls, cc);
    if (onclick) scopy(onclick, els[idx].onclick, oc);
    return true;
}
const char *browser_el_text(int idx) {
    if (idx < 0 || idx >= nels) return "";
    return els[idx].text;
}
static void strip_tags(const char *in, char *out, int cap) {
    int o = 0; bool intag = false;
    for (int i = 0; in[i] && o < cap - 1; i++) {
        if (in[i] == '<') { intag = true; continue; }
        if (in[i] == '>') { intag = false; continue; }
        if (!intag) out[o++] = in[i];
    }
    out[o] = 0;
}
void browser_el_set_text(int idx, const char *text, bool is_html) {
    if (idx < 0 || idx >= nels || !text) return;
    elpatch_t *pt = patch_find(els[idx].id[0] ? els[idx].id : 0, layout_gen, idx, true);
    if (!pt) return;
    pt->has_text = true; pt->is_html = is_html;
    scopy(pt->text, text, 1024);
    if (is_html) strip_tags(text, els[idx].text, 224);
    else scopy(els[idx].text, text, 224);
    js_dirty = true;
}
static void camel_to_kebab(const char *in, char *out, int cap) {
    int o = 0;
    for (int i = 0; in[i] && o < cap - 2; i++) {
        char c = in[i];
        if (c >= 'A' && c <= 'Z') { out[o++] = '-'; out[o++] = (char)(c + 32); }
        else out[o++] = c;
    }
    out[o] = 0;
}
void browser_el_set_style_prop(int idx, const char *prop, const char *val) {
    if (idx < 0 || idx >= nels || !prop || !val) return;
    elpatch_t *pt = patch_find(els[idx].id[0] ? els[idx].id : 0, layout_gen, idx, true);
    if (!pt) return;
    char kebab[40]; camel_to_kebab(prop, kebab, 40);
    char decl[160]; decl[0] = 0;
    scat(decl, kebab, 160); scat(decl, ":", 160); scat(decl, val, 160);
    cdelta d; delta_init(&d);
    cdelta di; delta_init(&di);
    parse_decls(decl, slen(decl), &d, &di);
    delta_apply(&pt->st, &d);
    delta_apply(&pt->st, &di);
    pt->has_st = true;
    js_dirty = true;
}
bool browser_el_get_style_prop(int idx, const char *prop, char *out, int cap) {
    if (idx < 0 || idx >= nels || !prop) return false;
    cdelta eff = els[idx].st;
    elpatch_t *pt = patch_find(els[idx].id[0] ? els[idx].id : 0, layout_gen, idx, false);
    if (pt && pt->has_st) delta_apply(&eff, &pt->st);
    char kebab[40]; camel_to_kebab(prop, kebab, 40);
    out[0] = 0;
    if (ci_n_eq(kebab, "color")) {
        if (eff.fg != 0xFFFFFFFFu) { static const char *H = "0123456789abcdef"; u32 c = eff.fg; out[0] = '#'; for (int i = 0; i < 6; i++) out[1 + i] = H[(c >> (20 - 4 * i)) & 15]; out[7] = 0; }
    } else if (ci_n_eq(kebab, "background-color") || ci_n_eq(kebab, "background")) {
        if (eff.bg != 0xFFFFFFFFu) { static const char *H = "0123456789abcdef"; u32 c = eff.bg; out[0] = '#'; for (int i = 0; i < 6; i++) out[1 + i] = H[(c >> (20 - 4 * i)) & 15]; out[7] = 0; }
    } else if (ci_n_eq(kebab, "display")) {
        const char *dv = "block";
        if (eff.disp == 5) dv = "none";
        else if (eff.disp == 1) dv = "inline";
        else if (eff.disp == 2) dv = "inline-block";
        else if (eff.disp == 3) dv = "flex";
        else if (eff.disp == 4) dv = "grid";
        scopy(out, dv, cap);
    } else if (ci_n_eq(kebab, "font-size")) {
        /* o175: the true computed px size (was: 32px iff scale==2) */
        int v = eff.fspx > 0 ? eff.fspx : (eff.scale == 2 ? 32 : 16);
        char num[12]; int nd = 0, vv = v;
        if (vv == 0) num[nd++] = '0';
        else { char rev[12]; int nr = 0; while (vv > 0) { rev[nr++] = (char)('0' + vv % 10); vv /= 10; } while (nr > 0) num[nd++] = rev[--nr]; }
        num[nd] = 0; scopy(out, num, cap); scat(out, "px", cap);
    } else if (ci_n_eq(kebab, "font-family")) {
        /* o179: a named family reads back its stored name (o178's
           "named reads back empty" gap is closed); otherwise the
           generic family name as before. */
        if (eff.famname[0]) scopy(out, eff.famname, cap);
        else { static const char *FN[] = {"", "serif", "sans-serif", "monospace", "cursive", "fantasy", ""};
               scopy(out, FN[eff.fam >= 0 && eff.fam <= 6 ? eff.fam : 0], cap); }
    } else if (ci_n_eq(kebab, "font-weight")) {
        /* o178: numeric weight (resolved; 400/700 defaults). The
           old "bold"/"normal" readback is replaced; no harness
           asserted the old form (grep, 2026-11-09). */
        int wv = (eff.weight >= 100 && eff.weight <= 900) ? eff.weight : 400;
        char wb[8];
        wb[0] = (char)('0' + wv / 100); wb[1] = (char)('0' + (wv / 10) % 10);
        wb[2] = (char)('0' + wv % 10); wb[3] = 0;
        scopy(out, wb, cap);
    } else if (ci_n_eq(kebab, "font-style")) {
        /* o178: 2 italic, 3 oblique, else normal */
        scopy(out, eff.style == 2 ? "italic" : eff.style == 3 ? "oblique" : "normal", cap);
    } else if (ci_n_eq(kebab, "text-align")) {
        scopy(out, eff.align == 1 ? "center" : eff.align == 2 ? "right" : "left", cap);
    } else return false;
    return true;
}
void browser_el_set_attr(int idx, const char *name, const char *val) {
    if (idx < 0 || idx >= nels || !name || !val) return;
    if (ci_n_eq(name, "id")) scopy(els[idx].id, val, 48);
    else if (ci_n_eq(name, "class")) scopy(els[idx].cls, val, 96);
    else if (ci_n_eq(name, "onclick")) scopy(els[idx].onclick, val, 192);
}
void browser_ensure(void) {
    if (started) return;
    started = true;
    scopy(hist[0], "about:start", 256); hpos = 0; hcount = 1;
    browser_load("about:start");
}
const char *browser_title(void) {
    if (pagetitle[0]) {
        int n = 0; const char *p = "Browser - ";
        while (*p && n < 142) titlebuf[n++] = *p++;
        for (int i = 0; pagetitle[i] && n < 142; i++) titlebuf[n++] = pagetitle[i];
        titlebuf[n] = 0;
        return titlebuf;
    }
    return "Browser";
}

/* ---------------- rendering ---------------- */
static void txt(int x, int y, const char *s, u32 c) { console_text((u64)x, (u64)y, s, c); }
static void rect(int x, int y, int w, int h, u32 c) { console_fill_rect((u64)x, (u64)y, (u64)w, (u64)h, c); }
#define DIMC 0x009fb6c2u
/* o175: glyphs are drawn at their true px size by fractional
   nearest-neighbour scaling of the bitmap faces: source pixel
   (xx,yy) lands on dest span [xx*w/gw,(xx+1)*w/gw) x
   [yy*px/16,(yy+1)*px/16). At px==16/32 this is pixel-identical
   to the old integer-scale renderer (spans are exactly 1/2 px). */
/* o178: bold is now the LEVEL (0 plain, 1 = weight 500..699,
   2 = weight >= 700); fam is the family code (fontm dispatch);
   ital = 1 shears the glyph 1/4 (≈14 deg) about the cell bottom.
   Advance is NOT changed by bold/italic (documented). */
static void draw_text_run(int x, int y, const char *s, int n, u32 fg, int bold, int px, int fam, int ital) {
    if (px < 1) px = 1;
    /* o179: an exact-weight web face is a true bold face (no
       double-strike), an exact-style web face is a true italic
       (no shear); otherwise the synthetic paths below would
       double-bold / over-slant the glyph (~28 deg). */
    if (fam & 0x10000) bold = 0;
    if (fam & 0x20000) ital = 0;
    int cx = x;
    int i = 0;
    while (i < n) {
        int adv; u32 cp = utf8_at(s + i, &adv);
        i += adv;
        int gw = 8, iscjk = 0;
        const unsigned char *g = font_glyph(cp, &gw, &iscjk);
        int w = font_advance_fam(cp, px, fam);
#if FONT_VECTOR
        /* o176: vector glyph path. bx/by place the bitmap with its
           top-left at (cx + bx, y + by); the bitmap is drawn with
           per-pixel alpha blending, bold double-strike reuses the
           bitmap offset (px >= 22 ? 2 : 1). Empty glyphs (space)
           return a valid pointer with vw == 0: advance only. */
        {
            int vw = 0, vh = 0, vbx = 0, vby = 0, vadv = 0;
            const u8 *vb = font_vec_glyph_fam(cp, px, &vw, &vh, &vbx, &vby, &vadv, fam);
            if (vb) {
                int reps = bold ? 2 : 1;
                int bdx = bold >= 2 ? (px >= 22 ? 2 : 1) : 1;   /* o178: level 1 always offsets 1 */
                for (int rep = 0; rep < reps; rep++) {
                    int ox = cx + vbx + (rep ? bdx : 0);
                    int oy = y + vby;
                    for (int yy = 0; yy < vh; yy++) {
                        /* o178: shear 1/4 about the cell bottom; d is
                           the row's distance above the bottom row, so
                           descenders (below the baseline) slant left */
                        int d = (px - 1) - (vby + yy);
                        int shx = ital ? (d >= 0 ? (d + 2) / 4 : -((-d + 2) / 4)) : 0;
                        for (int xx = 0; xx < vw; xx++) {
                            int lv = vb[yy * vw + xx];
                            if (lv) console_blend_pixel((u64)(ox + xx + shx), (u64)(oy + yy), fg, lv);
                        }
                    }
                }
                cx += w + g_ls_px;
                continue;
            }
        }
#endif
        int reps = bold ? 2 : 1;
        int bdx = bold >= 2 ? (px >= 22 ? 2 : 1) : 1;   /* o178: level 1 always offsets 1 */
        for (int rep = 0; rep < reps; rep++) {
            int ox = cx + (rep ? bdx : 0);
            for (int yy = 0; yy < 16; yy++) {
                int dy0 = yy * px / 16, dy1 = (yy + 1) * px / 16;
                if (dy1 <= dy0) continue;   /* source row dropped by downscale */
                /* o178: shear 1/4 about the cell bottom */
                int shx = ital ? (((px - 1 - dy0) + 2) / 4) : 0;
                u32 row = iscjk ? (((u32)g[yy * 2] << 8) | g[yy * 2 + 1]) : g[yy];
                int run0 = -1, run1 = -1;
                for (int xx = 0; xx <= gw; xx++) {
                    bool on = xx < gw && (iscjk ? (row & (0x8000u >> xx)) : (row & (0x80u >> xx)));
                    int dx0 = xx * w / gw, dx1 = (xx + 1) * w / gw;
                    if (on) {
                        if (run0 < 0) run0 = dx0;
                        if (dx1 > run1) run1 = dx1;
                    }
                    if ((!on || xx == gw) && run0 >= 0) {
                        if (run1 > run0) console_fill_rect((u64)(ox + run0 + shx), (u64)(y + dy0), (u64)(run1 - run0), (u64)(dy1 - dy0), fg);
                        run0 = -1; run1 = -1;
                    }
                }
            }
        }
        cx += w + g_ls_px;   /* o173: letter-spacing */
    }
}
static int line_text_px(const char *s, int n, int fspx, int fam) {
    int px = 0, i = 0;
    if (fspx < 1) fspx = 1;
    while (i < n) { int adv; u32 cp = utf8_at(s + i, &adv); px += font_advance_fam(cp, fspx, fam) + g_ls_px; i += adv; }   /* o173: letter-spacing */
    return px;
}
/* o178: a seg whose family/italic deviates from its line is
   "own-draw" (the base pass skips its range, the seg loop draws
   it). Mixed-family lines measure each byte in the family that
   actually draws it; single-family lines measure exactly as
   line_text_px(..., linefam[li]). s MUST be lines[li]. */
static bool line_has_own(int li) {
    for (int k = 0; k < nsegs; k++)
        if (segs[k].line == li && (segs[k].fam != linefam[li] || segs[k].ital != lineital[li]
            || segs[k].web != lineweb[li] || segs[k].wfl != linewfl[li])) return true;
    return false;
}
static bool line_byte_own(int li, int bytecol) {
    for (int k = 0; k < nsegs; k++)
        if (segs[k].line == li && bytecol >= segs[k].c0 && bytecol < segs[k].c1
            && (segs[k].fam != linefam[li] || segs[k].ital != lineital[li]
            || segs[k].web != lineweb[li] || segs[k].wfl != linewfl[li])) return true;
    return false;
}
/* o178: line_text_px_run over a suffix of the line (base = the byte
   column the suffix starts at); the seg lookup is offset by base.
   line_text_px_run is the base-0 wrapper (s must be lines[li]). */
static int line_text_px_run2(const char *s, int n, int fspx, int li, int base) {
    if (!line_has_own(li)) return line_text_px(s, n, fspx, famx_line(li));
    int px = 0, i = 0;
    if (fspx < 1) fspx = 1;
    while (i < n) {
        int adv; u32 cp = utf8_at(s + i, &adv);
        int fam = famx_line(li);
        for (int k = nsegs - 1; k >= 0; k--) {   /* last covering seg wins (first-letter over word) */
            if (segs[k].line == li && i + base >= segs[k].c0 && i + base < segs[k].c1
                && (segs[k].fam != linefam[li] || segs[k].ital != lineital[li]
                || segs[k].web != lineweb[li] || segs[k].wfl != linewfl[li])) { fam = famx_seg(&segs[k]); break; }
        }
        px += font_advance_fam(cp, fspx, fam) + g_ls_px;
        i += adv;
    }
    return px;
}
static int line_text_px_run(const char *s, int n, int fspx, int li) {
    return line_text_px_run2(s, n, fspx, li, 0);
}
/* o178: draw the base pass of a mixed-family line as gap runs,
   skipping own-draw seg ranges (their shape would otherwise smear
   over the line family's base strike). */
static void draw_line_gaps(int tx, int ly, int li, int drawlen, int fspx) {
    int gp = 0;
    while (gp < drawlen) {
        int g0 = gp, g1 = gp;
        while (g1 < drawlen && !line_byte_own(li, g1)) g1++;
        if (g1 > g0) draw_text_run(tx + line_text_px_run(lines[li], g0, fspx, li), ly, lines[li] + g0, g1 - g0, FG, 0, fspx, famx_line(li), lineital[li]);
        gp = g1;
        while (gp < drawlen && line_byte_own(li, gp)) gp++;
    }
}
static void clamp_scroll(int viewh) {
    if (scroll_lines < 0) scroll_lines = 0;
    if (scroll_lines > nlines) scroll_lines = nlines;
    int acc = 0;
    for (int li = scroll_lines; li < nlines; li++) acc += lineh[li];
    while (scroll_lines > 0 && acc < viewh) { scroll_lines--; acc += lineh[scroll_lines]; }
}
void browser_render(int x, int y, int w, int h) {
    browser_ensure();
    int by = y + 24;
    rect(x + 8, by + 4, 26, 22, PANEL_C); txt(x + 14, by + 7, "<", hpos > 0 ? FG : DIMC);
    rect(x + 38, by + 4, 26, 22, PANEL_C); txt(x + 44, by + 7, ">", hpos < hcount - 1 ? FG : DIMC);
    rect(x + 68, by + 4, 26, 22, PANEL_C); txt(x + 74, by + 7, "R", FG);
    rect(x + 100, by + 4, w - 108, 22, editing ? 0x002a3c4c : PANEL_C);
    const char *shown = editing ? editbuf : cur_url;
    char clipped[104]; int ci = 0;
    int maxc = (w - 116) / 8;
    int start = slen(shown) > maxc ? slen(shown) - maxc : 0;
    while (shown[start + ci] && ci < maxc && ci < 103) { clipped[ci] = shown[start + ci]; ci++; }
    if (editing && ci < 103) clipped[ci++] = '_';
    clipped[ci] = 0;
    txt(x + 106, by + 7, clipped, FG);
    int ctop = by + 34;
    int cheight = h - 24 - 34 - 18;
    if (cheight < 16) cheight = 16;
    int newcols = (w - 52) / 8; if (newcols > 100) newcols = 100; if (newcols < 20) newcols = 20;
    static int last_cols = 0;
    if (last_cols != newcols) {
        last_cols = newcols;
        cols_w = newcols;
        layout();
    }
    jsdom_pump();
    {
        char nav[512];
        if (jsdom_nav_pending(nav, 512) && nav_chain < 8) {
            in_script_nav = true;
            nav_chain++;
            browser_navigate(nav);
            return;
        }
    }
    if (js_dirty) { js_dirty = false; layout(); }
    clamp_scroll(cheight);
    int topy = (scroll_lines < nlines) ? (int)line_y[scroll_lines] : 0;   /* o171: shared by the line loop and the border pass */
    rect(x + 2, ctop - 6, w - 4, cheight + 6, page_bg);
    int cy = ctop;
    int cx = x + 12;
    int cw = w - 40;
    /* o176: background pass -- paint every visible line's background
       BEFORE any text is drawn. A vector glyph's descender extends
       ~0.16em below its px line box (DejaVu descent 483/2048 em);
       with the old single-pass order the NEXT line's background
       rect (painted after this line's text) erased that spill, so
       g/j/y/p/Q were visibly flat-bottomed at the line edge. The
       bitmap face never spilled (its ink stays inside the px cell),
       so the single-pass order never showed this. This pass mirrors
       the text loop's visibility/positioning logic exactly; image
       lines paint no background in either pass. */
    {
        int cy2 = ctop;
        for (int li = scroll_lines; li < nlines; li++) {
            int lh = lineh[li];
            bool posi = linepos_arr[li] != 0;
            int ly = posi ? (linepos_arr[li] == 2 ? ctop + (int)line_y[li] : ctop + ((int)line_y[li] - topy)) : cy2;
            if (!posi && linehide_arr[li]) { cy2 += lh; if (cy2 >= ctop + cheight) break; continue; }
            if (!posi && cy2 + lh > ctop + cheight && lineimg[li] < 0 && linevid[li] < 0) break;
            if (lineimg[li] >= 0 || linevid[li] >= 0) { if (!posi) { cy2 += lh; if (cy2 >= ctop + cheight) break; } continue; }
            rect(cx - 10, ly, cw + 8, lh, linebg[li]);
            if (!posi) { cy2 += lh; if (cy2 >= ctop + cheight) break; }
        }
    }
    for (int li = scroll_lines; li < nlines; li++) {
        int lh = lineh[li];
        /* o171: positioned subtree lines draw at their own visual y
           and do not advance the flow cursor; hidden lines (overflow
           clip) consume their flow slot but draw nothing */
        bool posi = linepos_arr[li] != 0;
        int ly = posi ? (linepos_arr[li] == 2 ? ctop + (int)line_y[li] : ctop + ((int)line_y[li] - topy)) : cy;
        if (!posi && linehide_arr[li]) { cy += lh; if (cy >= ctop + cheight) break; continue; }
        if (!posi && cy + lh > ctop + cheight && lineimg[li] < 0 && linevid[li] < 0) break;
        if (lineimg[li] >= 0 || linevid[li] >= 0) {
            /* o192: image and video lines share the nearest-neighbour
               scaler; a video line with no frame yet paints black. */
            img_t *ip = 0; int idw = 0, idh = 0, vdw = 0;
            if (lineimg[li] >= 0) {
                bimg_t *bi = &bimgs[lineimg[li]];
                ip = &bi->im; idw = bi->dw; idh = bi->dh;
            } else {
                vid_t *vd = &vids[linevid[li]];
                vdw = vd->dw;
                if (vd->has_front) { ip = &vd->front; idw = vd->dw; idh = vd->dh; }
            }
            int rows = lh;
            if (ly + rows > ctop + cheight) rows = ctop + cheight - ly;
            if (ip && ip->px) {
                for (int ry = 0; ry < rows; ry++) {
                    int sy = ry * ip->h / idh;
                    int runx = -1; u32 runc = 0;
                    for (int rx = 0; rx < idw && rx < cw; rx++) {
                        int sx = rx * ip->w / idw;
                        u32 c = ip->px[sy * ip->w + sx];
                        if ((c >> 24) < 128) c = page_bg;
                        else c &= 0x00FFFFFF;
                        if (runx < 0 || c != runc) {
                            if (runx >= 0) rect(cx + runx, ly + ry, rx - runx, 1, runc);
                            runx = rx; runc = c;
                        }
                    }
                    if (runx >= 0) rect(cx + runx, ly + ry, idw - runx > cw ? cw - runx : idw - runx, 1, runc);
                }
            } else if (linevid[li] >= 0) {
                rect(cx, ly, vdw < cw ? vdw : cw, rows, 0x00000000);
            }
            if (!posi) { cy += lh; if (cy >= ctop + cheight) break; }
            continue;
        }
        if (linectl[li] >= 0) {
            /* o193: control bar -- play/pause button + indeterminate
               progress + frame count. The bar never claims a total it
               does not know: while playing the fill cycles as an
               activity indicator; once ended it fills fully and the
               text reads "f N/N". */
            vid_t *vd = &vids[linectl[li]];
            int bx = cx, by = ly + 2;
            rect(bx, by, 40, 20, PANEL_C);
            txt(bx + 14, by + 3, vd->paused ? ">" : "||", FG);
            int tw = vd->dw - 56; if (tw < 16) tw = 16;
            rect(cx + 48, ly + 10, tw, 8, 0x00222222u);
            int fill = vd->ended ? tw : (int)(((vd->seq % 10) + 1) * (u32)tw / 10);
            if (fill > 0) rect(cx + 48, ly + 10, fill, 8, FG);
            char tb[32]; int o = 0;
            tb[o++] = 'f'; tb[o++] = ' ';
            char nb[12]; int nn = 0; u32 sv = vd->seq;
            if (!sv) nb[nn++] = '0';
            else { char rev[12]; int rn = 0; while (sv) { rev[rn++] = (char)('0' + sv % 10); sv /= 10; } while (rn) nb[nn++] = rev[--rn]; }
            for (int k = 0; k < nn; k++) tb[o++] = nb[k];
            if (vd->ended) { tb[o++] = '/'; for (int k = 0; k < nn; k++) tb[o++] = nb[k]; }
            tb[o] = 0;
            draw_text_run(cx + 48 + tw + 6, ly + 3, tb, o, FG, 0, linefs[li], famx_line(li), lineital[li]);
            if (!vd->ctl_drawn) {
                vd->ctl_drawn = true;
                serial_text("[VID] ctl-draw tag="); serial_hex32((u32)vd->tag);
                serial_text(" line="); serial_hex32((u32)li); serial_text("\r\n");
            }
            if (!posi) { cy += lh; if (cy >= ctop + cheight) break; }
            continue;
        }
        /* o176: line background already painted in pass 1 above. */
        int len = linelen[li];
        int fspx = linefs[li];
        g_ls_px = linels[li];   /* o173: this line's letter-spacing, for all px math and drawing below */
        int tw = line_text_px_run(lines[li], len, fspx, li);
        int tx = cx + linex[li];
        if (linealign[li] == 1) tx = cx + linex[li] + (cw - linex[li] - tw) / 2;
        else if (linealign[li] == 2) tx = cx + linex[li] + (cw - linex[li] - tw);
        if (tx < cx + linex[li]) tx = cx + linex[li];
        /* o171: horizontal overflow clip: drop trailing glyph cells
           that would cross the clip edge (glyph-granular) */
        int drawlen = len;
        if (lineclip_arr[li] >= 0) {
            int lim = cx + lineclip_arr[li];
            while (drawlen > 0 && tx + line_text_px_run(lines[li], drawlen, fspx, li) > lim) drawlen--;
        }
        /* o178: base pass draws the line family; on a mixed-family
           line it draws gap runs only (own-draw seg ranges are
           left to the seg loop below) */
        if (line_has_own(li)) draw_line_gaps(tx, ly, li, drawlen, fspx);
        else draw_text_run(tx, ly, lines[li], drawlen, FG, 0, fspx, famx_line(li), lineital[li]);
        for (int si = 0; si < nsegs; si++) {
            if (segs[si].line != li) continue;
            int c0 = segs[si].c0, c1 = segs[si].c1;
            if (c1 > drawlen) c1 = drawlen;
            if (c1 <= c0) continue;
            int sx = tx + line_text_px_run(lines[li], c0, fspx, li);
            u32 col = segs[si].color ? segs[si].color : (segs[si].link >= 0 ? LINKC : FG);
            draw_text_run(sx, ly, lines[li] + c0, c1 - c0, col, segs[si].bold, fspx, famx_seg(&segs[si]), segs[si].ital);
            if (segs[si].link >= 0) {
                int x1 = tx + line_text_px_run(lines[li], c1, fspx, li);
                rect(sx, ly + lh - 2, x1 - sx, 1, col);
            }
        }
        if (!posi) { cy += lh; if (cy >= ctop + cheight) break; }
    }
    /* o168: block-box borders from the box tree, clipped to the
       content viewport. Only boxes with an author border appear. */
    {
        int vx0 = cx - 10, vx1 = cx + cw + 8, vy0 = ctop, vy1 = ctop + cheight;
        /* o171: borders paint in stacking order -- negative z first,
           then z == 0 in document order, then positive z -- so an
           overlapping positioned box's border covers the box below
           it, matching the click resolution. Coordinates are the
           visual ones (relative shift / abs anchor applied); fixed
           boxes ignore the scroll offset. */
        for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < nboxes; i++) {
            box_t *b = &boxes[i];
            if (!b->is_block || b->bstyle != 1 || b->bw <= 0 || b->h <= 0) continue;
            if (pass == 0 && !(b->pos > 0 && b->zord < 0)) continue;
            if (pass == 1 && b->zord != 0) continue;
            if (pass == 2 && !(b->pos > 0 && b->zord > 0)) continue;
            int bx = cx + b->visx, byy = (b->pos == 3 && b->deferred_ctx) ? ctop + b->visy : ctop + (b->visy - topy);
            int bwpx = b->bw > 16 ? 16 : b->bw;
            if (byy + b->h < vy0 || byy > vy1 || bx + b->w < vx0 || bx > vx1) continue;
            int ex0 = bx < vx0 ? vx0 : bx, ex1 = bx + b->w > vx1 ? vx1 : bx + b->w;
            if (ex1 > ex0) {
                if (byy >= vy0 && byy < vy1) { int hh = bwpx < vy1 - byy ? bwpx : vy1 - byy; rect(ex0, byy, ex1 - ex0, hh, b->bc); }
                int by2 = byy + b->h - bwpx;
                if (by2 >= vy0 && by2 < vy1) { int hh = bwpx < vy1 - by2 ? bwpx : vy1 - by2; rect(ex0, by2, ex1 - ex0, hh, b->bc); }
            }
            int ey0 = byy < vy0 ? vy0 : byy, ey1 = byy + b->h > vy1 ? vy1 : byy + b->h;
            if (ey1 > ey0) {
                if (bx >= vx0 && bx < vx1) { int ww = bwpx < vx1 - bx ? bwpx : vx1 - bx; rect(bx, ey0, ww, ey1 - ey0, b->bc); }
                int bx2 = bx + b->w - bwpx;
                if (bx2 >= vx0 && bx2 < vx1) { int ww = bwpx < vx1 - bx2 ? bwpx : vx1 - bx2; rect(bx2, ey0, ww, ey1 - ey0, b->bc); }
            }
        }
    }
    rect(x + w - 28, ctop, 20, 20, PANEL_C); txt(x + w - 22, ctop + 2, "^", FG);
    rect(x + w - 28, by + h - 44, 20, 20, PANEL_C); txt(x + w - 22, by + h - 42, "v", FG);
    rect(x + 2, y + h - 18, w - 4, 16, PANEL_C);
    txt(x + 8, y + h - 17, status, DIMC);
}

/* ---------------- input ---------------- */
static int px_to_bytecol(const char *s, int len, int px, int fspx, int fam) {
    int acc = 0, i = 0;
    if (fspx < 1) fspx = 1;
    while (i < len) {
        int adv; u32 cp = utf8_at(s + i, &adv);
        int cw2 = font_advance_fam(cp, fspx, fam);
        if (px < acc + cw2) return i;
        acc += cw2; i += adv;
    }
    return len;
}
/* o153: form submission */
static u32 url_encode_form(char *dst, u32 cap, const char *src) {
    static const char *hex = "0123456789ABCDEF";
    u32 o = 0;
    for (u32 i = 0; src[i]; i++) {
        u8 c = (u8)src[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            if (o < cap) dst[o++] = (char)c;
        } else if (c == ' ') {
            if (o < cap) dst[o++] = '+';
        } else {
            if (o + 3 <= cap) { dst[o++] = '%'; dst[o++] = hex[c >> 4]; dst[o++] = hex[c & 15]; }
        }
    }
    if (o < cap) dst[o] = 0;
    return o;
}
static bool fetch_url_post(const char *url, const char *body, u32 body_len, int *final_status) {
    char cur[2048]; scopy(cur, url, 2048);
    sink_off = 0;
    long got = net_http_post_cb(cur, body, body_len, page_sink, 0);
    int st = net_http_last_status();
    if (got < 0) return false;   /* o178hunt: same stale-status hole as fetch_once; no retry (POST) */
    if (!got && st == 0) return false;
    if (is_redirect(st) && net_http_last_location()[0]) {
        char nxt[512]; resolve_url(cur, net_http_last_location(), nxt, 512);
        serial_text("[BROWSE] redirect "); serial_hex32((u32)st); serial_text(" -> "); serial_text(nxt); serial_text("\r\n");
        return fetch_url(nxt, final_status, 0, 0); /* redirects after POST are GET */
    }
    pagelen = sink_off;
    if (pagelen >= PAGE_CAP) pagelen = PAGE_CAP - 1;
    page[pagelen] = 0;
    scopy(cur_url, cur, 512);
    if (final_status) *final_status = st;
    serial_text("[BROWSE] status "); serial_hex32((u32)st); serial_text(" bytes="); serial_hex32(pagelen); serial_text("\r\n");
    return true;
}
/* o186: multipart POST fetch. Consumes mp on every path (the sync
   engine never frees the handle). Redirects after POST are GET. */
static bool fetch_url_post_mp(const char *url, void *mp, int *final_status) {
    char cur[2048]; scopy(cur, url, 2048);
    sink_off = 0;
    long got = net_http_post_mp_cb(cur, mp, page_sink, 0);
    int st = net_http_last_status();
    if (got < 0) { net_mp_free(mp); return false; }
    if (!got && st == 0) { net_mp_free(mp); return false; }
    if (is_redirect(st) && net_http_last_location()[0]) {
        char nxt[512]; resolve_url(cur, net_http_last_location(), nxt, 512);
        serial_text("[BROWSE] redirect "); serial_hex32((u32)st); serial_text(" -> "); serial_text(nxt); serial_text("\r\n");
        net_mp_free(mp);
        return fetch_url(nxt, final_status, 0, 0);
    }
    pagelen = sink_off;
    if (pagelen >= PAGE_CAP) pagelen = PAGE_CAP - 1;
    page[pagelen] = 0;
    scopy(cur_url, cur, 512);
    if (final_status) *final_status = st;
    serial_text("[BROWSE] status "); serial_hex32((u32)st); serial_text(" bytes="); serial_hex32(pagelen); serial_text("\r\n");
    net_mp_free(mp);
    return true;
}
static void browser_load_post_inner(const char *url, const char *body, u32 body_len) {
    scopy(cur_url, url, 512);
    serial_text("[BROWSE] open "); serial_text(cur_url); serial_text(" (POST)\r\n");
    if (!in_script_nav) nav_chain = 0;
    in_script_nav = false;
    patches_clear();
    js_dirty = false;
    scripts_pending = true; diag_budget = 6; /* o168 */
    char u[512];
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://")) {
        scopy(u, "http://", 512); scat(u, url, 512);
    } else scopy(u, url, 512);
    scopy(status, "Loading...", 96);
    wm_redraw();
    int st = 0;
    if (fetch_url_post(u, body, body_len, &st)) {
        layout();
        if (st == 200 || st == 0) set_status_loaded();
        else {
            scopy(status, "HTTP ", 96);
            int v = st, i = 0, o = slen(status); char rev[8];
            while (v) { rev[i++] = (char)('0' + v % 10); v /= 10; }
            if (!i) rev[i++] = '0';
            while (i) status[o++] = rev[--i];
            status[o] = 0;
        }
        serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
    } else {
        scopy((char *)page, "<h1>Load failed</h1><p>Could not fetch this page. Check the URL and the network (try ping in the kernel shell).</p>", PAGE_CAP);
        pagelen = slen(page);
        layout();
        scopy(status, "Error: fetch failed", 96);
    }
}
static void browser_load_post(const char *url, const char *body, u32 body_len) { js_lock(); browser_load_post_inner(url, body, body_len); js_unlock(); }
/* o186: basename for rendering a chosen file path. */
static const char *path_base(const char *p) {
    const char *b = p;
    for (const char *q = p; *q; q++) if (*q == '/') b = q + 1;
    return b;
}
static void browser_load_post_mp_inner(const char *url, void *mp) {
    scopy(cur_url, url, 512);
    serial_text("[BROWSE] open "); serial_text(cur_url); serial_text(" (POST multipart)\r\n");
    if (!in_script_nav) nav_chain = 0;
    in_script_nav = false;
    patches_clear();
    js_dirty = false;
    scripts_pending = true; diag_budget = 6; /* o168 */
    char u[512];
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://")) {
        scopy(u, "http://", 512); scat(u, url, 512);
    } else scopy(u, url, 512);
    scopy(status, "Loading...", 96);
    wm_redraw();
    int st = 0;
    if (fetch_url_post_mp(u, mp, &st)) {
        layout();
        if (st == 200 || st == 0) set_status_loaded();
        else {
            scopy(status, "HTTP ", 96);
            int v = st, i = 0, o = slen(status); char rev[8];
            while (v) { rev[i++] = (char)('0' + v % 10); v /= 10; }
            if (!i) rev[i++] = '0';
            while (i) status[o++] = rev[--i];
            status[o] = 0;
        }
        serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
    } else {
        scopy((char *)page, "<h1>Load failed</h1><p>Could not fetch this page. Check the URL and the network (try ping in the kernel shell).</p>", PAGE_CAP);
        pagelen = slen(page);
        layout();
        scopy(status, "Error: fetch failed", 96);
    }
}
static void browser_load_post_mp(const char *url, void *mp) { js_lock(); browser_load_post_mp_inner(url, mp); js_unlock(); }
static void browser_submit_form(int fi) {
    if (fi < 0 || fi >= nforms) return;
    form_t *f = &forms[fi];
    char query[512]; u32 qn = 0;
    for (int i = 0; i < f->nfields; i++) {
        if (i) { if (qn < 500) query[qn++] = '&'; }
        qn += url_encode_form(query + qn, 500 - qn, f->fields[i].name);
        if (qn < 500) query[qn++] = '=';
        qn += url_encode_form(query + qn, 500 - qn, f->fields[i].value);
    }
    query[qn] = 0;
    char target[512];
    if (f->action[0]) resolve_url(cur_url, f->action, target, 512);
    else scopy(target, cur_url, 512);
    serial_text("[BROWSE] submit form="); serial_hex32((u32)fi);
    serial_text(f->method ? " POST " : " GET "); serial_text(target);
    serial_text(" body="); serial_text(query); serial_text("\r\n");
    if (f->method == 0) {
        /* GET: append ?query (or &query if the action already has one) */
        char *qm = target; while (*qm && *qm != '?') qm++;
        if (*qm) { if (slen(target) < 500) scat(target, "&", 512); }
        else { if (slen(target) < 500) scat(target, "?", 512); }
        if (slen(target) + slen(query) < 510) scat(target, query, 512);
        browser_navigate(target);
    } else {
        /* POST: push history like browser_navigate, then load via POST */
        if (hpos < hcount - 1) hcount = hpos + 1;
        if (hcount < 10) { scopy(hist[hcount], target, 256); hpos = hcount++; }
        else {
            for (int i = 0; i < 9; i++) scopy(hist[i], hist[i + 1], 256);
            scopy(hist[9], target, 256); hpos = 9;
        }
        /* o186: multipart when the form says so or any file field exists */
        bool mp_mode = f->enctype == 1;
        for (int i = 0; i < f->nfields; i++) if (f->fields[i].kind == 1) mp_mode = true;
        if (!mp_mode) { browser_load_post(target, query, qn); return; }
        void *mp = net_mp_new();
        if (!mp) { scopy(status, "Error: upload failed", 96); return; }
        for (int i = 0; i < f->nfields; i++) {
            if (f->fields[i].kind == 1) {
                if (!f->fields[i].path[0]) continue; /* empty file field: no part */
                if (!net_mp_add_file(mp, f->fields[i].name, f->fields[i].path)) {
                    serial_text("[BROWSE] upload: file not found "); serial_text(f->fields[i].path); serial_text("\r\n");
                    scopy(status, "Error: file not found", 96);
                    net_mp_free(mp);
                    return;
                }
            } else if (!net_mp_add_text(mp, f->fields[i].name, f->fields[i].value)) {
                scopy(status, "Error: upload failed", 96);
                net_mp_free(mp);
                return;
            }
        }
        browser_load_post_mp(target, mp); /* consumes mp */
    }
}
/* o186: enter file-path edit mode for a file field link. */
static void browser_edit_file(int fi, int fld) {
    if (fi < 0 || fi >= nforms || fld < 0 || fld >= forms[fi].nfields) return;
    editing = true; edit_fresh = true;
    edit_file_form = fi; edit_file_field = fld;
    scopy(editbuf, forms[fi].fields[fld].path, 256);
    serial_text("[BROWSE] edit file field form="); serial_hex32((u32)fi);
    serial_text(" field="); serial_hex32((u32)fld); serial_text("\r\n");
}
/* o187: file download UI (minimal placeholder; the download manager
 * list/pause/resume belongs to the shell segment). A download replaces
 * the current view with a small completion page; <a download> clicks
 * do not push history. Filenames are already sanitised to
 * [A-Za-z0-9._-] by the net layer, so they embed safely in HTML. */
static int dl_dec(char *out, u64 v) {
    char rb[24]; int ri = 0, li = 0;
    if (!v) { out[0] = '0'; out[1] = 0; return 1; }
    while (v) { rb[ri++] = (char)('0' + v % 10); v /= 10; }
    while (ri) out[li++] = rb[--ri];
    out[li] = 0; return li;
}
static void show_download_page(dl_result_t *dl, int st) {
    char html[512]; int o = 0;
    const char *h1 = "<html><body><h1>";
    while (*h1) html[o++] = *h1++;
    if (dl->active && !dl->failed) {
        const char *t = "Download complete</h1><p>Saved to ";
        while (*t) html[o++] = *t++;
        const char *p = dl->path;
        while (*p && o < 480) html[o++] = *p++;
        const char *t2 = "</p><p>";
        while (*t2) html[o++] = *t2++;
        o += dl_dec(html + o, dl->bytes);
        const char *t3 = " bytes</p></body></html>";
        while (*t3) html[o++] = *t3++;
        scopy(status, "Downloaded", 96);
    } else if (dl->active) {
        const char *t = "Download failed</h1><p>Could not save ";
        while (*t) html[o++] = *t++;
        const char *p = dl->filename;
        while (*p && o < 480) html[o++] = *p++;
        const char *t2 = "</p></body></html>";
        while (*t2) html[o++] = *t2++;
        scopy(status, "Error: download failed", 96);
    } else {
        const char *t = "Download failed</h1><p>The server did not return a file (HTTP ";
        while (*t) html[o++] = *t++;
        o += dl_dec(html + o, (u64)(st < 0 ? 0 : st));
        const char *t2 = ").</p></body></html>";
        while (*t2) html[o++] = *t2++;
        scopy(status, "Error: download failed", 96);
    }
    html[o] = 0;
    scopy((char *)page, html, PAGE_CAP);
    pagelen = slen(page);
    layout();
    serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
}
static void browser_download(const char *url, const char *suggested) {
    char u[512];
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://")) {
        scopy(u, "http://", 512); scat(u, url, 512);
    } else scopy(u, url, 512);
    scopy(cur_url, u, 512);
    scopy(status, "Downloading...", 96);
    wm_redraw();
    dl_result_t dl;
    dl.active = false; dl.failed = false; dl.forced = true;
    dl.filename[0] = 0; dl.path[0] = 0; dl.sha[0] = 0; dl.bytes = 0;
    int st = 0;
    bool ok = fetch_url(u, &st, &dl, suggested ? suggested : "");
    (void)ok;
    show_download_page(&dl, st);
}

void browser_click(int rx, int ry, int w, int h) {
    browser_ensure();
    if (ry >= 4 && ry < 28) {
        if (rx < 34) { browser_back(); return; }
        if (rx < 64) { browser_forward(); return; }
        if (rx < 94) { browser_load(cur_url); return; }
        if (rx >= 100) { editing = true; edit_fresh = true; edit_file_form = -1; edit_file_field = -1; scopy(editbuf, cur_url, 256); return; }
        return;
    }
    int ctop = 34;
    int cheight = h - 24 - 34 - 18;
    if (rx >= w - 30 && ry >= ctop && ry < h - 24) {
        if (ry < ctop + 24) {
            int acc = 0;
            while (scroll_lines > 0 && acc < cheight) { scroll_lines--; acc += lineh[scroll_lines]; }
        } else if (ry > h - 24 - 24) {
            int acc = 0;
            while (scroll_lines < nlines - 1 && acc < cheight) { acc += lineh[scroll_lines]; scroll_lines++; }
        }
        if (scroll_lines < 0) scroll_lines = 0;
        return;
    }
    if (ry >= ctop) {
        int acc = ctop;
        int li = scroll_lines;
        while (li < nlines) {
            if (ry < acc + lineh[li]) break;
            acc += lineh[li];
            li++;
        }
        if (li >= nlines || lineimg[li] >= 0) return;
        /* O41-3b: DOM click dispatch happens before link navigation.
           o170: hit-testing is box-rectangle first -- the page point
           is tested against element boxes, smallest area wins. The
           o157 line-span pick remains as the fallback for points no
           handler box covers (a click on a button's line but past
           its text, where the legacy behavior is calibrated), except
           that a fallback winner living inside a flex item or a
           table cell must agree with the click's x: on shared lines
           the line span alone cannot tell sibling items apart, so
           without the guard a click on item A could fire item B's
           handler. */
        {
            int px = rx - 12;
            int py = (int)line_y[li] + (ry - acc);
            int best = -1, bestarea = 1 << 30, bestz = -2147483647;
            bool boxpick = false;
            for (int ei = 0; ei < nels; ei++) {
                int bi2 = els[ei].box;
                if (bi2 < 0 || bi2 >= nboxes) continue;
                box_t *bb = &boxes[bi2];
                if (bb->w <= 0 || bb->h <= 0) continue;
                /* o171: hit-test the VISUAL box; fixed boxes test
                   against the viewport-relative y, others against
                   the page y derived from the clicked line */
                int pyy = (bb->pos == 3 && bb->deferred_ctx) ? (ry - 34) : py;
                if (px < bb->visx || px >= bb->visx + bb->w || pyy < bb->visy || pyy >= bb->visy + bb->h) continue;
                int area = bb->w * bb->h;
                /* o171: stacking wins first (higher zord), then the
                   o170 smallest-area / last-in-document rule */
                if (bb->zord > bestz || (bb->zord == bestz && area <= bestarea)) { bestz = bb->zord; bestarea = area; best = ei; boxpick = true; }
            }
            if (!(best >= 0 && (els[best].onclick[0] || jsdom_el_has_handler(best)))) {
                int lb = -1, lspan = 1 << 30;
                for (int ei = 0; ei < nels; ei++) {
                    if (els[ei].line1 < 0 || els[ei].line1 < els[ei].line0) continue;
                    if (li >= els[ei].line0 && li <= els[ei].line1) {
                        int span = els[ei].line1 - els[ei].line0;
                        if (span <= lspan) { lspan = span; lb = ei; }
                    }
                }
                if (lb >= 0 && lb != best) {
                    bool reject = false;
                    if (boxpick) {
                        int bi2 = els[lb].box;
                        while (bi2 >= 0) {
                            box_t *bb = &boxes[bi2];
                            int par = bb->parent;
                            if (bb->disp == 9 || (par >= 0 && boxes[par].disp == 3)) {
                                reject = (px < bb->visx || px >= bb->visx + bb->w);
                                break;
                            }
                            bi2 = par;
                        }
                    }
                    if (!reject) { best = lb; boxpick = false; }
                }
            }
            /* o157 diag: click line/element for native-click calibration */
            serial_text("[CLICK] rx="); serial_hex32((u32)rx);
            serial_text(" ry="); serial_hex32((u32)ry);
            serial_text(" li="); serial_hex32((u32)li);
            serial_text(" best="); serial_hex32((u32)best);
            if (best >= 0) { serial_text(" tag="); serial_text(els[best].tag); serial_text(" onclick="); serial_text(els[best].onclick[0] ? "Y" : "N"); }
            serial_text(boxpick ? " via=box" : " via=line");
            if (best >= 0 && els[best].box >= 0 && (boxes[els[best].box].zord != 0 || boxes[els[best].box].pos > 0)) {
                serial_text(" z="); serial_hex32((u32)boxes[els[best].box].zord);
            }
            serial_text("\r\n");
            if (best >= 0 && tag_eq(els[best].tag, "video")) {
                /* o193: click a video toggles pause/resume; on the
                   control bar only the button toggles (track clicks
                   swallow: seek is not supported). */
                for (int vi = 0; vi < VID_MAX; vi++) {
                    if (vids[vi].used && vids[vi].elidx == best) {
                        if (vids[vi].controls && li == vids[vi].ctl_line) {
                            int cpx = rx - 12;
                            if (cpx < 48) vid_set_paused(&vids[vi], !vids[vi].paused);
                            return;
                        }
                        vid_set_paused(&vids[vi], !vids[vi].paused);
                        return;
                    }
                }
            }
            if (best >= 0 && (els[best].onclick[0] || jsdom_el_has_handler(best))) {
                editing = false;
                if (jsdom_on_click(best)) return; /* preventDefault() called */
            }
            /* o171: a positioned overlay that wins the box phase
               swallows the click: the legacy link-segment scan below
               must not fire a link painted underneath it */
            if (boxpick && best >= 0) {
                int ob = els[best].box;
                if (ob >= 0 && boxes[ob].pos >= 2 && boxes[ob].deferred_ctx) return;
            }
        }
        int fspx = linefs[li];
        int len = linelen[li];
        int tw = line_text_px(lines[li], len, fspx, famx_line(li));
        int tx = 12 + linex[li];
        int cw = w - 40;
        if (linealign[li] == 1) tx = 12 + linex[li] + (cw - linex[li] - tw) / 2;
        else if (linealign[li] == 2) tx = 12 + linex[li] + (cw - linex[li] - tw);
        int col = px_to_bytecol(lines[li], len, rx - tx, fspx, famx_line(li));
        int line_link = -1; bool line_multi = false;
        for (int s = 0; s < nsegs; s++) {
            if (segs[s].line != li || segs[s].link < 0) continue;
            if (col >= segs[s].c0 && col < segs[s].c1) {
                editing = false; edit_file_form = -1; edit_file_field = -1;
                if (links[segs[s].link].ffield >= 0) { browser_edit_file(links[segs[s].link].form, links[segs[s].link].ffield); return; } /* o186 */
                if (links[segs[s].link].form >= 0) { browser_submit_form(links[segs[s].link].form); return; } /* o153 */
                if (links[segs[s].link].dl) { browser_download(links[segs[s].link].url, links[segs[s].link].dlname); return; } /* o187 */
                browser_navigate(links[segs[s].link].url);
                return;
            }
            if (line_link < 0) line_link = segs[s].link;
            else if (line_link != segs[s].link) line_multi = true;
        }
        if (line_link >= 0 && !line_multi) {
            editing = false; edit_file_form = -1; edit_file_field = -1;
            if (links[line_link].ffield >= 0) { browser_edit_file(links[line_link].form, links[line_link].ffield); return; } /* o186 */
            if (links[line_link].form >= 0) { browser_submit_form(links[line_link].form); return; } /* o153 */
            if (links[line_link].dl) { browser_download(links[line_link].url, links[line_link].dlname); return; } /* o187 */
            browser_navigate(links[line_link].url);
        }
    }
}
static char basc(u8 code, u8 mods) {
    bool sh = (mods & 0x22) != 0;
    if (code >= KEY_A && code <= KEY_Z) { char c = (char)('a' + (code - KEY_A)); return sh ? (char)(c - 32) : c; }
    if (code >= KEY_1 && code <= KEY_9) return sh ? "!@#$%^&*("[code - KEY_1] : (char)('1' + (code - KEY_1));
    if (code == KEY_0) return sh ? ')' : '0';
    if (code == KEY_SPACE) return ' ';
    if (code == KEY_MINUS) return sh ? '_' : '-';
    if (code == KEY_EQUAL) return sh ? '+' : '=';
    if (code == KEY_LBRACKET) return sh ? '{' : '[';
    if (code == KEY_RBRACKET) return sh ? '}' : ']';
    if (code == KEY_BACKSLASH) return sh ? '|' : '\\';
    if (code == KEY_SEMICOLON) return sh ? ':' : ';';
    if (code == KEY_APOSTROPHE) return sh ? '"' : '\'';
    if (code == KEY_GRAVE) return sh ? '~' : '`';
    if (code == KEY_COMMA) return sh ? '<' : ',';
    if (code == KEY_DOT) return sh ? '>' : '.';
    if (code == KEY_SLASH) return sh ? '?' : '/';
    return 0;
}
bool browser_key(u8 code, u8 mods) {
    if (editing) {
        if (edit_file_form >= 0) {
            if (code == KEY_ENTER) {
                scopy(forms[edit_file_form].fields[edit_file_field].path, editbuf, 256);
                editing = false; edit_file_form = -1; edit_file_field = -1;
                wm_redraw();
                return true;
            }
            if (code == KEY_ESC) { editing = false; edit_file_form = -1; edit_file_field = -1; return true; }
        }
        if (code == KEY_ENTER) { editing = false; browser_navigate(editbuf); return true; }
        if (code == KEY_ESC) { editing = false; return true; }
        if (code == KEY_BACKSPACE) {
            if (edit_fresh) { editbuf[0] = 0; edit_fresh = false; return true; }
            int n = slen(editbuf); if (n) editbuf[n - 1] = 0;
            return true;
        }
        char c = basc(code, mods);
        if (c) {
            if (edit_fresh) { editbuf[0] = 0; edit_fresh = false; }
            int n = slen(editbuf); if (n < 254) { editbuf[n] = c; editbuf[n + 1] = 0; }
        }
        return true;
    }
    if (code == KEY_PAGEDOWN) {
        int acc = 0;
        while (scroll_lines < nlines - 1 && acc < 400) { acc += lineh[scroll_lines]; scroll_lines++; }
        return true;
    }
    if (code == KEY_PAGEUP) {
        int acc = 0;
        while (scroll_lines > 0 && acc < 400) { scroll_lines--; acc += lineh[scroll_lines]; }
        return true;
    }
    if (code == KEY_DOWN) { if (scroll_lines < nlines - 1) scroll_lines++; return true; }
    if (code == KEY_UP) { if (scroll_lines > 0) scroll_lines--; return true; }
    return false;
}
bool browser_is_editing(void) { return editing; }
void browser_wheel(int dz) {
    scroll_lines += dz * 3;
    if (scroll_lines < 0) scroll_lines = 0;
    if (scroll_lines > nlines - 1) scroll_lines = nlines > 0 ? nlines - 1 : 0;
}
