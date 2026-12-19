/* store.c - the Alex OS App Store: a WM built-in app.
   Loads a plain-text catalog over HTTP (fallback: /CATALOG.TXT on
   disk) and installs the listed apps. Catalog line format:
     NAME|Title|Description|URL[|sha256][|Ed25519 sig][|key=value ...]
   The optional key=value fields are the Ubuntu-#11 detail set
   (borrow list item 11 / action A3): ver=, pub= (publisher),
   size= (bytes), caps= (declared permissions), shot= (screenshot
   URL - recorded for the detail view, never fetched in v1).
   Payloads come in two shapes, discriminated by the URL suffix:
   a bare ELF (streamed to /NAME.ELF, the original store shape) or
   an .apkg package (handed to pkg.c's installer, which registers
   the app from the package's own manifest). Installed apps run as
   detached ring-3 processes. */
#include "types.h"
#include "net.h"
#include "fs.h"
#include "process.h"
#include "sha256.h"
#include "appreg.h"   /* N8: registry write point */
#include "pkg.h"      /* N9-supplement: .apkg install path */
#include "ed25519.h"
#include "pubkey.h"
#include "serial.h"

extern void console_text(u64, u64, const char *, u32);
extern void console_fill_rect(u64, u64, u64, u64, u32);

#define FG     0xffffff
#define TXTC   0x00d8e2ea
#define DIMC   0x009fb6c2
#define PANEL  0x001f2d3d
#define ACCENT 0x0000c8c8
#define GOLD   0x00c8a028
#define ERRC   0x00f08080

static void txt(int x, int y, const char *s, u32 c) { console_text((u64)x, (u64)y, s, c); }
static void rect(int x, int y, int w, int h, u32 c) { console_fill_rect((u64)x, (u64)y, (u64)w, (u64)h, c); }
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }

#define MAXAPP 24   /* s91: app line has 20 entries */
static struct { char name[20]; char title[44]; char desc[88]; char url[200]; char sha[65]; char sig[129];
                char ver[16]; char pub[32]; char caps[48]; char shot[160]; u32 size; } apps[MAXAPP];
static int app_count;
static char catalog_url[200] = "http://192.168.101.18:8123/catalog.txt";
static bool url_resolved;
/* N9: the catalog source is configurable without recompiling. A
 * /STORE.CFG file on the data volume whose content is a plain
 * http:// URL overrides the compiled-in default. N9-supplement:
 * the compiled-in default is now the deployment choice the user
 * made on 2026-11-22 - the spare host alexos-host on the home LAN
 * (provisional, changeable). The old QEMU dev address
 * (10.0.2.2:8123) remains reachable in tests via /STORE.CFG.
 * Resolved once per boot; the resolved source is printed either
 * way so a boot log always shows which catalog will be used. */
static void store_resolve_url(void) {
    if (url_resolved) return;
    url_resolved = true;
    static char ub[256]; u64 got = 0;
    if (!fs_read_file("/STORE.CFG", ub, sizeof(ub) - 1, &got) || !got) {
        serial_text("[STORE] catalog url (default): "); serial_text(catalog_url); serial_text("\r\n");
        return;
    }
    ub[got] = 0;
    int n = slen(ub);
    while (n > 0 && (ub[n - 1] == '\n' || ub[n - 1] == '\r' || ub[n - 1] == ' ' || ub[n - 1] == '\t')) ub[--n] = 0;
    int st = 0; while (ub[st] == ' ' || ub[st] == '\t') st++;
    if (n - st < 8 || n - st >= (int)sizeof(catalog_url)) {
        serial_text("[STORE] catalog url (default): "); serial_text(catalog_url); serial_text("\r\n");
        return;
    }
    const char *pfx = "http://";
    for (int i = 0; i < 7; i++) if (ub[st + i] != pfx[i]) {   /* fetcher is HTTP-only */
        serial_text("[STORE] catalog url (default): "); serial_text(catalog_url); serial_text("\r\n");
        return;
    }
    scopy(catalog_url, ub + st, (int)sizeof(catalog_url));
    serial_text("[STORE] catalog url from /STORE.CFG: "); serial_text(catalog_url); serial_text("\r\n");
}
static char status[96] = "Catalog not loaded yet";
static bool loaded;
static char catbuf[32768];   /* s91: 20 signed lines exceed 8 KiB */
static int scroll_off;   /* s91: first visible catalog row */

