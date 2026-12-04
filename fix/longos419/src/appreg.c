/* appreg.c - developer platform v1, N8: application registry.
 *
 * Manifest format (MANIFEST.TXT in /APPS/<name>/, key=value lines,
 * '#' starts a comment, blank lines ignored, CRLF tolerated):
 *   name=rega            required, [A-Za-z0-9-_]{1,23}, must equal
 *                        the directory name (case-insensitive)
 *   title=Reg A          display name (default: name)
 *   entry=REGA.ELF       required; relative to the app directory,
 *                        or an absolute path; must exist at scan time
 *   icon=A               1-2 char desktop glyph (default: title[0])
 *   version=1.2          free-form, display only
 *   category=demo        free-form, display only
 *   loader=native        "native" (default) or "lx" (L1: Linux-
 *                        personality binary); launchers dispatch on
 *                        it, any other value is rejected loudly
 *   caps=filesystem      declared capabilities, display only - v1
 *                        does no permission enforcement (API doc)
 * Unknown keys are ignored with a serial note, so N9 can extend the
 * format (icon files, signatures) without breaking v1 readers.
 *
 * Every scan decision is serial-logged: [APPREG] registered /
 * dropped / reject <dir>: <reason> / skip <dir>: no manifest, so a
 * bad registration is always loud and never harms the system - the
 * entry is simply absent.
 */
#include "appreg.h"
#include "fs.h"
#include "vfs.h"
#include "serial.h"

