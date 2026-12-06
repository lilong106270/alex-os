/* passkeys: Alex OS native password vault (2nd batch-2).
   Freestanding GUI app on the native int 0x80 syscalls (B-4 pattern).
   Master-password unlock + entries (name/user/password/notes) + password
   generator + search; the vault is stored encrypted in /PASSKEYS.CFG.
   Crypto: AES-256-GCM (src/gcm.c via gcm.inc) + PBKDF2-HMAC-SHA256
   (RFC 2898, hand-written on hmac.inc) + native getrandom (case 26,
   kernel HMAC-DRBG) for salt / IV / generator entropy. All crypto
   verified against published vectors in the startup self-test
   (PASS-SELFTEST): FIPS-197 AES-256, draft-mcgrew AES-256-GCM ESP,
   RFC 4231 HMAC-SHA256, RFC 6070 PBKDF2-HMAC-SHA256.
   Vault format (binary): "PKV1" + salt[16] + iter u32 LE + iv[12] +
   ct + tag[16]; AAD "PASSKEYS-v1". Wrong master password (or any
   tamper) fails the GCM tag and the vault stays locked -- there is no
   separate verifier to attack. Keys and plaintext are zeroed on lock.
   Threat model (stated in the UI footer, not hidden): local single-user
   disk, same trust level as the Authenticator's /AUTH.CFG -- the disk
   never leaves this machine. No clipboard exists in this system, so
   passwords are shown for manual entry; no copy button is faked.
   Autofill / browser integration is a queued follow-up, not claimed.
   Startup runs a self-test through the real action path and prints
   PASS-SELFTEST on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;
typedef _Bool bool;
#define true 1
#define false 0
#define PK_TYPES_DEFINED   /* the .inc files carry the same block, guarded */

#ifdef HOST_TEST
/* Host cross-check: syscalls stubbed; serial writes captured.
   Case 26 (getrandom) fills a deterministic byte stream so the
   generator test is reproducible on the host; the guest self-test
   separately checks live draws differ. */
static char host_out[32768];
static int host_out_n;
static u32 host_rng_ctr;
static i64 sc1(u64 n, u64 a) { (void)n; (void)a; return 0; }
static i64 sc2(u64 n, u64 a, u64 b) { (void)n; (void)a; (void)b; return 0; }
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 32000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; }
    if (n == 26) { u8 *o = (u8 *)b; u64 len = c; for (u64 i = 0; i < len; i++) o[i] = (u8)(host_rng_ctr++ * 37 + i * 11 + 3); return (i64)len; }
    (void)a; return 0;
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
static void scpy(char *d, const char *s, int cap) {
    int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0;
}
/* freestanding: see the B-4 note -- struct assignment lowers to a memcpy
   call and clang pattern-matches a user function literally named memcpy
   into a self-call, so the copy helper has its own name. */
