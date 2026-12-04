/* store.c - the Alex OS App Store: a WM built-in app.
   Loads a plain-text catalog (NAME|Title|Description|URL per line)
   over HTTP (fallback: /CATALOG.TXT on disk), installs apps by
   downloading their ELF and writing it to /NAME.ELF, and runs
   installed apps as detached ring-3 processes. */
#include "types.h"
#include "net.h"
#include "fs.h"
#include "process.h"
#include "sha256.h"
#include "ed25519.h"
#include "pubkey.h"
#include "serial.h"

extern void console_text(u64, u64, const char *, u32);
extern void console_fill_rect(u64, u64, u64, u64, u32);

#define FG     0xffffff
#define TXTC   0x00d8e2ea
#define DIMC   0x009fb6c2
#define PANEL  0x0018242e
#define ACCENT 0x0000c8c8
#define GOLD   0x00c8a028
#define ERRC   0x00f08080

static void txt(int x, int y, const char *s, u32 c) { console_text((u64)x, (u64)y, s, c); }
static void rect(int x, int y, int w, int h, u32 c) { console_fill_rect((u64)x, (u64)y, (u64)w, (u64)h, c); }
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }

#define MAXAPP 12
static struct { char name[20]; char title[44]; char desc[88]; char url[200]; char sha[65]; char sig[129]; } apps[MAXAPP];
static int app_count;
static char catalog_url[200] = "http://10.0.2.2:8123/catalog.txt";
static char status[96] = "Catalog not loaded yet";
static bool loaded;
static char catbuf[8192];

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
    return fs_path_info(p, &dir, &size) && !dir;
}

static void parse_catalog(char *t) {
    app_count = 0;
    char *p = t;
    while (*p && app_count < MAXAPP) {
        char *eol = p; while (*eol && *eol != '\n') eol++;
        char save = *eol; *eol = 0;
        if (p[0] && p[0] != '#') {
            char *f[6]; int nf = 0;
            f[nf++] = p;
            for (char *q = p; *q && nf < 6; q++) if (*q == '|') { *q = 0; f[nf++] = q + 1; }
            if (nf >= 4) {
                scopy(apps[app_count].name, f[0], 20);
                scopy(apps[app_count].title, f[1], 44);
                scopy(apps[app_count].desc, f[2], 88);
                int un = slen(f[3]); while (un > 0 && (f[3][un - 1] == '\r' || f[3][un - 1] == ' ')) f[3][--un] = 0;
                scopy(apps[app_count].url, f[3], 200);
                apps[app_count].sha[0] = 0;
                apps[app_count].sig[0] = 0;
                for (int fi = 4; fi < nf; fi++) {   /* optional fields by length: 64 hex = SHA-256, 128 hex = Ed25519 sig */
                    char *sf = f[fi];
                    int sn = slen(sf); while (sn > 0 && (sf[sn - 1] == '\r' || sf[sn - 1] == ' ')) sf[--sn] = 0;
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
                app_count++;
            }
        }
        if (!save) break;
        p = eol + 1;
    }
}

static void store_load_catalog(void) {
    long n = net_http_get(catalog_url, catbuf, sizeof(catbuf) - 1);
    if (n > 0) {
        catbuf[n] = 0;
        parse_catalog(catbuf);
        char b[64]; int m = 0; const char *s = "Catalog loaded: ";
        while (*s) b[m++] = *s++;
        b[m++] = (char)('0' + app_count); b[m] = 0;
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
static void store_pubkey(u8 out[32]) {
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

static void store_install(int idx) {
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
    int tid = process_spawn_detached_path(p, apps[idx].name, p);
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
    for (int i = 0; i < app_count; i++) {
        if (ry + 52 > y + h - 8) break;
        txt(x + 14, ry + 2, apps[i].title, FG);
        txt(x + 14, ry + 20, apps[i].desc, DIMC);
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
    for (int i = 0; i < app_count; i++) {
        if (ry >= row_y + 8 && ry < row_y + 36 && rx >= w - 116) {
            if (app_installed(apps[i].name)) store_run(i);
            else store_install(i);
            return;
        }
        row_y += 52;
    }
}
bool store_key(u8 code, u8 mods) { (void)code; (void)mods; return false; }
