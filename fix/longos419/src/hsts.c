/* O213: HSTS storage + enforcement — see hsts.h. */
#include "hsts.h"
#include "net.h"      /* webdata_save / webdata_load */
#include "rtc.h"      /* rtc_epoch_now */
#include "serial.h"   /* serial_text / serial_hex32 */

#define HSTS_MAGIC 0x48545331u   /* "HTS1" */

static hsts_entry_t g_hsts[HSTS_MAX];
static int g_nhsts;
static u32 g_hsts_magic;   /* checked, never trusted (.bss may be dirty) */
static int g_hsts_loaded;
static int g_hsts_dirty;
static u8 hsts_scratch[12 + HSTS_MAX * (u32)sizeof(hsts_entry_t) + 32];

static void hsts_ensure(void) {
    if (g_hsts_magic != HSTS_MAGIC) {
        g_hsts_magic = HSTS_MAGIC; g_hsts_loaded = 0; g_hsts_dirty = 0;
    }
}

void hsts_load_once(void) {
    hsts_ensure();
    if (g_hsts_loaded) return;
    g_hsts_loaded = 1;
    u32 n = 0;
    int r = webdata_load("/WEBDATA/HSTS.DB", "HTS1", (u32)sizeof(hsts_entry_t),
                         HSTS_MAX, g_hsts, &n, hsts_scratch, sizeof(hsts_scratch));
    if (r == 1) {
        g_nhsts = (int)n;
        serial_text("[HSTS] load ok n="); serial_hex32(n); serial_text("\r\n");
    } else {
        g_nhsts = 0;
        if (r < 0) serial_text("[HSTS] load corrupt, empty\r\n");
    }
}

void hsts_flush_if_dirty(void) {
    hsts_ensure();
    if (!g_hsts_loaded || !g_hsts_dirty) return;
    if (!webdata_save("/WEBDATA/HSTS.DB", "HTS1", (u32)g_nhsts,
                      (u32)sizeof(hsts_entry_t), g_hsts,
                      hsts_scratch, sizeof(hsts_scratch)))
        serial_text("[HSTS] save FAILED\r\n");
    else g_hsts_dirty = 0;
}

/* ---------- local helpers (no libc string in this tree) ---------- */
static void hsts_lower(char *dst, const char *src, u32 cap) {
    u32 i = 0;
    while (src[i] && i + 1 < cap) {
        char c = src[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        dst[i++] = c;
    }
    dst[i] = 0;
}
/* Canonical host: lowercase, strip port / path, strip one trailing dot. */
static void hsts_canon(char *dst, const char *src, u32 cap) {
    u32 i = 0;
    while (src[i] && src[i] != ':' && src[i] != '/' && i + 1 < cap) {
        char c = src[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        dst[i++] = c;
    }
    dst[i] = 0;
    if (i > 0 && dst[i - 1] == '.') dst[i - 1] = 0;
}
static bool hsts_streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static bool hsts_is_subdomain(const char *host, const char *parent) {
    /* host == parent handled by the caller; here host ends with "." + parent */
    u32 hl = 0, pl = 0;
    while (host[hl]) hl++;
    while (parent[pl]) pl++;
    if (hl <= pl + 1) return false;
    if (host[hl - pl - 1] != '.') return false;
    for (u32 i = 0; i < pl; i++) if (host[hl - pl + i] != parent[i]) return false;
    return true;
}

/* Parse one Strict-Transport-Security value: max-age (required) and
 * includeSubDomains (optional). Unknown directives are ignored.
 * Returns false when no valid max-age directive is present. */
static bool hsts_parse_sts(const char *v, u32 *max_age_out, bool *sub_out) {
    bool have_age = false;
    u32 age = 0;
    bool sub = false;
    const char *p = v;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ';') p++;
        if (!*p) break;
        /* directive name */
        const char *ds = p;
        while (*p && *p != '=' && *p != ';' && *p != ' ' && *p != '\t') p++;
        u32 dn = (u32)(p - ds);
        /* max-age=... (directive names are case-insensitive) */
        if (dn == 7) {
            bool name_ok = true;
            for (u32 i = 0; i < 7; i++) {
                char c = ds[i];
                if (c >= 'A' && c <= 'Z') c += 32;
                if (c != "max-age"[i]) { name_ok = false; break; }
            }
            if (name_ok) {
                while (*p == ' ' || *p == '\t') p++;
                if (*p == '=') {
                    p++;
                    while (*p == ' ' || *p == '\t') p++;
                    u64 a = 0; bool any = false;
                    while (*p >= '0' && *p <= '9') { a = a * 10 + (u64)(*p - '0'); if (a > 0xFFFFFFFFull) a = 0xFFFFFFFFull; p++; any = true; }
                    if (any) { age = (u32)a; have_age = true; }
                }
            }
        } else if (dn == 17) {
            /* includeSubDomains (case-insensitive) */
            static const char want[17] = "includesubdomains";
            bool ok = true;
            for (u32 i = 0; i < 17; i++) {
                char c = ds[i];
                if (c >= 'A' && c <= 'Z') c += 32;
                if (c != want[i]) { ok = false; break; }
            }
            if (ok) sub = true;
        }
        while (*p && *p != ';') p++;
    }
    if (!have_age) return false;
    *max_age_out = age;
    *sub_out = sub;
    return true;
}