static void app_path(const char *name, char *out) {
    int n = 0; out[n++] = '/';
    for (int i = 0; name[i] && n < 30; i++) out[n++] = name[i];
    const char *e = ".ELF";
    while (*e) out[n++] = *e++;
    out[n] = 0;
}
static bool app_installed(const char *name) {
    char p[40]; app_path(name, p);
    bool dir; u32 size;
    if (fs_path_info(p, &dir, &size) && !dir) return true;
    /* .apkg-installed apps live under /APPS/<name>/, not /NAME.ELF:
     * the registry is their installed-state authority. */
    return appreg_find(name) != 0;
}

static void parse_catalog(char *t) {
    app_count = 0;
    char *p = t;
    while (*p && app_count < MAXAPP) {
        char *eol = p; while (*eol && *eol != '\n') eol++;
        char save = *eol; *eol = 0;
        if (p[0] && p[0] != '#') {
            char *f[12]; int nf = 0;
            f[nf++] = p;
            for (char *q = p; *q && nf < 12; q++) if (*q == '|') { *q = 0; f[nf++] = q + 1; }
            if (nf >= 4) {
                scopy(apps[app_count].name, f[0], 20);
                scopy(apps[app_count].title, f[1], 44);
                scopy(apps[app_count].desc, f[2], 88);
                int un = slen(f[3]); while (un > 0 && (f[3][un - 1] == '\r' || f[3][un - 1] == ' ')) f[3][--un] = 0;
                scopy(apps[app_count].url, f[3], 200);
                apps[app_count].sha[0] = 0;
                apps[app_count].sig[0] = 0;
                apps[app_count].ver[0] = 0;
                apps[app_count].pub[0] = 0;
                apps[app_count].caps[0] = 0;
                apps[app_count].shot[0] = 0;
                apps[app_count].size = 0;
                for (int fi = 4; fi < nf; fi++) {
                    /* Optional fields, order-independent: a field with
                     * '=' is a key=value detail field (Ubuntu #11 set);
                     * a bare hex field is the SHA-256 (64) or the
                     * Ed25519 signature (128), told apart by length. */
                    char *sf = f[fi];
                    int sn = slen(sf); while (sn > 0 && (sf[sn - 1] == '\r' || sf[sn - 1] == ' ')) sf[--sn] = 0;
                    char *eq = 0;
                    for (int i = 0; i < sn; i++) if (sf[i] == '=') { eq = sf + i; break; }
                    if (eq) {
                        *eq = 0;
                        const char *val = eq + 1;
                        if (sf[0] == 'v' && sf[1] == 'e' && sf[2] == 'r' && !sf[3]) scopy(apps[app_count].ver, val, 16);
                        else if (sf[0] == 'p' && sf[1] == 'u' && sf[2] == 'b' && !sf[3]) scopy(apps[app_count].pub, val, 32);
                        else if (sf[0] == 'c' && sf[1] == 'a' && sf[2] == 'p' && sf[3] == 's' && !sf[4]) scopy(apps[app_count].caps, val, 48);
                        else if (sf[0] == 's' && sf[1] == 'h' && sf[2] == 'o' && sf[3] == 't' && !sf[4]) scopy(apps[app_count].shot, val, 160);
                        else if (sf[0] == 's' && sf[1] == 'i' && sf[2] == 'z' && sf[3] == 'e' && !sf[4]) {
                            u32 v = 0; bool okd = val[0] != 0;
                            for (const char *q = val; *q; q++) { if (*q < '0' || *q > '9') { okd = false; break; } v = v * 10 + (u32)(*q - '0'); }
                            if (okd) apps[app_count].size = v;
                        }
                        continue;
                    }
                    if (sn != 64 && sn != 128) continue;
                    bool okh = true;
                    char tmp[129];
                    for (int i = 0; i < sn; i++) {
                        char ch = sf[i];
                        if (ch >= 'A' && ch <= 'F') ch += 32;
                        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) okh = false;
                        tmp[i] = ch;
                    }
                    if (!okh) continue;
                    tmp[sn] = 0;
                    if (sn == 64) scopy(apps[app_count].sha, tmp, 65);
                    else scopy(apps[app_count].sig, tmp, 129);
                }
                /* observability: one serial line per app carrying the
                 * #11 detail fields exactly as parsed */
                serial_text("[STORE] meta "); serial_text(apps[app_count].name);
                serial_text(" ver="); serial_text(apps[app_count].ver[0] ? apps[app_count].ver : "-");
                serial_text(" pub="); serial_text(apps[app_count].pub[0] ? apps[app_count].pub : "-");
                serial_text(" size="); serial_hex32(apps[app_count].size);
                serial_text(" caps="); serial_text(apps[app_count].caps[0] ? apps[app_count].caps : "-");
                serial_text(" shot="); serial_text(apps[app_count].shot[0] ? "yes" : "no");
                serial_text("\r\n");
                app_count++;
            }
        }
        if (!save) break;
        p = eol + 1;
    }
}