static u32 s_len(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static bool s_eq(const char *a, const char *b) { u32 i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static char lo(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool s_eqi(const char *a, const char *b) { u32 i = 0; while (a[i] && lo(a[i]) == lo(b[i])) i++; return lo(a[i]) == lo(b[i]); }
static void s_copy(char *d, const char *s, u32 cap) { u32 i = 0; while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; } d[i] = 0; }
static void s_cat(char *d, u32 cap, const char *s) { u32 n = s_len(d); u32 i = 0; while (s[i] && n + 1 < cap) d[n++] = s[i++]; d[n] = 0; }

static appreg_entry_t reg[APPREG_MAX];
static int reg_n;
static bool reg_loaded;

static const appreg_entry_t builtins[APPREG_NBUILTIN] = {
    /* name        title         entry            dir  icon  ver    category  loader    caps wmkey      builtin */
    { "terminal",  "Terminal",   "wm:term",       "",  ">_", "",   "system", "native", "",  "term",     true },
    { "usershell", "User Shell", "wm:usershell",  "",  "sh", "",   "system", "native", "",  "",         true },
    { "files",     "Files",      "wm:files",      "",  "",   "",   "system", "native", "",  "files",    true },
    { "system",    "System",     "wm:system",     "",  "i",  "",   "system", "native", "",  "system",   true },
    { "browser",   "Browser",    "wm:browser",    "",  "W",  "",   "system", "native", "",  "browser",  true },
    { "store",     "Store",      "wm:store",      "",  "S",  "",   "system", "native", "",  "store",    true },
    { "settings",  "Settings",   "wm:settings",   "",  "",   "",   "system", "native", "",  "settings", true },
};

static void log2(const char *a, const char *b) { serial_text("[APPREG] "); serial_text(a); if (b) serial_text(b); serial_text("\r\n"); }
static void log3(const char *a, const char *b, const char *c) {
    serial_text("[APPREG] "); serial_text(a); if (b) serial_text(b); if (c) serial_text(c); serial_text("\r\n");
}

static bool name_ok(const char *s) {
    u32 n = s_len(s); if (!n || n > 23) return false;
    for (u32 i = 0; i < n; i++) { char c = s[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false; }
    return true;
}

/* ---- manifest parsing ---- */
struct kv { char name[24], title[44], entry[128], icon[4], version[16], category[20], loader[8], caps[64]; };

static void kv_set(char *dst, u32 cap, const char *v, u32 vn) {
    u32 i = 0; while (i < vn && i + 1 < cap) { dst[i] = v[i]; i++; } dst[i] = 0;
}
/* Parse manifest text into kv. Returns false + reason on hard
 * syntax errors (a non-comment line without '='). */
static bool parse_manifest(const char *text, struct kv *out, const char **why) {
    for (u32 i = 0; i < sizeof(*out); i++) ((char *)out)[i] = 0;
    const char *p = text;
    while (*p) {
        const char *eol = p; while (*eol && *eol != '\n') eol++;
        u32 ll = (u32)(eol - p);
        while (ll && (p[ll - 1] == '\r' || p[ll - 1] == ' ' || p[ll - 1] == '\t')) ll--;
        u32 lead = 0; while (lead < ll && (p[lead] == ' ' || p[lead] == '\t')) lead++;
        if (ll > lead && p[lead] != '#') {
            const char *eq = 0; for (u32 i = lead; i < ll; i++) if (p[i] == '=') { eq = p + i; break; }
            if (!eq) { *why = "line without '='"; return false; }
            u32 kl = (u32)(eq - (p + lead)); while (kl && (p[lead + kl - 1] == ' ' || p[lead + kl - 1] == '\t')) kl--;
            const char *v = eq + 1; while (v < p + ll && (*v == ' ' || *v == '\t')) v++;
            u32 vn = (u32)((p + ll) - v);
            char key[16]; if (kl >= sizeof(key)) { *why = "key too long"; return false; }
            for (u32 i = 0; i < kl; i++) key[i] = p[lead + i]; key[kl] = 0;
            if (s_eq(key, "name")) kv_set(out->name, sizeof(out->name), v, vn);
            else if (s_eq(key, "title")) kv_set(out->title, sizeof(out->title), v, vn);
            else if (s_eq(key, "entry")) kv_set(out->entry, sizeof(out->entry), v, vn);
            else if (s_eq(key, "icon")) kv_set(out->icon, sizeof(out->icon), v, vn);
            else if (s_eq(key, "version")) kv_set(out->version, sizeof(out->version), v, vn);
            else if (s_eq(key, "category")) kv_set(out->category, sizeof(out->category), v, vn);
            else if (s_eq(key, "loader")) kv_set(out->loader, sizeof(out->loader), v, vn);
            else if (s_eq(key, "caps")) kv_set(out->caps, sizeof(out->caps), v, vn);
            else log3("note unknown key ", key, " (ignored)");
        }
        p = (*eol == '\n') ? eol + 1 : eol;
    }
    return true;
}

/* Validate kv + resolve against its directory; on success fill e. */
static bool kv_to_entry(const char *dirname, const struct kv *kv, appreg_entry_t *e, const char **why) {
    if (!kv->name[0]) { *why = "missing name"; return false; }
    if (!name_ok(kv->name)) { *why = "bad name"; return false; }
    if (!s_eqi(kv->name, dirname)) { *why = "name != directory"; return false; }
    if (!kv->entry[0]) { *why = "missing entry"; return false; }
    if (kv->loader[0] && !s_eq(kv->loader, "native") && !s_eq(kv->loader, "lx")) {
        *why = "bad loader";
        return false;
    }
    for (int i = 0; i < reg_n; i++)
        if (s_eqi(reg[i].name, kv->name)) { *why = "duplicate name"; return false; }
    for (int i = 0; i < (int)sizeof(*e); i++) ((char *)e)[i] = 0;
    s_copy(e->name, kv->name, sizeof(e->name));
    s_copy(e->title, kv->title[0] ? kv->title : kv->name, sizeof(e->title));
    s_copy(e->dir, "/APPS/", sizeof(e->dir)); s_cat(e->dir, sizeof(e->dir), dirname);
    if (kv->entry[0] == '/') s_copy(e->entry, kv->entry, sizeof(e->entry));
    else { s_copy(e->entry, e->dir, sizeof(e->entry)); s_cat(e->entry, sizeof(e->entry), "/"); s_cat(e->entry, sizeof(e->entry), kv->entry); }
    bool isdir = false; u32 sz = 0;
    if (!fs_path_info(e->entry, &isdir, &sz) || isdir) { *why = "entry missing"; return false; }
    if (kv->icon[0]) s_copy(e->icon, kv->icon, sizeof(e->icon));
    else { e->icon[0] = e->title[0]; e->icon[1] = 0; }
    s_copy(e->version, kv->version, sizeof(e->version));
    s_copy(e->category, kv->category[0] ? kv->category : "misc", sizeof(e->category));
    s_copy(e->loader, kv->loader[0] ? kv->loader : "native", sizeof(e->loader));
    s_copy(e->caps, kv->caps, sizeof(e->caps));
    e->builtin = false;
    return true;
}

void appreg_rescan(void) {
    /* snapshot old disk names for delta logging */
    static char old[APPREG_MAX - APPREG_NBUILTIN][24];
    int nold = 0;
    for (int i = APPREG_NBUILTIN; i < reg_n && nold < APPREG_MAX - APPREG_NBUILTIN; i++) { s_copy(old[nold], reg[i].name, 24); nold++; }
    reg_n = APPREG_NBUILTIN;
    bool isdir = false; u32 sz = 0;
    if (fs_path_info("/APPS", &isdir, &sz) && isdir) {
        for (u32 idx = 0; idx < 64; idx++) {
            char nm[64]; u64 fsz = 0; bool d = false;
            if (!vfs_list("/APPS", idx, nm, &fsz, &d, 0, 0)) break;
            if (!d) continue;
            if ((nm[0] == '.' && nm[1] == 0) || (nm[0] == '.' && nm[1] == '.' && nm[2] == 0)) continue;
            char mpath[96]; s_copy(mpath, "/APPS/", sizeof(mpath)); s_cat(mpath, sizeof(mpath), nm); s_cat(mpath, sizeof(mpath), "/MANIFEST.TXT");
            static char mtext[2048]; u64 got = 0;
            if (!fs_read_file(mpath, mtext, sizeof(mtext) - 1, &got)) { log3("skip ", nm, ": no manifest"); continue; }
            mtext[got] = 0;
            struct kv kv; const char *why = 0;
            if (!parse_manifest(mtext, &kv, &why)) { serial_text("[APPREG] reject "); serial_text(nm); serial_text(": "); serial_text(why); serial_text("\r\n"); continue; }
            appreg_entry_t e;
            if (!kv_to_entry(nm, &kv, &e, &why)) {
                serial_text("[APPREG] reject "); serial_text(nm); serial_text(": "); serial_text(why);
                if (s_eq(why, "entry missing")) { serial_text(" "); serial_text(e.entry); }
                serial_text("\r\n");
                continue;
            }
            if (reg_n >= APPREG_MAX) { log3("reject ", nm, ": registry full"); continue; }
            reg[reg_n++] = e;
            bool was = false; for (int i = 0; i < nold; i++) if (s_eqi(old[i], e.name)) was = true;
            if (!was) { serial_text("[APPREG] registered "); serial_text(e.name); serial_text(" entry="); serial_text(e.entry); serial_text("\r\n"); }
        }
    }
    for (int i = 0; i < nold; i++) {
        bool still = false;
        for (int j = APPREG_NBUILTIN; j < reg_n; j++) if (s_eqi(reg[j].name, old[i])) still = true;
        if (!still) log3("dropped ", old[i], 0);
    }
    { char b[40]; u32 n = 0; const char *s = "scan total="; while (s[n]) { b[n] = s[n]; n++; }
      u32 v = (u32)reg_n; char t[8]; int tn = 0; if (!v) t[tn++] = '0'; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) b[n++] = t[--tn];
      const char *s2 = " disk="; u32 k = 0; while (s2[k]) b[n++] = s2[k++];
      v = (u32)(reg_n - APPREG_NBUILTIN); tn = 0; if (!v) t[tn++] = '0'; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) b[n++] = t[--tn];
      b[n] = 0; log2(b, 0); }
}

void appreg_ensure(void) {
    if (reg_loaded) return;
    for (int i = 0; i < APPREG_NBUILTIN; i++) reg[i] = builtins[i];
    reg_n = APPREG_NBUILTIN;
    reg_loaded = true;
    appreg_rescan();
}

int appreg_count(void) { appreg_ensure(); return reg_n; }

const appreg_entry_t *appreg_get(int idx) {
    appreg_ensure();
    if (idx < 0 || idx >= reg_n) return 0;
    return &reg[idx];
}

const appreg_entry_t *appreg_find(const char *name) {
    appreg_ensure();
    for (int i = 0; i < reg_n; i++) if (s_eqi(reg[i].name, name)) return &reg[i];
    return 0;
}

void appreg_dump_serial(void) {
    appreg_ensure();
    for (int i = 0; i < reg_n; i++) {
        const appreg_entry_t *e = &reg[i];
        serial_text("[APPREG] app name="); serial_text(e->name);
        serial_text(" title="); serial_text(e->title);
        serial_text(" ver="); serial_text(e->version[0] ? e->version : "-");
        serial_text(" cat="); serial_text(e->category);
        serial_text(" loader="); serial_text(e->loader);
        serial_text(" caps="); serial_text(e->caps[0] ? e->caps : "-");
        serial_text(" entry="); serial_text(e->entry);
        serial_text(e->builtin ? " builtin=1" : " builtin=0");
        serial_text("\r\n");
    }
    char b[32]; u32 n = 0; const char *s = "apps total="; while (s[n]) { b[n] = s[n]; n++; }
    u32 v = (u32)reg_n; char t[8]; int tn = 0; if (!v) t[tn++] = '0'; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) b[n++] = t[--tn]; b[n] = 0;
    log2(b, 0);
}