static void au_memcpy(void *d, const void *s, unsigned long n) {
    u8 *dd = (u8 *)d; const u8 *ss = (const u8 *)s;
    for (unsigned long i = 0; i < n; i++) dd[i] = ss[i];
}
/* Volatile zero: the compiler must not delete the wipe of key material. */
static void au_zero(void *d, unsigned long n) {
    volatile u8 *p = (volatile u8 *)d;
    for (unsigned long i = 0; i < n; i++) p[i] = 0;
}
static int bytes_eq(const u8 *a, const u8 *b, int n) {
    for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static void fmt_u64(char *d, u64 v) {
    char t[24]; int tn = 0;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0; while (tn) d[n++] = t[--tn];
    d[n] = 0;
}

/* ---- crypto (ported verbatim from the kernel; see the .inc headers) ---- */
#include "sha256.inc"
#include "hmac.inc"
#include "aes.inc"
#include "gcm.inc"

/* ---- PBKDF2-HMAC-SHA256 (RFC 2898). No PBKDF2 exists in-tree; this is
   the standard construction on the verified HMAC-SHA256 above. ---- */
static void pbkdf2_sha256(const u8 *pw, u32 pwlen, const u8 *salt, u32 saltlen,
                          u32 iters, u8 *dk, u32 dklen) {
    u32 blocks = (dklen + 31) / 32;
    for (u32 b = 1; b <= blocks; b++) {
        u8 u[32], t[32];
        u8 be[4] = { (u8)(b >> 24), (u8)(b >> 16), (u8)(b >> 8), (u8)b };
        hmac256_ctx h;
        hmac_sha256_init(&h, pw, pwlen);
        hmac_sha256_update(&h, salt, saltlen);
        hmac_sha256_update(&h, be, 4);
        hmac_sha256_final(&h, u);
        for (int i = 0; i < 32; i++) t[i] = u[i];
        for (u32 c = 1; c < iters; c++) {
            hmac_sha256(pw, pwlen, u, 32, u);
            for (int i = 0; i < 32; i++) t[i] ^= u[i];
        }
        u32 n = dklen - (b - 1) * 32; if (n > 32) n = 32;
        for (u32 i = 0; i < n; i++) dk[(b - 1) * 32 + i] = t[i];
    }
}

/* ---- password generator ----
   Deterministic mapping over a random byte stream with rejection
   sampling (no modulo bias). Charset: a-z A-Z 0-9 + optional symbols.
   The live path draws from native getrandom (case 26); the mapping
   itself is pure and covered by a fixed-input self-test. */
static const char GEN_SYM[] = "!@#$%^&*()-_=+";
static int gen_map(const u8 *rnd, int nrnd, char *out, int len, int use_sym, int *used) {
    int cs = use_sym ? 76 : 62;
    int limit = 256 - (256 % cs);   /* 228 with symbols, 248 without */
    int ri = 0, oi = 0;
    while (oi < len) {
        if (ri >= nrnd) return -1;
        u8 b = rnd[ri++];
        if (b >= (u8)limit) continue;
        int v = b % cs;
        char ch;
        if (v < 26) ch = (char)('a' + v);
        else if (v < 52) ch = (char)('A' + v - 26);
        else if (v < 62) ch = (char)('0' + v - 52);
        else ch = GEN_SYM[v - 62];
        out[oi++] = ch;
    }
    out[oi] = 0;
    if (used) *used = ri;
    return 0;
}
static int sys_getrandom(u8 *buf, int len) { return (int)sc3(26, 0, (u64)buf, (u64)len); }
static int gen_password(char *out, int len, int use_sym) {
    u8 rnd[128];
    if (sys_getrandom(rnd, sizeof(rnd)) != (int)sizeof(rnd)) return -1;
    if (gen_map(rnd, sizeof(rnd), out, len, use_sym, 0) == 0) return 0;
    if (sys_getrandom(rnd, sizeof(rnd)) != (int)sizeof(rnd)) return -1;
    return gen_map(rnd, sizeof(rnd), out, len, use_sym, 0);
}

/* ---- entries ---- */
#define MAX_ENT 16
#define MAX_NAME 32
#define MAX_USER 48
#define MAX_PASS 64
#define MAX_NOTE 48
struct entry {
    char name[MAX_NAME + 1];
    char user[MAX_USER + 1];
    char pass[MAX_PASS + 1];
    char note[MAX_NOTE + 1];
};
static struct entry ents[MAX_ENT];
static int nent, sel;
static int scroll;                 /* first visible row */
static int view;                   /* 0 setup, 1 locked, 2 list, 3 form, 4 gen */
static int in_selftest;            /* 1 while selftest runs: no file writes */
static int vault_exists;           /* /PASSKEYS.CFG present at startup */
static u8 vkey[32];                /* derived key, live only while unlocked */
static int unlocked;
static u8 vsalt[16];               /* salt of the current vault */
static int show_pw;                /* selected row password shown in clear */
static char search[49];
static int search_focus;
static char mpw[65], mpw2[65];     /* master password fields */
static int mpw_focus;              /* 0 = pw, 1 = confirm (setup only) */
static char f_name[MAX_NAME + 1], f_user[MAX_USER + 1];
static char f_pass[MAX_PASS + 1], f_note[MAX_NOTE + 1];
static int f_focus;                /* 0..3 */
static int f_edit;                 /* -1 = add, >= 0 = edit index */
static char f_err[80];
static char gen_pw[MAX_PASS + 1];
static int gen_len = 16;           /* 12/16/20/24 */
static int gen_sym = 1;            /* 1 = symbols on */

/* ---- vault file format ----
   "PKV1" + salt[16] + iter u32 LE + iv[12] + ct + tag[16]; AAD "PASSKEYS-v1".
   Plaintext is lines: name|user|pass|note  (fields never contain '|' or
   newline -- rejected at input, like B-4's 5-field AUTH.CFG lines). */
#define VAULT_PATH "/PASSKEYS.CFG"
#define VAULT_ITER 10000
#define VAULT_HDR 36              /* 4 magic + 16 salt + 4 iter + 12 iv */
#define VAULT_TAG 16
static const char VAULT_AAD[] = "PASSKEYS-v1";

static u32 rd32le(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static void wr32le(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

/* Core: encrypt pt with an already-derived key. Returns blob length,
   or -1. Caller supplies the vault's salt and a fresh iv per save. */
static int vault_encrypt_key(const u8 key[32], const u8 salt[16], const u8 iv[12],
                             const u8 *pt, u32 ptlen, u8 *blob, u32 blobcap) {
    if (VAULT_HDR + ptlen + VAULT_TAG > blobcap) return -1;
    blob[0] = 'P'; blob[1] = 'K'; blob[2] = 'V'; blob[3] = '1';
    au_memcpy(blob + 4, salt, 16);
    wr32le(blob + 20, VAULT_ITER);
    au_memcpy(blob + 24, iv, 12);
    u8 tag[16];
    if (!aes_gcm_encrypt(key, 32, iv, (const u8 *)VAULT_AAD, 11, pt, ptlen, blob + VAULT_HDR, tag))
        return -1;
    au_memcpy(blob + VAULT_HDR + ptlen, tag, 16);
    return (int)(VAULT_HDR + ptlen + VAULT_TAG);
}

/* Core: decrypt blob with an already-derived key. Returns plaintext
   length, or -1 (bad format) / -2 (tag failure: tampered file). */
static int vault_decrypt_key(const u8 key[32], const u8 *blob, u32 bloblen, u8 *pt, u32 ptcap) {
    if (bloblen < VAULT_HDR + VAULT_TAG) return -1;
    if (blob[0] != 'P' || blob[1] != 'K' || blob[2] != 'V' || blob[3] != '1') return -1;
    u32 ctlen = bloblen - VAULT_HDR - VAULT_TAG;
    if (ctlen > ptcap) return -1;
    if (!aes_gcm_decrypt(key, 32, blob + 24, (const u8 *)VAULT_AAD, 11,
                         blob + VAULT_HDR, ctlen, blob + VAULT_HDR + ctlen, pt))
        return -2;
    return (int)ctlen;
}

/* Password-based wrappers (derive the key, then call the core). The
   live app keeps only the derived vkey in memory: unlock derives it
   from the typed master password and zeroes the password at once. */
static int vault_encrypt(const char *master, const u8 salt[16], const u8 iv[12],
                         const u8 *pt, u32 ptlen, u8 *blob, u32 blobcap) {
    u8 key[32];
    pbkdf2_sha256((const u8 *)master, (u32)slen(master), salt, 16, VAULT_ITER, key, 32);
    int r = vault_encrypt_key(key, salt, iv, pt, ptlen, blob, blobcap);
    au_zero(key, sizeof(key));
    return r;
}
static int vault_decrypt(const char *master, const u8 *blob, u32 bloblen, u8 *pt, u32 ptcap) {
    if (bloblen < VAULT_HDR + VAULT_TAG) return -1;
    if (blob[0] != 'P' || blob[1] != 'K' || blob[2] != 'V' || blob[3] != '1') return -1;
    u32 iter = rd32le(blob + 20);
    if (iter == 0 || iter > 1000000) return -1;
    u8 key[32];
    pbkdf2_sha256((const u8 *)master, (u32)slen(master), blob + 4, 16, iter, key, 32);
    int r = vault_decrypt_key(key, blob, bloblen, pt, ptcap);
    au_zero(key, sizeof(key));
    return r;
}

/* ---- persistence: thin file wrappers over the memory functions ---- */
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_open_w(const char *path) { return (int)sc3(4, 0, (u64)path, 0x241); } /* O_WRONLY|O_CREAT|O_TRUNC */
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_write(int fd, const u8 *buf, int len) { return (int)sc3(1, (u64)fd, (u64)buf, (u64)len); }
static int file_close(int fd) { return (int)sc1(6, (u64)fd); }

/* Serialize the entry set into buf; returns length (no trailing NUL
   counted). Shared by save_vault and the self-test round-trip. */
static int entries_text(char *buf, int cap) {
    int n = 0;
    for (int i = 0; i < nent; i++) {
        struct entry *e = &ents[i];
        char line[200]; int ln = 0;
        const char *p;
        p = e->name; while (*p) line[ln++] = *p++;
        line[ln++] = '|';
        p = e->user; while (*p) line[ln++] = *p++;
        line[ln++] = '|';
        p = e->pass; while (*p) line[ln++] = *p++;
        line[ln++] = '|';
        p = e->note; while (*p) line[ln++] = *p++;
        line[ln++] = '\n';
        if (n + ln >= cap) break;
        for (int j = 0; j < ln; j++) buf[n++] = line[j];
    }
    if (n < cap) buf[n] = 0;
    return n;
}

/* Parse vault plaintext into dst (up to cap entries). Returns count;
   *bad gets the number of skipped malformed lines. */
static int parse_entries(const char *text, struct entry *dst, int cap, int *bad) {
    int n = 0, b = 0;
    const char *p = text;
    while (*p) {
        char line[200]; int ln = 0;
        while (*p && *p != '\n' && ln < 199) line[ln++] = *p++;
        if (*p == '\n') p++;
        line[ln] = 0;
        if (ln == 0) continue;
        char *f[4]; int nf = 0;
        f[nf++] = line;
        for (int i = 0; i < ln; i++) {
            if (line[i] == '|') { line[i] = 0; if (nf < 4) f[nf++] = line + i + 1; }
        }
        if (nf != 4) { b++; continue; }
        if (n >= cap) { b++; continue; }
        struct entry *e = &dst[n];
        scpy(e->name, f[0], MAX_NAME + 1);
        scpy(e->user, f[1], MAX_USER + 1);
        scpy(e->pass, f[2], MAX_PASS + 1);
        scpy(e->note, f[3], MAX_NOTE + 1);
        n++;
    }
    if (bad) *bad = b;
    return n;
}

/* Encrypt the live entry set with the live derived key and write
   /PASSKEYS.CFG (fresh IV each save). Returns 0 on success.
   Suppressed while selftesting. */
static int save_vault(void) {
    if (in_selftest) return 0;
    if (!unlocked) return -1;
    static char pt[4096];
    int ptlen = entries_text(pt, sizeof(pt));
    u8 iv[12];
    if (sys_getrandom(iv, 12) != 12) return -1;
    static u8 blob[4096 + VAULT_HDR + VAULT_TAG];
    int blen = vault_encrypt_key(vkey, vsalt, iv, (const u8 *)pt, (u32)ptlen, blob, sizeof(blob));
    if (blen < 0) return -1;
    int fd = file_open_w(VAULT_PATH);
    if (fd < 0) return -1;
    int off = 0, ok = 1;
    while (off < blen) {
        int w = file_write(fd, blob + off, blen - off);
        if (w <= 0) { ok = 0; break; }
        off += w;
    }
    file_close(fd);
    au_zero(pt, sizeof(pt));
    au_zero(blob, sizeof(blob));
    if (!ok) return -1;
    puts1("PASS-SAVE\n");
    return 0;
}

/* Read the whole vault file into buf; returns length or -1. */
static int read_vault_file(u8 *buf, int cap) {
    int fd = file_open_ro(VAULT_PATH);
    if (fd < 0) return -1;
    int got = 0;
    for (;;) {
        int r = file_read(fd, buf + got, cap - got);
        if (r < 0) { file_close(fd); return -1; }
        if (r == 0) break;
        got += r;
        if (got >= cap) break;
    }
    file_close(fd);
    return got;
}

/* Lock: wipe the derived key, the plaintext entries and the password
   fields, and return to the locked view. */
static void lock_vault(void) {
    au_zero(vkey, sizeof(vkey));
    for (int i = 0; i < MAX_ENT; i++) au_zero(&ents[i], sizeof(struct entry));
    nent = 0; sel = 0; scroll = 0; show_pw = 0;
    au_zero(mpw, sizeof(mpw));
    au_zero(mpw2, sizeof(mpw2));
    unlocked = 0;
    view = 1;
    puts1("PASS-LOCKED\n");
}

/* Unlock attempt with the typed master password: derive the key from
   the salt in the file header, verify the GCM tag, and on success
   keep the key + entries. Returns 0 on success, -1 wrong password,
   -2 damaged file. The password buffer is zeroed either way. */
static int unlock_vault(void) {
    static u8 blob[4096 + VAULT_HDR + VAULT_TAG];
    int blen = read_vault_file(blob, sizeof(blob));
    if (blen < 0) { au_zero(mpw, sizeof(mpw)); return -2; }
    au_memcpy(vsalt, blob + 4, 16);
    u8 key[32];
    pbkdf2_sha256((const u8 *)mpw, (u32)slen(mpw), vsalt, 16, VAULT_ITER, key, 32);
    static char pt[4096];
    int ptlen = vault_decrypt_key(key, blob, (u32)blen, (u8 *)pt, sizeof(pt) - 1);
    au_zero(blob, sizeof(blob));
    if (ptlen < 0) {
        au_zero(key, sizeof(key));
        au_zero(mpw, sizeof(mpw));
        au_zero(pt, sizeof(pt));
        return ptlen == -2 ? -1 : -2;
    }
    pt[ptlen] = 0;
    au_memcpy(vkey, key, 32);
    au_zero(key, sizeof(key));
    au_zero(mpw, sizeof(mpw));
    int bad = 0;
    nent = parse_entries(pt, ents, MAX_ENT, &bad);
    au_zero(pt, sizeof(pt));
    sel = 0; scroll = 0; show_pw = 0;
    unlocked = 1;
    view = 2;
    puts1("PASS-UNLOCKED\n");
    return 0;
}

/* First-run setup: create an empty vault under the typed master
   password (already checked equal and >= 8 chars by the caller). */
static int setup_vault(void) {
    if (sys_getrandom(vsalt, 16) != 16) return -1;
    pbkdf2_sha256((const u8 *)mpw, (u32)slen(mpw), vsalt, 16, VAULT_ITER, vkey, 32);
    au_zero(mpw, sizeof(mpw));
    au_zero(mpw2, sizeof(mpw2));
    nent = 0; sel = 0; scroll = 0; show_pw = 0;
    unlocked = 1;
    view = 2;
    int r = save_vault();
    if (r == 0) puts1("PASS-VAULT-CREATED\n");
    return r;
}

/* ---- visible list (search filter) ---- */
static int vis[MAX_ENT];
static int nvis;
static int gen_return;             /* view to return to from generator */

static int ci_char(int c) { return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c; }
static int str_contains_ci(const char *hay, const char *needle) {
    if (!needle[0]) return 1;
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        while (needle[j] && hay[i + j] && ci_char((u8)hay[i + j]) == ci_char((u8)needle[j])) j++;
        if (!needle[j]) return 1;
    }
    return 0;
}
static int field_has_pipe(const char *s) {
    for (int i = 0; s[i]; i++) if (s[i] == '|' || (u8)s[i] < 0x20) return 1;
    return 0;
}
static void rebuild_vis(void) {
    nvis = 0;
    for (int i = 0; i < nent; i++) {
        if (str_contains_ci(ents[i].name, search) || str_contains_ci(ents[i].user, search))
            vis[nvis++] = i;
    }
    if (sel >= nvis && nvis > 0) sel = nvis - 1;
    if (sel < 0) sel = 0;
    if (scroll > 0 && scroll + 8 > nvis) scroll = nvis - 8 < 0 ? 0 : nvis - 8;
}
static void print_search(void) {
    char b[80]; int n = 0;
    const char *p = "PASS-SEARCH n="; while (*p) b[n++] = *p++;
    char cb[8]; fmt_u64(cb, (u64)nvis);
    p = cb; while (*p) b[n++] = *p++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}

/* ---- actions (single funnel: UI + self-test drive the same path) ---- */
#define P_SELECT 100
#define P_SETUP_CREATE 200
#define P_UNLOCK 201
#define P_LOCK 202
#define P_ADD_OPEN 203
#define P_EDIT_OPEN 204
#define P_DEL 205
#define P_FORM_FOCUS 206
#define P_TYPE_CHAR 207
#define P_TYPE_BS 208
#define P_FORM_SAVE 209
#define P_FORM_CANCEL 210
#define P_GEN_OPEN 211
#define P_GEN_LEN 212
#define P_GEN_SYM 213
#define P_GEN_REGEN 214
#define P_GEN_USE 215
#define P_GEN_BACK 216
#define P_SEL_UP 217
#define P_SEL_DOWN 218
#define P_SHOW_TOGGLE 219
#define P_SEARCH_FOCUS 220
#define P_SEARCH_CLEAR 221
#define P_VIEW_LIST 222
#define P_SETUP_FOCUS 223

static char *cur_field(void) {
    if (view == 0) return mpw_focus == 0 ? mpw : mpw2;
    if (view == 1) return mpw;
    if (view == 2 && search_focus) return search;
    if (view == 3) {
        if (f_focus == 0) return f_name;
        if (f_focus == 1) return f_user;
        if (f_focus == 2) return f_pass;
        return f_note;
    }
    return 0;
}
static int cur_field_cap(void) {
    if (view == 0 || view == 1) return 64;
    if (view == 2 && search_focus) return 48;
    if (view == 3) {
        if (f_focus == 0) return MAX_NAME;
        if (f_focus == 1) return MAX_USER;
        if (f_focus == 2) return MAX_PASS;
        return MAX_NOTE;
    }
    return 0;
}
static void print_named(const char *pre, const char *name) {
    char b[96]; int n = 0;
    while (*pre) b[n++] = *pre++;
    while (*name && n < 90) b[n++] = *name++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}

static void do_action(int kind, int param) {
    switch (kind) {
    case P_SELECT:
        if (param >= 0 && param < nvis) {
            sel = param;
            if (sel < scroll) scroll = sel;
            if (sel >= scroll + 8) scroll = sel - 7;
        }
        break;
    case P_SEL_UP:
        if (sel > 0) { sel--; if (sel < scroll) scroll = sel; }
        break;
    case P_SEL_DOWN:
        if (sel + 1 < nvis) { sel++; if (sel >= scroll + 8) scroll = sel - 7; }
        break;
    case P_SHOW_TOGGLE:
        if (nvis > 0) {
            show_pw = !show_pw;
            puts1(show_pw ? "PASS-SHOW on\n" : "PASS-SHOW off\n");
        }
        break;
    case P_SEARCH_FOCUS:
        search_focus = !search_focus;
        break;
    case P_SEARCH_CLEAR:
        search[0] = 0; search_focus = 0;
        rebuild_vis();
        print_search();
        break;
    case P_SETUP_CREATE: {
        if (slen(mpw) < 8) { scpy(f_err, "master password min 8 chars", sizeof(f_err)); puts1("PASS-ERR short-pw\n"); break; }
        if (!seq_eq(mpw, mpw2)) { scpy(f_err, "passwords do not match", sizeof(f_err)); puts1("PASS-ERR mismatch\n"); break; }
        f_err[0] = 0;
        if (setup_vault() != 0) { scpy(f_err, "vault create failed", sizeof(f_err)); puts1("PASS-ERR create\n"); }
        break;
    }
    case P_UNLOCK: {
        if (!mpw[0]) { scpy(f_err, "enter master password", sizeof(f_err)); break; }
        int r = unlock_vault();
        if (r == -1) { scpy(f_err, "wrong master password", sizeof(f_err)); puts1("PASS-ERR wrongpw\n"); }
        else if (r == -2) { scpy(f_err, "vault file damaged", sizeof(f_err)); puts1("PASS-ERR damaged\n"); }
        else { f_err[0] = 0; rebuild_vis(); }
        break;
    }
    case P_LOCK:
        lock_vault();
        break;
    case P_ADD_OPEN:
        if (!unlocked) break;
        if (nent >= MAX_ENT) { scpy(f_err, "vault full (16 max)", sizeof(f_err)); break; }
        f_name[0] = 0; f_user[0] = 0; f_pass[0] = 0; f_note[0] = 0;
        f_focus = 0; f_edit = -1; f_err[0] = 0;
        view = 3;
        puts1("PASS-ADD-OPEN\n");
        break;
    case P_EDIT_OPEN: {
        if (!unlocked || nvis == 0) break;
        struct entry *e = &ents[vis[sel]];
        scpy(f_name, e->name, sizeof(f_name));
        scpy(f_user, e->user, sizeof(f_user));
        scpy(f_pass, e->pass, sizeof(f_pass));
        scpy(f_note, e->note, sizeof(f_note));
        f_focus = 0; f_edit = vis[sel]; f_err[0] = 0;
        view = 3;
        puts1("PASS-EDIT-OPEN\n");
        break;
    }
    case P_DEL: {
        if (!unlocked || nvis == 0) break;
        int idx = vis[sel];
        print_named("PASS-DEL ", ents[idx].name);
        for (int i = idx; i + 1 < nent; i++) au_memcpy(&ents[i], &ents[i + 1], sizeof(struct entry));
        au_zero(&ents[nent - 1], sizeof(struct entry));
        nent--;
        save_vault();
        rebuild_vis();
        break;
    }
    case P_FORM_FOCUS:
        if (param >= 0 && param < 4) f_focus = param;
        break;
    case P_TYPE_CHAR: {
        char *dst = cur_field();
        int cap = cur_field_cap();
        if (!dst || !cap) break;
        char ch = (char)param;
        int ln = slen(dst);
        if (ln < cap) { dst[ln] = ch; dst[ln + 1] = 0; }
        if (view == 2 && search_focus) { rebuild_vis(); print_search(); }
        break;
    }
    case P_TYPE_BS: {
        char *dst = cur_field();
        if (!dst) break;
        int ln = slen(dst);
        if (ln > 0) dst[ln - 1] = 0;
        if (view == 2 && search_focus) { rebuild_vis(); print_search(); }
        break;
    }
    case P_FORM_SAVE: {
        if (!f_name[0]) { scpy(f_err, "name required", sizeof(f_err)); puts1("PASS-ERR name\n"); break; }
        if (field_has_pipe(f_name) || field_has_pipe(f_user) || field_has_pipe(f_pass) || field_has_pipe(f_note)) {
            scpy(f_err, "no | allowed in fields", sizeof(f_err)); puts1("PASS-ERR pipe\n"); break;
        }
        for (int i = 0; i < nent; i++) {
            if (i != f_edit && seq_eq(ents[i].name, f_name)) {
                scpy(f_err, "name exists", sizeof(f_err)); puts1("PASS-ERR dup\n"); return;
            }
        }
        struct entry *e;
        int is_new = 0;
        if (f_edit >= 0) e = &ents[f_edit];
        else { e = &ents[nent++]; is_new = 1; }
        scpy(e->name, f_name, MAX_NAME + 1);
        scpy(e->user, f_user, MAX_USER + 1);
        scpy(e->pass, f_pass, MAX_PASS + 1);
        scpy(e->note, f_note, MAX_NOTE + 1);
        save_vault();
        print_named(is_new ? "PASS-ADD " : "PASS-EDIT ", e->name);
        view = 2;
        rebuild_vis();
        sel = 0; for (int i = 0; i < nvis; i++) if (vis[i] == (f_edit >= 0 ? f_edit : nent - 1)) sel = i;
        break;
    }
    case P_FORM_CANCEL:
        view = 2;
        break;
    case P_GEN_OPEN:
        gen_return = view;
        if (!gen_pw[0] && gen_password(gen_pw, gen_len, gen_sym) == 0)
            puts1("PASS-GEN\n");
        view = 4;
        break;
    case P_GEN_LEN:
        if (param == 12 || param == 16 || param == 20 || param == 24) gen_len = param;
        else gen_len = gen_len == 12 ? 16 : gen_len == 16 ? 20 : gen_len == 20 ? 24 : 12;
        if (gen_password(gen_pw, gen_len, gen_sym) == 0) puts1("PASS-GEN\n");
        break;
    case P_GEN_SYM:
        gen_sym = !gen_sym;
        if (gen_password(gen_pw, gen_len, gen_sym) == 0) puts1("PASS-GEN\n");
        break;
    case P_GEN_REGEN:
        if (gen_password(gen_pw, gen_len, gen_sym) == 0) puts1("PASS-GEN\n");
        break;
    case P_GEN_USE:
        if (gen_return == 3) {
            scpy(f_pass, gen_pw, sizeof(f_pass));
            view = 3;
        } else {
            if (nent >= MAX_ENT) { view = 2; break; }
            f_name[0] = 0; f_user[0] = 0; f_note[0] = 0;
            scpy(f_pass, gen_pw, sizeof(f_pass));
            f_focus = 0; f_edit = -1; f_err[0] = 0;
            view = 3;
        }
        puts1("PASS-GEN-USE\n");
        break;
    case P_GEN_BACK:
        view = gen_return;
        break;
    case P_VIEW_LIST:
        view = 2;
        break;
    case P_SETUP_FOCUS:
        if (param == 0 || param == 1) mpw_focus = param;
        break;
    default: break;
    }
}

/* ---- keyboard (keycode.h enum values; user code carries no kernel headers) ---- */
#define KC_A 1
#define KC_Z 26
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_4 30
#define KC_5 31
#define KC_6 32
#define KC_7 33
#define KC_8 34
#define KC_9 35
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_TAB 40
#define KC_SPACE 41
#define KC_MINUS 42
#define KC_EQUAL 43
#define KC_COMMA 50
#define KC_DOT 51
#define KC_SLASH 52
#define KC_DOWN 68
#define KC_UP 69
#define KC_DELETE 70

static void type_key(u32 code, u32 mods) {
    /* Map a physical key to a typed char. Letters: unshifted -> lowercase,
       shift -> uppercase; digits shift-insensitive except shift+digit
       gives the symbol row; punctuation with shift where applicable.
       '|' (shift+backslash) is deliberately unmapped: the vault line
       format forbids it, so it can never be typed in. */
    char ch = 0;
    if (code >= KC_A && code <= KC_Z) {
        ch = (char)('a' + code - KC_A);
        if (mods & 2) ch = (char)(ch - 'a' + 'A');
    } else if (code >= KC_1 && code <= KC_1 + 8) {
        static const char sym[9] = "!@#$%^&*(";
        ch = (mods & 2) ? sym[code - KC_1] : (char)('1' + code - KC_1);
    } else if (code == KC_0) {
        ch = (mods & 2) ? ')' : '0';
    } else if (code == KC_SPACE) {
        ch = ' ';
    } else if (code == KC_MINUS) {
        ch = (mods & 2) ? '_' : '-';
    } else if (code == KC_EQUAL) {
        ch = (mods & 2) ? '+' : '=';
    } else if (code == KC_SLASH) {
        ch = '/';
    } else if (code == KC_DOT) {
        ch = '.';
    } else if (code == KC_COMMA) {
        ch = ',';
    }
    if (ch) do_action(P_TYPE_CHAR, ch);
}

static void on_key(u32 code, u32 mods) {
    if (view == 0) {            /* setup */
        if (code == KC_ESC) return;
        if (code == KC_ENTER) { do_action(P_SETUP_CREATE, 0); return; }
        if (code == KC_TAB) { mpw_focus = (mpw_focus + 1) % 2; return; }
        if (code == KC_BACKSPACE) { do_action(P_TYPE_BS, 0); return; }
        type_key(code, mods);
        return;
    }
    if (view == 1) {            /* locked */
        if (code == KC_ESC) return;
        if (code == KC_ENTER) { do_action(P_UNLOCK, 0); return; }
        if (code == KC_BACKSPACE) { do_action(P_TYPE_BS, 0); return; }
        type_key(code, mods);
        return;
    }
    if (view == 2) {            /* list */
        if (search_focus) {
            if (code == KC_ESC) { do_action(P_SEARCH_CLEAR, 0); return; }
            if (code == KC_ENTER) { search_focus = 0; return; }
            if (code == KC_BACKSPACE) { do_action(P_TYPE_BS, 0); return; }
            type_key(code, mods);
            return;
        }
        if (code == KC_UP) { do_action(P_SEL_UP, 0); return; }
        if (code == KC_DOWN) { do_action(P_SEL_DOWN, 0); return; }
        if (code == KC_SLASH) { do_action(P_SEARCH_FOCUS, 0); return; }
        if (code == KC_A + ('A' - 'A')) { do_action(P_ADD_OPEN, 0); return; }
        if (code == KC_A + ('E' - 'A')) { do_action(P_EDIT_OPEN, 0); return; }
        if (code == KC_A + ('D' - 'A') || code == KC_DELETE) { do_action(P_DEL, 0); return; }
        if (code == KC_A + ('L' - 'A')) { do_action(P_LOCK, 0); return; }
        if (code == KC_A + ('G' - 'A')) { do_action(P_GEN_OPEN, 0); return; }
        if (code == KC_A + ('S' - 'A')) { do_action(P_SHOW_TOGGLE, 0); return; }
        return;
    }
    if (view == 3) {            /* form */
        if (code == KC_ESC) { do_action(P_FORM_CANCEL, 0); return; }
        if (code == KC_ENTER) { do_action(P_FORM_SAVE, 0); return; }
        if (code == KC_TAB) { do_action(P_FORM_FOCUS, (f_focus + 1) % 4); return; }
        if (code == KC_BACKSPACE) { do_action(P_TYPE_BS, 0); return; }
        type_key(code, mods);
        return;
    }
    if (view == 4) {            /* generator */
        if (code == KC_ESC) { do_action(P_GEN_BACK, 0); return; }
        if (code == KC_ENTER) { do_action(P_GEN_REGEN, 0); return; }
        if (code == KC_A + ('U' - 'A')) { do_action(P_GEN_USE, 0); return; }
        if (code == KC_A + ('L' - 'A')) { do_action(P_GEN_LEN, 0); return; }
        if (code == KC_A + ('Y' - 'A')) { do_action(P_GEN_SYM, 0); return; }
        return;
    }
}

/* ---- self-test typing helper: types a literal string through on_key,
   with shift exactly where the string has capitals/symbols. ---- */
static void st_type(const char *s) {
    for (int i = 0; s[i]; i++) {
        int ch = s[i];
        u32 kc; int mods = 0;
        if (ch >= 'A' && ch <= 'Z') { kc = (u32)(KC_A + (ch - 'A')); mods = 2; }
        else if (ch >= 'a' && ch <= 'z') { kc = (u32)(KC_A + (ch - 'a')); mods = 0; }
        else if (ch >= '1' && ch <= '9') { kc = (u32)(KC_1 + (ch - '1')); mods = 0; }
        else if (ch == '0') { kc = (u32)KC_0; mods = 0; }
        else if (ch == ' ') { kc = (u32)KC_SPACE; mods = 0; }
        else if (ch == '!') { kc = (u32)KC_1; mods = 2; }
        else if (ch == '@') { kc = (u32)KC_2; mods = 2; }
        else if (ch == '#') { kc = (u32)KC_3; mods = 2; }
        else if (ch == '$') { kc = (u32)KC_4; mods = 2; }
        else if (ch == '%') { kc = (u32)KC_5; mods = 2; }
        else if (ch == '^') { kc = (u32)KC_6; mods = 2; }
        else if (ch == '&') { kc = (u32)KC_7; mods = 2; }
        else if (ch == '*') { kc = (u32)KC_8; mods = 2; }
        else if (ch == '(') { kc = (u32)KC_9; mods = 2; }
        else if (ch == ')') { kc = (u32)KC_0; mods = 2; }
        else if (ch == '-') { kc = (u32)KC_MINUS; mods = 0; }
        else if (ch == '_') { kc = (u32)KC_MINUS; mods = 2; }
        else if (ch == '=') { kc = (u32)KC_EQUAL; mods = 0; }
        else if (ch == '+') { kc = (u32)KC_EQUAL; mods = 2; }
        else if (ch == '/') { kc = (u32)KC_SLASH; mods = 0; }
        else if (ch == '.') { kc = (u32)KC_DOT; mods = 0; }
        else if (ch == ',') { kc = (u32)KC_COMMA; mods = 0; }
        else continue;
        on_key(kc, (u32)mods);
    }
}

/* ---- GUI (B-4 pattern: canvas fill_rect + text2) ---- */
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
#define WH 624   /* content height 600: gui_open height includes the 24 px title bar (B-3 lesson) */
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
static void text_c(int x, int y, int w, int size, u32 color, const char *s) {
    int tw = text_w(s, size);
    text2(gwin, x + (w - tw) / 2, y, size, color, s);
}
static void masked(char *d, const char *s) {
    int n = slen(s);
    for (int i = 0; i < n; i++) d[i] = '*';
    d[n] = 0;
}

#define ROW_Y0 84
#define ROW_H 48
#define ROWS_VIS 8
#define BTN_Y 480

static void draw_field_rects(int x, int y, int w, int focused) {
    fill_rect(x, y + 20, w, 36, focused ? 0x1f7a4d : 0x2b3644);
    fill_rect(x + 2, y + 22, w - 4, 32, 0x0d141b);
}
static void draw_field_text(int x, int y, const char *label, const char *val, int focused, int masked_v) {
    text2(gwin, x, y, 14, 0x9fb6c2, label);
    if (val[0]) {
        char show[80];
        if (masked_v) masked(show, val);
        else scpy(show, val, sizeof(show));
        text2(gwin, x + 10, y + 28, 18, 0xffffff, show);
    } else {
        text2(gwin, x + 10, y + 28, 14, 0x5a6a78, focused ? "_" : "");
    }
}
static void draw_button_rects(int x, int y, int w, int hot) {
    fill_rect(x, y, w, 36, hot ? 0x1f7a4d : 0x2b3644);
}
static void draw_button_text(int x, int y, int w, const char *label) {
    text_c(x, y + 9, w, 16, 0xffffff, label);
}
static void draw_footer(void) {
    text2(gwin, 16, 560, 12, 0x8a97a3,
        "AES-256-GCM + PBKDF2 -- local disk only, never uploaded");
}

static void draw_setup_rects(void) {
    draw_field_rects(16, 80, 608, mpw_focus == 0);
    draw_field_rects(16, 148, 608, mpw_focus == 1);
    draw_button_rects(16, 230, 140, 1);
}
static void draw_setup_text(void) {
    text2(gwin, 16, 10, 18, 0xffffff, "Passkeys -- first run");
    text2(gwin, 16, 40, 14, 0x9fb6c2, "Choose a master password (min 8 characters).");
    draw_field_text(16, 80, "Master password", mpw, mpw_focus == 0, 1);
    draw_field_text(16, 148, "Confirm master password", mpw2, mpw_focus == 1, 1);
    draw_button_text(16, 230, 140, "Create vault");
    if (f_err[0]) text2(gwin, 16, 290, 15, 0xe05a5a, f_err);
    draw_footer();
}
static void draw_locked_rects(void) {
    draw_field_rects(16, 80, 608, 1);
    draw_button_rects(16, 160, 140, 1);
}
static void draw_locked_text(void) {
    text2(gwin, 16, 10, 18, 0xffffff, "Passkeys -- locked");
    text2(gwin, 16, 40, 14, 0x9fb6c2, "Enter the master password to unlock the vault.");
    draw_field_text(16, 80, "Master password", mpw, 1, 1);
    draw_button_text(16, 160, 140, "Unlock");
    if (f_err[0]) text2(gwin, 16, 220, 15, 0xe05a5a, f_err);
    draw_footer();
}
static void draw_list_rects(void) {
    /* search box */
    fill_rect(16, 40, 608, 32, search_focus ? 0x1f7a4d : 0x2b3644);
    fill_rect(18, 42, 604, 28, 0x0d141b);
    for (int r = 0; r < ROWS_VIS; r++) {
        int idx = scroll + r;
        if (idx >= nvis) break;
        int y = ROW_Y0 + r * ROW_H;
        u32 bg = idx == sel ? 0x1f7a4d : 0x2b3644;
        fill_rect(8, y, WW - 16, ROW_H - 4, bg);
    }
    draw_button_rects(16, BTN_Y, 100, 0);
    draw_button_rects(132, BTN_Y, 100, 0);
    draw_button_rects(248, BTN_Y, 100, 0);
    draw_button_rects(364, BTN_Y, 100, 0);
    draw_button_rects(480, BTN_Y, 144, 0);
}
static void draw_list_text(void) {
    char b[64]; int n = 0;
    const char *p = "Passkeys  ";
    while (*p) b[n++] = *p++;
    char cb[8]; fmt_u64(cb, (u64)nvis);
    p = cb; while (*p) b[n++] = *p++;
    p = " entr"; while (*p) b[n++] = *p++;
    if (nvis == 1) b[n++] = 'y';
    else { const char *q = "ies"; while (*q) b[n++] = *q++; }
    b[n] = 0;
    text2(gwin, 16, 10, 18, 0xffffff, b);
    if (search[0]) text2(gwin, 26, 47, 15, 0xffffff, search);
    else text2(gwin, 26, 47, 14, 0x5a6a78, search_focus ? "_" : "Search -- press /");
    if (nvis == 0) {
        text_c(8, 200, WW - 16, 18, 0x9fb6c2, "no entries -- press A or Add");
    }
    for (int r = 0; r < ROWS_VIS; r++) {
        int idx = scroll + r;
        if (idx >= nvis) break;
        int y = ROW_Y0 + r * ROW_H;
        struct entry *e = &ents[vis[idx]];
        char nb[96]; int k = 0;
        p = e->name; while (*p) nb[k++] = *p++;
        if (e->user[0]) {
            nb[k++] = ' '; nb[k++] = '(';
            p = e->user; while (*p) nb[k++] = *p++;
            nb[k++] = ')';
        }
        nb[k] = 0;
        text2(gwin, 16, y + 5, 15, 0xffffff, nb);
        char pb[80];
        if (show_pw && idx == sel) scpy(pb, e->pass, sizeof(pb));
        else masked(pb, e->pass);
        text2(gwin, 16, y + 26, 13, 0x9fb6c2, pb);
        if (e->note[0]) text2(gwin, 330, y + 26, 13, 0x9fb6c2, e->note);
    }
    draw_button_text(16, BTN_Y, 100, "Add");
    draw_button_text(132, BTN_Y, 100, "Edit");
    draw_button_text(248, BTN_Y, 100, "Delete");
    draw_button_text(364, BTN_Y, 100, "Lock");
    draw_button_text(480, BTN_Y, 144, "Generate");
    text2(gwin, 16, 528, 12, 0x8a97a3, "A add  E edit  D delete  L lock  G generate  S show  / search");
    draw_footer();
}
static void draw_form_rects(void) {
    draw_field_rects(16, 48, 608, f_focus == 0);
    draw_field_rects(16, 116, 608, f_focus == 1);
    draw_field_rects(16, 184, 480, f_focus == 2);
    draw_button_rects(512, 204, 112, 0);
    draw_field_rects(16, 252, 608, f_focus == 3);
    draw_button_rects(16, 340, 100, 1);
    draw_button_rects(132, 340, 100, 0);
}
static void draw_form_text(void) {
    text2(gwin, 16, 10, 18, 0xffffff, f_edit >= 0 ? "Edit entry" : "Add entry");
    draw_field_text(16, 48, "Name", f_name, f_focus == 0, 0);
    draw_field_text(16, 116, "Username", f_user, f_focus == 1, 0);
    draw_field_text(16, 184, "Password", f_pass, f_focus == 2, 0);
    draw_button_text(512, 204, 112, "Generate");
    draw_field_text(16, 252, "Notes (optional)", f_note, f_focus == 3, 0);
    draw_button_text(16, 340, 100, "Save");
    draw_button_text(132, 340, 100, "Cancel");
    if (f_err[0]) text2(gwin, 16, 400, 15, 0xe05a5a, f_err);
    text2(gwin, 16, 440, 12, 0x8a97a3, "Tab moves between fields. '|' is not allowed in any field.");
    draw_footer();
}
static void draw_gen_rects(void) {
    {
        static const int lens[4] = { 12, 16, 20, 24 };
        for (int i = 0; i < 4; i++) {
            draw_button_rects(16 + i * 116, 68, 100, gen_len == lens[i]);
        }
    }
    draw_button_rects(16, 150, 100, gen_sym);
    draw_button_rects(16, 280, 140, 0);
    draw_button_rects(172, 280, 100, 1);
    draw_button_rects(288, 280, 100, 0);
}
static void draw_gen_text(void) {
    text2(gwin, 16, 10, 18, 0xffffff, "Password generator");
    text2(gwin, 16, 48, 14, 0x9fb6c2, "Length");
    {
        static const int lens[4] = { 12, 16, 20, 24 };
        for (int i = 0; i < 4; i++) {
            char lb[8]; fmt_u64(lb, (u64)lens[i]);
            draw_button_text(16 + i * 116, 68, 100, lb);
        }
    }
    text2(gwin, 16, 130, 14, 0x9fb6c2, "Symbols (!@#$%^&*()-_=+)");
    draw_button_text(16, 150, 100, gen_sym ? "On" : "Off");
    text2(gwin, 16, 200, 14, 0x9fb6c2, "Generated password");
    if (gen_pw[0]) text2(gwin, 16, 222, 26, 0xffffff, gen_pw);
    else text2(gwin, 16, 222, 14, 0x5a6a78, "(generating...)");
    draw_button_text(16, 280, 140, "Regenerate");
    draw_button_text(172, 280, 100, "Use");
    draw_button_text(288, 280, 100, "Back");
    text2(gwin, 16, 340, 12, 0x8a97a3, "U use  L length  Y symbols  Enter regenerate  Esc back");
    draw_footer();
}
static void draw_rects(void) {
    fill_rect(0, 0, WW, WH - 24, 0x1a222c);
    if (view == 0) draw_setup_rects();
    else if (view == 1) draw_locked_rects();
    else if (view == 2) draw_list_rects();
    else if (view == 3) draw_form_rects();
    else draw_gen_rects();
}
static void draw_text(void) {
    if (view == 0) draw_setup_text();
    else if (view == 1) draw_locked_text();
    else if (view == 2) draw_list_text();
    else if (view == 3) draw_form_text();
    else draw_gen_text();
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- hit testing ---- */
static int hit(int mx, int my, int *kind, int *param) {
    if (view == 0) {
        if (my >= 100 && my < 136) { *kind = P_SETUP_FOCUS; *param = 0; return 1; }
        if (my >= 168 && my < 204) { *kind = P_SETUP_FOCUS; *param = 1; return 1; }
        if (my >= 230 && my < 266 && mx >= 16 && mx < 156) { *kind = P_SETUP_CREATE; *param = 0; return 1; }
        return 0;
    }
    if (view == 1) {
        if (my >= 160 && my < 196 && mx >= 16 && mx < 156) { *kind = P_UNLOCK; *param = 0; return 1; }
        return 0;
    }
    if (view == 2) {
        if (my >= 40 && my < 72) { *kind = P_SEARCH_FOCUS; *param = 0; return 1; }
        if (my >= ROW_Y0 && my < ROW_Y0 + ROWS_VIS * ROW_H) {
            int r = (my - ROW_Y0) / ROW_H;
            int idx = scroll + r;
            if (idx < nvis) { *kind = P_SELECT; *param = idx; return 1; }
            return 0;
        }
        if (my >= BTN_Y && my < BTN_Y + 36) {
            if (mx >= 16 && mx < 116) { *kind = P_ADD_OPEN; *param = 0; return 1; }
            if (mx >= 132 && mx < 232) { *kind = P_EDIT_OPEN; *param = 0; return 1; }
            if (mx >= 248 && mx < 348) { *kind = P_DEL; *param = 0; return 1; }
            if (mx >= 364 && mx < 464) { *kind = P_LOCK; *param = 0; return 1; }
            if (mx >= 480 && mx < 624) { *kind = P_GEN_OPEN; *param = 0; return 1; }
        }
        return 0;
    }
    if (view == 3) {
        if (my >= 68 && my < 104) { *kind = P_FORM_FOCUS; *param = 0; return 1; }
        if (my >= 136 && my < 172) { *kind = P_FORM_FOCUS; *param = 1; return 1; }
        if (my >= 204 && my < 240) {
            if (mx >= 512 && mx < 624) { *kind = P_GEN_OPEN; *param = 0; return 1; }
            *kind = P_FORM_FOCUS; *param = 2; return 1;
        }
        if (my >= 272 && my < 308) { *kind = P_FORM_FOCUS; *param = 3; return 1; }
        if (my >= 340 && my < 376) {
            if (mx >= 16 && mx < 116) { *kind = P_FORM_SAVE; *param = 0; return 1; }
            if (mx >= 132 && mx < 232) { *kind = P_FORM_CANCEL; *param = 0; return 1; }
        }
        return 0;
    }
    /* view == 4 generator */
    if (my >= 68 && my < 104) {
        if (mx >= 16 && mx < 116) { *kind = P_GEN_LEN; *param = 12; return 1; }
        if (mx >= 132 && mx < 232) { *kind = P_GEN_LEN; *param = 16; return 1; }
        if (mx >= 248 && mx < 348) { *kind = P_GEN_LEN; *param = 20; return 1; }
        if (mx >= 364 && mx < 464) { *kind = P_GEN_LEN; *param = 24; return 1; }
        return 0;
    }
    if (my >= 150 && my < 186 && mx >= 16 && mx < 116) { *kind = P_GEN_SYM; *param = 0; return 1; }
    if (my >= 280 && my < 316) {
        if (mx >= 16 && mx < 156) { *kind = P_GEN_REGEN; *param = 0; return 1; }
        if (mx >= 172 && mx < 272) { *kind = P_GEN_USE; *param = 0; return 1; }
        if (mx >= 288 && mx < 388) { *kind = P_GEN_BACK; *param = 0; return 1; }
    }
    return 0;
}

/* ---- self-test: drives crypto + do_action exactly like input ----
   Host total 44 checks; guest adds getrandom-live = 45. */
static int st_total, st_pass;
static void st_fail(const char *name) {
    char b[64]; int n = 0;
    const char *p = "PASS-SELFTEST FAIL "; while (*p) b[n++] = *p++;
    while (*name) b[n++] = *name++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void st_ok(const char *name, int cond) {
    st_total++;
    if (cond) st_pass++;
    else st_fail(name);
}
static int st_hexval(int c) { return c <= '9' ? c - '0' : c <= 'F' ? c - 'A' + 10 : c - 'a' + 10; }
static int st_unhex(const char *hex, u8 *out) {
    int n = 0;
    while (hex[2 * n]) { out[n] = (u8)(st_hexval(hex[2 * n]) * 16 + st_hexval(hex[2 * n + 1])); n++; }
    return n;
}
static int gen_charset_ok(const char *s, int use_sym) {
    for (int i = 0; s[i]; i++) {
        int c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!ok && use_sym) {
            const char *p = GEN_SYM;
            while (*p) { if (*p == c) { ok = 1; break; } p++; }
        }
        if (!ok) return 0;
    }
    return 1;
}

static void selftest(void) {
    st_total = 0; st_pass = 0;
    in_selftest = 1;
    /* snapshot live state; the test runs on a clean slate and restores
       the startup state at the end (B-3 lesson: selftest must not
       pollute the first user interaction). */
    int sv_nent = nent, sv_sel = sel, sv_view = view, sv_scroll = scroll;
    nent = 0; sel = 0; view = 0; scroll = 0;

    /* SHA-256("abc") -- FIPS 180-4 */
    {
        u8 dig[32], want[32];
        sha256_ctx c; sha256_init(&c); sha256_update(&c, "abc", 3); sha256_final(&c, dig);
        st_unhex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", want);
        st_ok("sha256-abc", bytes_eq(dig, want, 32));
    }
    /* AES-256 FIPS-197 single block */
    {
        u8 key[32], pt[16], ct[16], want[16], out[16];
        st_unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
        st_unhex("00112233445566778899aabbccddeeff", pt);
        st_unhex("8ea2b7ca516745bfeafc49904b496089", want);
        aes256_ctx a; aes256_init(&a, key);
        aes256_encrypt_block(&a, pt, out);
        st_ok("aes256-fips-enc", bytes_eq(out, want, 16));
        aes256_decrypt_block(&a, want, out);
        st_ok("aes256-fips-dec", bytes_eq(out, pt, 16));
    }
    /* AES-256-GCM draft-mcgrew ESP case (52-byte pt, 8-byte AAD) */
    {
        u8 key[32], iv[12], aad[8], pt[52], ct[52], want_ct[52], want_tag[16], tag[16], out[52];
        st_unhex("abbccddef00112233445566778899aababbccddef00112233445566778899aab", key);
        st_unhex("112233440102030405060708", iv);
        st_unhex("4a2cbfe300000002", aad);
        st_unhex("4500003069a6400080062690c0a801029389155e0a9e008b2dc57ee0000000007002400020bf0000020405b40101040201020201", pt);
        st_unhex("ff425c9b724599df7a3bcd510194e00d6a78107f1b0b1cbf06efae9d65a5d763748a637985771d347f0545659f14e99def842d8e", want_ct);
        st_unhex("b335f4eecfdbf831824b4c4915956c96", want_tag);
        gcm_ctx g;
        st_ok("gcm-init", gcm_init(&g, key, 32));
        gcm_encrypt(&g, iv, aad, 8, pt, 52, ct, tag);
        st_ok("gcm-esp-enc", bytes_eq(ct, want_ct, 52) && bytes_eq(tag, want_tag, 16));
        st_ok("gcm-esp-dec", gcm_decrypt(&g, iv, aad, 8, ct, 52, want_tag, out) && bytes_eq(out, pt, 52));
        ct[0] ^= 1;
        st_ok("gcm-tamper-ct", !gcm_decrypt(&g, iv, aad, 8, ct, 52, want_tag, out));
        ct[0] ^= 1;
        tag[0] ^= 1;
        st_ok("gcm-tamper-tag", !gcm_decrypt(&g, iv, aad, 8, ct, 52, tag, out));
        /* empty plaintext round-trips (tag over AAD only) */
        u8 e_tag[16], e_out[1];
        gcm_encrypt(&g, iv, aad, 8, pt, 0, ct, e_tag);
        st_ok("gcm-empty", gcm_decrypt(&g, iv, aad, 8, ct, 0, e_tag, e_out));
    }
    /* HMAC-SHA256 RFC 4231 test cases 1 + 2 */
    {
        u8 out[32], want[32], k20[20];
        for (int i = 0; i < 20; i++) k20[i] = 0x0b;
        hmac_sha256(k20, 20, (const u8 *)"Hi There", 8, out);
        st_unhex("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", want);
        st_ok("hmac-tc1", bytes_eq(out, want, 32));
        hmac_sha256((const u8 *)"Jefe", 4, (const u8 *)"what do ya want for nothing?", 28, out);
        st_unhex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", want);
        st_ok("hmac-tc2", bytes_eq(out, want, 32));
    }
    /* PBKDF2-HMAC-SHA256 RFC 6070 (password/salt, dkLen 32) */
    {
        u8 dk[32], want[32];
        pbkdf2_sha256((const u8 *)"password", 8, (const u8 *)"salt", 4, 1, dk, 32);
        st_unhex("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b", want);
        st_ok("pbkdf2-c1", bytes_eq(dk, want, 32));
        pbkdf2_sha256((const u8 *)"password", 8, (const u8 *)"salt", 4, 2, dk, 32);
        st_unhex("ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43", want);
        st_ok("pbkdf2-c2", bytes_eq(dk, want, 32));
        pbkdf2_sha256((const u8 *)"password", 8, (const u8 *)"salt", 4, 4096, dk, 32);
        st_unhex("c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a", want);
        st_ok("pbkdf2-c4096", bytes_eq(dk, want, 32));
    }
    /* generator deterministic mapping (fixed input bytes) */
    {
        static const u8 rnd[32] = { 200, 201, 250, 5, 76, 152, 228, 229, 100, 33, 99, 66, 255, 0, 77, 154, 230, 17, 88, 44, 210, 19, 63, 129, 240, 7, 111, 55, 90, 200, 31, 64 };
        char out[32];
        st_ok("gen-det-sym16", gen_map(rnd, 32, out, 16, 1, 0) == 0 && seq_eq(out, "WXfaayHx%abcrmS6"));
        st_ok("gen-det-nosym16", gen_map(rnd, 32, out, 16, 0, 0) == 0 && seq_eq(out, "opfoCQRMHLeapESr"));
        st_ok("gen-det-sym12", gen_map(rnd, 32, out, 12, 1, 0) == 0 && seq_eq(out, "WXfaayHx%abc"));
    }
    /* vault round-trip through the real memory functions */
    {
        static u8 salt[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
        static u8 iv[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
        static char pt[1024];
        static u8 blob[2048];
        static u8 back[1024];
        /* build two entries in the live table, serialize, encrypt */
        scpy(ents[0].name, "GitHub", sizeof(ents[0].name));
        scpy(ents[0].user, "octocat", sizeof(ents[0].user));
        scpy(ents[0].pass, "s3cr3t!X9", sizeof(ents[0].pass));
        scpy(ents[0].note, "main", sizeof(ents[0].note));
        scpy(ents[1].name, "Bank", sizeof(ents[1].name));
        scpy(ents[1].user, "lilong", sizeof(ents[1].user));
        scpy(ents[1].pass, "b4nk-p4ss", sizeof(ents[1].pass));
        scpy(ents[1].note, "", sizeof(ents[1].note));
        nent = 2;
        int ptlen = entries_text(pt, sizeof(pt));
        int blen = vault_encrypt("TestMaster99", salt, iv, (const u8 *)pt, (u32)ptlen, blob, sizeof(blob));
        st_ok("vault-enc", blen > 0);
        int rlen = vault_decrypt("TestMaster99", blob, (u32)blen, back, sizeof(back) - 1);
        st_ok("vault-rt-dec", rlen == ptlen && bytes_eq(back, (const u8 *)pt, (u32)ptlen));
        struct entry bk[4]; int bad = -1;
        back[rlen < 0 ? 0 : rlen] = 0;
        int n = parse_entries((const char *)back, bk, 4, &bad);
        st_ok("vault-rt", n == 2 && bad == 0 && seq_eq(bk[0].name, "GitHub") &&
            seq_eq(bk[0].user, "octocat") && seq_eq(bk[0].pass, "s3cr3t!X9") &&
            seq_eq(bk[0].note, "main") && seq_eq(bk[1].name, "Bank") &&
            seq_eq(bk[1].pass, "b4nk-p4ss"));
        st_ok("vault-wrongpw", vault_decrypt("WrongMaster99", blob, (u32)blen, back, sizeof(back)) == -2);
        blob[4] ^= 1;   /* tamper salt */
        st_ok("vault-tamper-salt", vault_decrypt("TestMaster99", blob, (u32)blen, back, sizeof(back)) == -2);
        blob[4] ^= 1;
        blob[VAULT_HDR] ^= 1;   /* tamper ciphertext */
        st_ok("vault-tamper-ct", vault_decrypt("TestMaster99", blob, (u32)blen, back, sizeof(back)) == -2);
        blob[VAULT_HDR] ^= 1;
        blob[0] = 'X';   /* bad magic */
        st_ok("vault-bad-magic", vault_decrypt("TestMaster99", blob, (u32)blen, back, sizeof(back)) == -1);
        blob[0] = 'P';
        wr32le(blob + 20, 0);   /* bad iteration count */
        st_ok("vault-bad-iter", vault_decrypt("TestMaster99", blob, (u32)blen, back, sizeof(back)) == -1);
        int n2 = parse_entries("junk-no-pipes\nGitHub|octocat|s3cr3t!X9|main\nBad|only|two\n", bk, 4, &bad);
        st_ok("vault-parse-bad-lines", n2 == 1 && bad == 2);
        nent = 0;
        for (int i = 0; i < 2; i++) au_zero(&ents[i], sizeof(struct entry));
    }
    /* UI action path: setup / add / edit / search / generate / delete / lock */
    {
        view = 0; mpw_focus = 0;
        st_type("short");
        do_action(P_SETUP_CREATE, 0);
        st_ok("setup-short", view == 0 && slen(f_err) > 0);
        mpw[0] = 0; mpw2[0] = 0; f_err[0] = 0;
        st_type("TestMaster99");
        on_key(KC_TAB, 0);
        st_type("TestMaster98");
        do_action(P_SETUP_CREATE, 0);
        st_ok("setup-mismatch", view == 0 && seq_eq(f_err, "passwords do not match"));
        mpw[0] = 0; mpw2[0] = 0; f_err[0] = 0; mpw_focus = 0;
        st_type("TestMaster99");
        on_key(KC_TAB, 0);
        st_type("TestMaster99");
        do_action(P_SETUP_CREATE, 0);
        st_ok("setup-ok", view == 2 && unlocked == 1 && nent == 0);
        do_action(P_ADD_OPEN, 0);
        st_ok("add-open", view == 3);
        st_type("GitHub");
        st_ok("add-name-type", seq_eq(f_name, "GitHub"));
        do_action(P_FORM_FOCUS, 1);
        st_type("octocat");
        st_ok("add-user-type", seq_eq(f_user, "octocat"));
        do_action(P_FORM_FOCUS, 2);
        st_type("s3cr3t!X9");
        st_ok("add-pass-type", seq_eq(f_pass, "s3cr3t!X9"));
        do_action(P_FORM_FOCUS, 3);
        st_type("main");
        do_action(P_FORM_SAVE, 0);
        st_ok("add-save", view == 2 && nent == 1 && seq_eq(ents[0].name, "GitHub") &&
            seq_eq(ents[0].user, "octocat") && seq_eq(ents[0].pass, "s3cr3t!X9"));
        do_action(P_ADD_OPEN, 0);
        st_type("GitHub");
        do_action(P_FORM_FOCUS, 1);
        st_type("octocat");
        do_action(P_FORM_FOCUS, 2);
        st_type("pw123456");
        do_action(P_FORM_SAVE, 0);
        st_ok("add-dup-refused", view == 3 && nent == 1);
        do_action(P_FORM_CANCEL, 0);
        do_action(P_ADD_OPEN, 0);
        st_type("Pipe");
        do_action(P_FORM_FOCUS, 1);
        st_type("someone");
        do_action(P_FORM_FOCUS, 2);
        st_type("ab");
        /* '|' cannot be typed (type_key rejects it); plant one directly
           to exercise the save-time validation. */
        f_pass[2] = '|'; f_pass[3] = 0;
        do_action(P_FORM_SAVE, 0);
        st_ok("add-pipe-refused", view == 3 && nent == 1 && seq_eq(f_err, "no | allowed in fields"));
        do_action(P_FORM_CANCEL, 0);
        do_action(P_SELECT, 0);
        do_action(P_EDIT_OPEN, 0);
        do_action(P_FORM_FOCUS, 1);
        for (int i = 0; i < 7; i++) do_action(P_TYPE_BS, 0);
        st_type("octocat2");
        do_action(P_FORM_SAVE, 0);
        st_ok("edit-ok", view == 2 && seq_eq(ents[0].user, "octocat2"));
        do_action(P_ADD_OPEN, 0);
        on_key(KC_A + ('L' - 'A'), 0);
        st_ok("key-letter-no-shortcut", view == 3 && f_name[0] == 'l');
        do_action(P_FORM_CANCEL, 0);
        on_key(KC_SLASH, 0);
        st_type("git");
        st_ok("search-git", nvis == 1);
        do_action(P_SEARCH_CLEAR, 0);
        on_key(KC_SLASH, 0);
        st_type("zzz");
        st_ok("search-zzz", nvis == 0);
        do_action(P_SEARCH_CLEAR, 0);
        st_ok("search-clear", nvis == 1);
        do_action(P_GEN_OPEN, 0);
        st_ok("gen-regen", view == 4 && slen(gen_pw) == 16 && gen_charset_ok(gen_pw, 1));
        do_action(P_GEN_LEN, 0);
        st_ok("gen-len-cycle", gen_len == 20 && slen(gen_pw) == 20);
        do_action(P_GEN_LEN, 0);
        do_action(P_GEN_LEN, 0);
        do_action(P_GEN_LEN, 0);
        st_ok("gen-len-cycle2", gen_len == 16);
        do_action(P_GEN_SYM, 0);
        st_ok("gen-sym-toggle", gen_sym == 0 && slen(gen_pw) == 16 && gen_charset_ok(gen_pw, 0));
        do_action(P_GEN_USE, 0);
        st_ok("gen-use", view == 3 && seq_eq(f_pass, gen_pw));
        do_action(P_FORM_CANCEL, 0);
        st_ok("gen-use-cancel", view == 2);
        do_action(P_GEN_BACK, 0);
        do_action(P_SHOW_TOGGLE, 0);
        st_ok("show-toggle", show_pw == 1);
        do_action(P_SHOW_TOGGLE, 0);
        do_action(P_SELECT, 0);
        do_action(P_DEL, 0);
        st_ok("del-one", nent == 0);
        do_action(P_LOCK, 0);
        st_ok("lock-ok", view == 1 && unlocked == 0 && nent == 0 && vkey[0] == 0 && vkey[31] == 0);
    }
#ifndef HOST_TEST
    /* live CSPRNG sanity (guest only): two draws differ, not all zero */
    {
        u8 a[16], b[16];
        int ok = sys_getrandom(a, 16) == 16 && sys_getrandom(b, 16) == 16;
        int diff = 0, nz = 0;
        for (int i = 0; i < 16; i++) { if (a[i] != b[i]) diff = 1; if (a[i]) nz = 1; }
        st_ok("getrandom-live", ok && diff && nz);
    }
#endif
    /* restore the startup state */
    nent = sv_nent; sel = sv_sel; view = sv_view; scroll = sv_scroll;
    f_name[0] = 0; f_user[0] = 0; f_pass[0] = 0; f_note[0] = 0; f_err[0] = 0;
    search[0] = 0; search_focus = 0;
    mpw[0] = 0; mpw2[0] = 0; mpw_focus = 0;
    gen_pw[0] = 0; gen_len = 16; gen_sym = 1; show_pw = 0;
    au_zero(vkey, sizeof(vkey));
    unlocked = 0;
    in_selftest = 0;
    /* summary line, one write */
    char b[48]; int n = 0;
    const char *pre = "PASS-SELFTEST "; while (*pre) b[n++] = *pre++;
    const char *p2 = (st_pass == st_total) ? "PASS " : "FAIL "; while (*p2) b[n++] = *p2++;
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
    puts1("PASS start\n");
    gen_len = 16; gen_sym = 1;
    selftest();
    int fd = file_open_ro(VAULT_PATH);
    if (fd >= 0) { file_close(fd); vault_exists = 1; view = 1; }
    else { vault_exists = 0; view = 0; }
    int win = gui_open("Passkeys", 400, 100, WW, WH);
    if (win < 0) { puts1("PASS nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH - 24) != 0) puts1("PASS canvas fail\n");
    draw_all();
    puts1("PASS-OK window open\n");
    u32 ev[4];
    for (;;) {
        int r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) {
            /* DIAG (B-4 pattern): report the loop-break reason. */
            char db[40]; int dn = 0;
            const char *pp = "PASS break r="; while (*pp) db[dn++] = *pp++;
            char tb[8]; fmt_u64(tb, (u64)(r < 0 ? -r : r));
            pp = tb; while (*pp) db[dn++] = *pp++;
            db[dn++] = r < 0 ? '-' : '+'; db[dn++] = '\n'; db[dn] = 0;
            puts1(db);
            break;
        }
        int acted = 0;
        if (r == 4 && (ev[3] & 1)) {
            int kind, param;
            if (hit((int)ev[1], (int)ev[2], &kind, &param)) { do_action(kind, param); acted = 1; }
        } else if (r == 3 && ev[1] == 1) {
            on_key(ev[3], ev[2]);
            acted = 1;
        }
        /* Layered drawing (logs round): text2 draws straight to the
           framebuffer and is NOT part of the kernel canvas copy, so a
           canvas_show recomposite wipes every text pixel. Expose must
           repaint the text layer -- only the text layer: canvas_show
           triggers render_all which re-arms ev_expose, so a full
           redraw on expose loops forever (B-3 run 3 / B-4 root
           cause). text2 alone does not trigger render_all, so
           draw_text() on expose is safe. */
        if (acted) draw_all();
        else if (r == 1) draw_text();
    }
    gui_close(win);
    puts1("PASS closed\n");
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