static void store_load_catalog(void) {
    store_resolve_url();
    long n = net_http_get(catalog_url, catbuf, sizeof(catbuf) - 1);
    if (n > 0) {
        catbuf[n] = 0;
        parse_catalog(catbuf);
        char b[64]; int m = 0; const char *s = "Catalog loaded: ";
        while (*s) b[m++] = *s++;
        if (app_count >= 10) b[m++] = (char)('0' + app_count / 10);
        b[m++] = (char)('0' + app_count % 10); b[m] = 0;
        scopy(status, b, 96);
        serial_text("[STORE] catalog apps="); serial_hex32((u32)app_count); serial_text("\r\n");
    } else {
        u64 got = 0;
        if (fs_read_file("/CATALOG.TXT", catbuf, sizeof(catbuf) - 1, &got) && got) {
            catbuf[got] = 0;
            parse_catalog(catbuf);
            scopy(status, "Catalog loaded from /CATALOG.TXT", 96);
            serial_text("[STORE] catalog (disk) apps="); serial_hex32((u32)app_count); serial_text("\r\n");
        } else {
            scopy(status, "Error: cannot load catalog (network down?)", 96);
            app_count = 0;
        }
    }
    loaded = true;
}

/* Streaming install (O14): the package lands on disk chunk by chunk
   via net_http_get_cb + fs_write_range, hashed as it arrives. The old
   16 KB ceiling is gone; the cap is now the vfs single-file limit.
   A catalog SHA-256 that does not match refuses the install and the
   partial file is removed. */
#define PKG_MAX 16777216u   /* 16 MiB sanity cap; the stream itself is media-bound (O15) */
typedef struct {
    char path[40];
    u64 off;
    sha256_ctx h;
    int err;            /* 0 ok, 1 not ELF, 2 write failed, 3 too big */
    u8 head[4]; u32 headn;
} inst_ctx_t;