void appreg_store_register(const char *name, const char *title) {
    appreg_ensure();
    fs_mkdir("/APPS");
    char dir[64]; s_copy(dir, "/APPS/", sizeof(dir)); s_cat(dir, sizeof(dir), name);
    fs_mkdir(dir);
    char mp[96]; s_copy(mp, dir, sizeof(mp)); s_cat(mp, sizeof(mp), "/MANIFEST.TXT");
    char body[512]; u32 n = 0;
    const char *ln;
    ln = "name="; while (*ln) body[n++] = *ln++; const char *sv = name; while (*sv) body[n++] = *sv++; body[n++] = '\n';
    ln = "title="; while (*ln) body[n++] = *ln++; const char *tt = title; while (*tt) body[n++] = *tt++; body[n++] = '\n';
    ln = "entry=/"; while (*ln) body[n++] = *ln++; sv = name; while (*sv) body[n++] = *sv++; ln = ".ELF"; while (*ln) body[n++] = *ln++; body[n++] = '\n';
    ln = "category=store\nloader=native\n"; while (*ln) body[n++] = *ln++;
    body[n] = 0;
    /* fs_write_file overwrites an existing file only; fs_create_file
     * creates a new one only (fat32 contract) — try both. */
    if (!fs_write_file(mp, body, n) && !fs_create_file(mp, body, n)) { log3("store register write failed for ", name, 0); return; }
    appreg_rescan();
}