bool hsts_note(const char *host, const char *sts_value) {
    if (!host || !*host || !sts_value) return false;
    u32 max_age;
    bool sub;
    if (!hsts_parse_sts(sts_value, &max_age, &sub)) return false;
    hsts_ensure();
    hsts_load_once();
    char canon[HSTS_HOST_MAX];
    hsts_canon(canon, host, sizeof(canon));
    if (!canon[0]) return false;
    /* max-age=0 deletes the entry (RFC 6797 8.1). */
    for (int i = 0; i < g_nhsts; i++) {
        if (hsts_streq(g_hsts[i].host, canon)) {
            if (max_age == 0) {
                for (int j = i + 1; j < g_nhsts; j++) g_hsts[j - 1] = g_hsts[j];
                g_nhsts--;
                g_hsts_dirty = 1;
                serial_text("[HSTS] delete "); serial_text(canon); serial_text("\r\n");
                return true;
            }
            g_hsts[i].max_age = max_age;
            g_hsts[i].include_subdomains = sub;
            g_hsts[i].expires = rtc_epoch_now() + max_age;
            g_hsts_dirty = 1;
            return true;
        }
    }
    if (max_age == 0) return false;   /* deleting a host we never stored */
    if (g_nhsts >= HSTS_MAX) {   /* full: evict oldest (index 0) */
        for (int j = 1; j < g_nhsts; j++) g_hsts[j - 1] = g_hsts[j];
        g_nhsts--;
    }
    hsts_entry_t *e = &g_hsts[g_nhsts++];
    hsts_lower(e->host, canon, sizeof(e->host));
    e->max_age = max_age;
    e->include_subdomains = sub;
    e->expires = rtc_epoch_now() + max_age;
    g_hsts_dirty = 1;
    serial_text("[HSTS] note "); serial_text(canon);
    serial_text(" max-age="); serial_hex32(max_age);
    serial_text(sub ? " subdomains\r\n" : "\r\n");
    return true;
}

bool hsts_host_listed(const char *host) {
    if (!host || !*host) return false;
    hsts_ensure();
    hsts_load_once();
    char canon[HSTS_HOST_MAX];
    hsts_canon(canon, host, sizeof(canon));
    if (!canon[0]) return false;
    u64 now = rtc_epoch_now();
    for (int i = 0; i < g_nhsts; i++) {
        if (now >= g_hsts[i].expires) {
            /* expired: drop lazily so it stops enforcing */
            for (int j = i + 1; j < g_nhsts; j++) g_hsts[j - 1] = g_hsts[j];
            g_nhsts--;
            g_hsts_dirty = 1;
            i--;
            continue;
        }
        if (hsts_streq(g_hsts[i].host, canon)) return true;
        if (g_hsts[i].include_subdomains && hsts_is_subdomain(canon, g_hsts[i].host)) return true;
    }
    return false;
}

bool hsts_upgrade_url(const char *url, char *out, u32 out_cap) {
    if (!url || !out || out_cap < 9) return false;
    /* must be exactly "http://" (https URLs and others pass through) */
    if (!(url[0] == 'h' && url[1] == 't' && url[2] == 't' && url[3] == 'p' &&
          url[4] == ':' && url[5] == '/' && url[6] == '/')) return false;
    char host[HSTS_HOST_MAX];
    hsts_canon(host, url + 7, sizeof(host));
    if (!host[0]) return false;
    if (!hsts_host_listed(host)) return false;
    /* rewrite: "https://" + the rest of the URL after "http://" */
    u32 len = 0;
    while (url[len]) len++;
    if (len + 2 > out_cap) return false;   /* +1 for the extra 's', +1 for NUL */
    out[0] = 'h'; out[1] = 't'; out[2] = 't'; out[3] = 'p'; out[4] = 's';
    out[5] = ':'; out[6] = '/'; out[7] = '/';
    for (u32 i = 7; i <= len; i++) out[1 + i] = url[i];   /* copies "host..." + NUL */
    serial_text("[HSTS] upgrade "); serial_text(url); serial_text(" -> "); serial_text(out); serial_text("\r\n");
    return true;
}

u32 hsts_count(void) {
    hsts_ensure();
    hsts_load_once();
    return (u32)g_nhsts;
}

const hsts_entry_t *hsts_entry(u32 i) {
    if (i >= (u32)g_nhsts) return 0;
    return &g_hsts[i];
}

/* O213: shell dump — one line per entry, expiry in seconds from now. */
static void hsts_put_u64(u64 v) {
    char t[20]; u32 n = 0;
    do { t[n++] = (char)('0' + (v % 10)); v /= 10; } while (v);
    for (u32 i = 0; i < n; i++) { char c[2]; c[0] = t[n - 1 - i]; c[1] = 0; serial_text(c); }
}

void hsts_dump(void) {
    hsts_ensure();
    hsts_load_once();
    serial_text("[HSTS] entries="); hsts_put_u64((u64)g_nhsts); serial_text("\r\n");
    for (int i = 0; i < g_nhsts; i++) {
        const hsts_entry_t *e = &g_hsts[i];
        serial_text("[HSTS] ");
        serial_text(e->host);
        serial_text(" max-age=");
        hsts_put_u64(e->max_age);
        serial_text(" includeSubDomains=");
        serial_text(e->include_subdomains ? "1" : "0");
        serial_text(" expires_in=");
        u64 now = rtc_epoch_now();
        hsts_put_u64(e->expires > now ? e->expires - now : 0);
        serial_text("\r\n");
    }
}