static bool inst_sink(void *v, const u8 *data, u32 n) {
    inst_ctx_t *c = (inst_ctx_t *)v;
    if (c->err) return false;
    if (c->headn < 4) {
        u32 take = 4 - c->headn; if (take > n) take = n;
        for (u32 i = 0; i < take; i++) c->head[c->headn++] = data[i];
        if (c->headn == 4 && !(c->head[0] == 0x7F && c->head[1] == 'E' && c->head[2] == 'L' && c->head[3] == 'F')) { c->err = 1; return false; }
    }
    if (c->off + n > PKG_MAX) { c->err = 3; return false; }
    sha256_update(&c->h, data, n);
    if (!fs_write_range(c->path, c->off, data, n)) { c->err = 2; return false; }
    c->off += n;
    return true;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
/* Exported (N9-supplement): the one publisher-key resolution for
 * both install channels - the store here and pkg.c - so signature
 * policy can never drift between them. */
void store_pubkey(u8 out[32]) {
    /* /PUBKEY.HEX (64 hex chars) on the root fs overrides the
       compiled-in publisher key: provisioning + rotation (O17). */
    char hex[96]; u64 got = 0;
    if (fs_read_file("/PUBKEY.HEX", hex, sizeof(hex) - 1, &got) && got >= 64) {
        bool ok = true;
        for (int i = 0; i < 32; i++) {
            int hi = hexval(hex[2 * i]), lo = hexval(hex[2 * i + 1]);
            if (hi < 0 || lo < 0) { ok = false; break; }
            out[i] = (u8)(hi * 16 + lo);
        }
        if (ok) return;
    }
    for (int i = 0; i < 32; i++) out[i] = STORE_PUBKEY[i];
}
static bool sig_verify_file(const char *path, u64 total, const u8 pk[32], const u8 sig[64]) {
    ed25519_vctx v;
    ed25519_vbegin(&v, pk, sig);
    static u8 buf[4096];   /* static: a 4 KB stack frame trips __chkstk */
    u64 off = 0;
    while (off < total) {
        u64 want = total - off; if (want > sizeof(buf)) want = sizeof(buf);
        u64 got = 0;
        if (!fs_read_range(path, off, buf, want, &got) || !got) return false;
        ed25519_vupdate(&v, buf, got);
        off += got;
    }
    return ed25519_vend(&v, pk, sig);
}

/* Exported (N9-supplement): verify an Ed25519 signature over an
 * in-memory buffer against the resolved publisher key. pkg.c uses
 * this for .apkg packages, which are staged whole in memory; the
 * store's own bare-ELF path keeps the streaming file variant. */
bool store_verify_bytes(const u8 *data, u64 len, const u8 sig[64]) {
    u8 pk[32];
    store_pubkey(pk);
    ed25519_vctx v;
    ed25519_vbegin(&v, pk, sig);
    ed25519_vupdate(&v, data, len);
    return ed25519_vend(&v, pk, sig);
}

/* Payload shape discriminator (documented in alexos-api-1.0.md §8):
 * a catalog URL whose path ends in ".apkg" (any case) is a package
 * for the pkg installer; anything else is a bare ELF for the
 * streaming installer below. */
static bool url_is_apkg(const char *url) {
    int n = slen(url);
    if (n < 5) return false;
    const char *s = url + n - 5;
    const char *want = ".apkg";
    for (int i = 0; i < 5; i++) {
        char ch = s[i];
        if (ch >= 'A' && ch <= 'Z') ch += 32;
        if (ch != want[i]) return false;
    }
    return true;
}

static void store_install(int idx) {
    if (url_is_apkg(apps[idx].url)) {
        /* .apkg payload: the pkg installer downloads, verifies
         * (sha256 when the catalog carries one, Ed25519 under the
         * unified policy) and installs it; registration comes from
         * the package's own manifest via the pkg rescan - the
         * store must NOT author one here. */
        char nm[32];
        const char *err = pkg_install_url(apps[idx].url,
                                          apps[idx].sha[0] ? apps[idx].sha : 0,
                                          apps[idx].sig[0] ? apps[idx].sig : 0,
                                          nm, sizeof(nm));
        if (err) {
            char b[128]; int m = 0; const char *s = "Error: ";
            while (*s) b[m++] = *s++;
            for (int i = 0; err[i] && m < 120; i++) b[m++] = err[i];
            b[m] = 0;
            scopy(status, b, 96);
            serial_text("[STORE] rejected "); serial_text(apps[idx].name);
            serial_text(" apkg: "); serial_text(err); serial_text("\r\n");
            return;
        }
        char b[96]; int m = 0; const char *s = "Installed ";
        while (*s) b[m++] = *s++;
        for (int i = 0; nm[i]; i++) b[m++] = nm[i];
        s = " (package)"; while (*s) b[m++] = *s++;
        b[m] = 0;
        scopy(status, b, 96);
        serial_text("[STORE] installed "); serial_text(apps[idx].name);
        serial_text(" apkg pkg="); serial_text(nm); serial_text("\r\n");
        { extern void wm_notify(const char *);
          char nb[64]; u32 m2 = 0;
          const char *pfx = "Installed 已安装: ";
          while (*pfx) nb[m2++] = *pfx++;
          for (int k = 0; nm[k] && m2 < 60; k++) nb[m2++] = nm[k];
          nb[m2] = 0;
          wm_notify(nb); }
        return;
    }
    char p[40]; app_path(apps[idx].name, p);
    if (app_installed(apps[idx].name)) fs_unlink(p);   /* reinstall: no stale tail */
    if (!fs_create_file(p, "", 0)) { scopy(status, "Error: cannot create file on disk", 96); return; }
    inst_ctx_t c;
    for (int i = 0; p[i]; i++) c.path[i] = p[i];
    c.path[slen(p)] = 0;
    c.off = 0; c.err = 0; c.headn = 0;
    sha256_init(&c.h);
    long n = net_http_get_cb(apps[idx].url, inst_sink, &c);
    if (n <= 0 || c.err) {
        fs_unlink(p);
        if (c.err == 1) scopy(status, "Error: download is not an ELF program", 96);
        else if (c.err == 3) scopy(status, "Error: package exceeds the 256 KB limit", 96);
        else if (c.err == 2) scopy(status, "Error: cannot write to disk", 96);
        else scopy(status, "Error: download failed", 96);
        return;
    }
    u8 dig[32]; char hex[65];
    sha256_final(&c.h, dig);
    sha256_hex(dig, hex);
    bool has = apps[idx].sha[0] != 0;
    if (has) {
        bool eq = true;
        for (int i = 0; i < 64; i++) if (hex[i] != apps[idx].sha[i]) eq = false;
        if (!eq) {
            fs_unlink(p);
            scopy(status, "Error: SHA-256 mismatch - install refused", 96);
            serial_text("[STORE] rejected "); serial_text(apps[idx].name);
            serial_text(" sha256 mismatch\r\n");
            return;
        }
    }
    bool hassig = apps[idx].sig[0] != 0;
    if (hassig) {
        u8 pk[32], sigb[64];
        store_pubkey(pk);
        for (int i = 0; i < 64; i++) sigb[i] = (u8)(hexval(apps[idx].sig[2 * i]) * 16 + hexval(apps[idx].sig[2 * i + 1]));
        if (!sig_verify_file(p, (u64)n, pk, sigb)) {
            fs_unlink(p);
            scopy(status, "Error: bad signature - install refused", 96);
            serial_text("[STORE] rejected "); serial_text(apps[idx].name);
            serial_text(" bad signature\r\n");
            return;
        }
    }
    if (!hassig) {   /* O24: signature policy from /SYS.CFG (owned by the desktop) */
        extern bool wm_sig_required(void);
        if (wm_sig_required()) {
            fs_unlink(p);
            scopy(status, "Error: unsigned app refused by signature policy", 96);
            serial_text("[STORE] refused unsigned "); serial_text(apps[idx].name);
            serial_text("\r\n");
            return;
        }
    }
    char b[96]; int m = 0; const char *s = "Installed ";
    while (*s) b[m++] = *s++;
    for (int i = 0; apps[idx].name[i]; i++) b[m++] = apps[idx].name[i];
    s = " ("; while (*s) b[m++] = *s++;
    char t[12]; int tn = 0; long v = n;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    while (tn) b[m++] = t[--tn];
    s = hassig ? " bytes, signature ok)" : (has ? " bytes, SHA-256 ok)" : " bytes, no checksum)");
    while (*s) b[m++] = *s++;
    b[m] = 0;
    scopy(status, b, 96);
    serial_text("[STORE] installed "); serial_text(apps[idx].name);
    serial_text(" bytes="); serial_hex32((u32)n);
    serial_text(has ? " sha256=ok" : " sha256=none");
    serial_text(hassig ? " sig=ok" : " sig=none");
    serial_text("\r\n");
    appreg_store_register(apps[idx].name, apps[idx].title);   /* N8: author the manifest + rescan */
    { extern void wm_notify(const char *);
      char nb[64]; u32 m = 0;
      const char *pfx = "Installed 已安装: ";
      while (*pfx) nb[m++] = *pfx++;
      const char *nm = apps[idx].name;
      while (*nm && m < 60) nb[m++] = *nm++;
      nb[m] = 0;
      wm_notify(nb); }
}

static void store_run(int idx) {
    char p[40]; app_path(apps[idx].name, p);
    bool dir; u32 size;
    const appreg_entry_t *e = appreg_find(apps[idx].name);
    if (!(fs_path_info(p, &dir, &size) && !dir)) {
        /* .apkg-installed app: run the registry entry path */
        if (!e) { scopy(status, "Error: app not installed", 96); return; }
        scopy(p, e->entry, sizeof(p));
    }
    /* L1: an lx-loader app launches on the Linux path, not the
     * native detached spawn. */
    int tid = (e && e->loader[0] == 'l' && e->loader[1] == 'x' && !e->loader[2])
        ? process_spawn_linux_path(e->entry, e->entry)
        : process_spawn_detached_path(p, apps[idx].name, p);
    if (tid < 0) { scopy(status, "Error: cannot start app (too many processes?)", 96); return; }
    char b[96]; int m = 0; const char *s = "Started ";
    while (*s) b[m++] = *s++;
    for (int i = 0; apps[idx].name[i]; i++) b[m++] = apps[idx].name[i];
    b[m] = 0;
    scopy(status, b, 96);
    serial_text("[STORE] run "); serial_text(apps[idx].name); serial_text(" tid="); serial_hex32((u32)tid); serial_text("\r\n");
}

/* ---------------- WM interface ---------------- */
void store_render(int x, int y, int w, int h) {
    if (!loaded) store_load_catalog();
    int by = y + 24;
    char b[128]; int m = 0; const char *s = "Catalog: ";
    while (*s) b[m++] = *s++;
    for (int i = 0; catalog_url[i] && m < 110; i++) b[m++] = catalog_url[i];
    b[m] = 0;
    txt(x + 14, by + 8, b, DIMC);
    rect(x + w - 116, by + 4, 100, 22, PANEL);
    txt(x + w - 92, by + 7, "Refresh", FG);
    txt(x + 14, by + 32, status, app_count ? DIMC : ERRC);
    int ry = by + 58;
    if (scroll_off > app_count - 1) scroll_off = app_count > 0 ? app_count - 1 : 0;
    if (scroll_off < 0) scroll_off = 0;
    for (int i = scroll_off; i < app_count; i++) {
        if (ry + 52 > y + h - 8) break;
        txt(x + 14, ry + 2, apps[i].title, FG);
        txt(x + 14, ry + 18, apps[i].desc, DIMC);
        if (apps[i].ver[0] || apps[i].pub[0] || apps[i].size || apps[i].caps[0]) {
            /* #11 detail line: version · publisher · size · caps */
            char mb[128]; int m = 0;
            if (apps[i].ver[0]) { mb[m++] = 'v'; for (int k = 0; apps[i].ver[k] && m < 110; k++) mb[m++] = apps[i].ver[k]; }
            if (apps[i].pub[0]) { if (m) { mb[m++] = ' '; mb[m++] = '|'; mb[m++] = ' '; } for (int k = 0; apps[i].pub[k] && m < 110; k++) mb[m++] = apps[i].pub[k]; }
            if (apps[i].size) {
                if (m) { mb[m++] = ' '; mb[m++] = '|'; mb[m++] = ' '; }
                char t[12]; int tn = 0; u32 v = (apps[i].size + 1023) / 1024;
                if (!v) t[tn++] = '0';
                while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
                while (tn) mb[m++] = t[--tn];
                mb[m++] = ' '; mb[m++] = 'K'; mb[m++] = 'B';
            }
            if (apps[i].caps[0]) { if (m) { mb[m++] = ' '; mb[m++] = '|'; mb[m++] = ' '; } for (int k = 0; apps[i].caps[k] && m < 120; k++) mb[m++] = apps[i].caps[k]; }
            mb[m] = 0;
            txt(x + 14, ry + 34, mb, DIMC);
        }
        bool inst = app_installed(apps[i].name);
        rect(x + w - 116, ry + 8, 100, 28, inst ? ACCENT : PANEL);
        txt(x + w - 88, ry + 14, inst ? "Run" : "Install", FG);
        ry += 52;
    }
    if (!app_count && loaded) txt(x + 14, ry + 4, "(catalog is empty)", DIMC);
}

void store_click(int rx, int ry, int w, int h) {
    (void)h;
    if (!loaded) { store_load_catalog(); return; }
    if (ry >= 4 && ry < 28 && rx >= w - 116) { store_load_catalog(); return; }
    int row_y = 58;
    for (int i = scroll_off; i < app_count; i++) {
        if (ry >= row_y + 8 && ry < row_y + 36 && rx >= w - 116) {
            if (app_installed(apps[i].name)) store_run(i);
            else store_install(i);
            return;
        }
        row_y += 52;
    }
}
bool store_key(u8 code, u8 mods) {
    (void)mods;
    /* keycode.h: KC_UP/KC_DOWN scroll the catalog (s91) */
    if (code == 69) { if (scroll_off > 0) scroll_off--; return true; }
    if (code == 68) { if (scroll_off < app_count - 1) scroll_off++; return true; }
    return false;
}
void store_wheel(int dz) {
    scroll_off -= dz;
    if (scroll_off < 0) scroll_off = 0;
    if (scroll_off > app_count - 1) scroll_off = app_count > 0 ? app_count - 1 : 0;
}