const char *appreg_remove(const char *name) {
    appreg_ensure();
    const appreg_entry_t *e = appreg_find(name);
    if (!e) return "appreg: no such app";
    if (e->builtin) return "appreg: builtin app cannot be removed";
    char dir[64]; s_copy(dir, e->dir, sizeof(dir));
    char entry[128]; s_copy(entry, e->entry, sizeof(entry));
    /* collect file names first: unlinking shifts directory indices */
    static char names[32][64]; int nn = 0;
    for (u32 idx = 0; idx < 64 && nn < 32; idx++) {
        char nm[64]; u64 fsz = 0; bool d = false;
        if (!vfs_list(dir, idx, nm, &fsz, &d, 0, 0)) break;
        if (d) continue;
        if ((nm[0] == '.' && nm[1] == 0) || (nm[0] == '.' && nm[1] == '.' && nm[2] == 0)) continue;
        s_copy(names[nn], nm, 64); nn++;
    }
    for (int i = 0; i < nn; i++) {
        char p[128]; s_copy(p, dir, sizeof(p)); s_cat(p, sizeof(p), "/"); s_cat(p, sizeof(p), names[i]);
        fs_unlink(p);
    }
    fs_unlink(dir);   /* rmdir semantics where the fs supports it */
    /* payload outside the app dir (store apps: /<NAME>.ELF) */
    bool in_dir = true; { u32 dl = s_len(dir); for (u32 i = 0; i < dl; i++) if (entry[i] != dir[i]) in_dir = false; if (entry[dl] != '/') in_dir = false; }
    if (!in_dir) fs_unlink(entry);
    serial_text("[APPREG] removed "); serial_text(name); serial_text(" files="); serial_hex32((u32)nn); serial_text("\r\n");
    appreg_rescan();
    return 0;
}
