/* authenticator: Alex OS native TOTP/HOTP authenticator (B-4).
   Freestanding GUI app on the native int 0x80 syscalls (clock2 pattern).
   Accounts list with live 6-digit codes (TOTP 30 s step / HOTP counter),
   add (manual base32 entry) / delete, codes persisted to /AUTH.CFG.
   Crypto: SHA-1 ported verbatim from src/sha1.c (sha1.inc) + hand-written
   HMAC-SHA1 + Base32 decode; verified against RFC 6238 / RFC 4226 /
   RFC 4648 vectors in the startup self-test (AUTH-SELFTEST).
   Threat model (stated in the UI footer, not hidden): secrets are stored
   PLAIN TEXT in /AUTH.CFG on the local single-user disk -- the same trust
   level as the phone-OS TOTP / mail password (disk never leaves this
   machine). Master-password encryption (vault-style AES) is a queued
   follow-up, not claimed here. There is no clipboard in this system, so
   codes are shown large for manual entry; no copy button is faked.
   Startup runs a self-test through the real action path and prints
   AUTH-SELFTEST on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
/* Host cross-check: syscalls stubbed; serial writes captured. */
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
static int seq_eq(const char *a, const char *b) {
    for (int i = 0;; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
}
static void scpy(char *d, const char *s, int cap) {
    int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0;
}
/* freestanding: struct assignment lowers to a memcpy call, and clang
   will not keep a user-defined function literally named memcpy (it
   pattern-matches the body into a self-call and drops the symbol), so
   the copy helper has its own name and the struct copy calls it
   explicitly. (calc.c carries its own __divti3 helpers the same way.) */
static void au_memcpy(void *d, const void *s, unsigned long n) {
    u8 *dd = (u8 *)d; const u8 *ss = (const u8 *)s;
    for (unsigned long i = 0; i < n; i++) dd[i] = ss[i];
}

/* ---- SHA-1 (ported verbatim from src/sha1.c; see sha1.inc) ---- */
#include "sha1.inc"

/* ---- HMAC-SHA1 (RFC 2104) + dynamic truncation (RFC 4226) ---- */
static void hmac_sha1(const u8 *key, int klen, const u8 *msg, int mlen, u8 out[20]) {
    u8 k[64];
    int i;
    for (i = 0; i < 64; i++) k[i] = 0;
    if (klen > 64) {
        sha1_ctx c; sha1_init(&c); sha1_update(&c, key, (u64)klen); sha1_final(&c, k);
    } else {
        for (i = 0; i < klen; i++) k[i] = key[i];
    }
    u8 ipad[64], opad[64];
    for (i = 0; i < 64; i++) { ipad[i] = (u8)(k[i] ^ 0x36); opad[i] = (u8)(k[i] ^ 0x5c); }
    sha1_ctx c; u8 inner[20];
    sha1_init(&c); sha1_update(&c, ipad, 64); sha1_update(&c, msg, (u64)mlen); sha1_final(&c, inner);
    sha1_init(&c); sha1_update(&c, opad, 64); sha1_update(&c, inner, 20); sha1_final(&c, out);
}

/* HOTP code: counter as 8-byte big-endian, HMAC-SHA1, dynamic truncation,
   mod 10^digits (RFC 4226). TOTP is HOTP with counter = unix_time/30. */
static u32 hotp_code(const u8 *key, int klen, u64 ctr, int digits) {
    u8 msg[8];
    int i;
    for (i = 0; i < 8; i++) msg[i] = (u8)(ctr >> (56 - 8 * i));
    u8 d[20];
    hmac_sha1(key, klen, msg, 8, d);
    int off = d[19] & 0x0f;
    u32 v = ((u32)(d[off] & 0x7f) << 24) | ((u32)d[off + 1] << 16) |
            ((u32)d[off + 2] << 8) | (u32)d[off + 3];
    u32 mod = 1;
    for (i = 0; i < digits; i++) mod *= 10;
    return v % mod;
}

/* ---- Base32 decode (RFC 4648). Returns decoded bytes, -1 on bad char. ---- */
static int b32_val(int ch) {
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a';
    if (ch >= '2' && ch <= '7') return ch - '2' + 26;
    return -1;
}
static int b32_decode(const char *s, u8 *out, int outcap) {
    int bits = 0, nbits = 0, n = 0;
    int i;
    for (i = 0; s[i]; i++) {
        if (s[i] == '=') break;
        int v = b32_val((u8)s[i]);
        if (v < 0) return -1;
        bits = (bits << 5) | v; nbits += 5;
        if (nbits >= 8) {
            nbits -= 8;
            if (n >= outcap) return -1;
            out[n++] = (u8)(bits >> nbits);
        }
    }
    return n;
}

/* ---- integer civil/epoch math (Howard Hinnant, public domain; clock2) ---- */
static i64 days_from_civil(i64 y, int m, int d) {
    if (m <= 2) y--;
    i64 era = (y >= 0 ? y : y - 399) / 400;
    i64 yoe = y - era * 400;
    i64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static i64 epoch_from_tm(i64 y, int mo, int d, int h, int mi, int s) {
    return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
}
/* RTC is the local wall clock; the desktop treats it as local time in
   UTC+8 (taskbar shows RTC directly). TOTP needs UTC. */
#define LOCAL_OFF_MIN (8 * 60)
static void rtc_now(u32 tm[6]) { sc3(21, 0, (u64)tm, 0); }
static i64 utc_epoch_now(void) {
    u32 tm[6]; rtc_now(tm);
    i64 local = epoch_from_tm(tm[0], (int)tm[1], (int)tm[2], (int)tm[3], (int)tm[4], (int)tm[5]);
    return local - LOCAL_OFF_MIN * 60;
}

static void two(char *d, u32 v) { d[0] = (char)('0' + (v / 10) % 10); d[1] = (char)('0' + v % 10); }
static void fmt6(char *d, u32 v) {
    /* 6-digit code, leading zeros */
    for (int i = 5; i >= 0; i--) { d[i] = (char)('0' + v % 10); v /= 10; }
    d[6] = 0;
}
static void fmt8(char *d, u32 v) {
    for (int i = 7; i >= 0; i--) { d[i] = (char)('0' + v % 10); v /= 10; }
    d[8] = 0;
}
static void fmt_hms(char *d, int h, int mi, int s) {
    two(d + 0, (u32)h); d[2] = ':'; two(d + 3, (u32)mi); d[5] = ':'; two(d + 6, (u32)s); d[8] = 0;
}
static void fmt_ymd(char *d, i64 y, int mo, int dd) {
    char t[8]; int tn = 0; i64 v = y;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0; while (tn) d[n++] = t[--tn];
    d[n++] = '-'; two(d + n, (u32)mo); n += 2; d[n++] = '-'; two(d + n, (u32)dd); n += 2; d[n] = 0;
}
static void fmt_u64(char *d, u64 v) {
    char t[24]; int tn = 0;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0; while (tn) d[n++] = t[--tn];
    d[n] = 0;
}

/* ---- accounts ---- */
#define MAX_ACCT 8
#define MAX_NAME 24
#define MAX_ISSUER 24
#define MAX_SECRET 64
struct acct {
    char name[MAX_NAME + 1];
    char issuer[MAX_ISSUER + 1];
    char secret[MAX_SECRET + 1];   /* base32 text, as entered */
    int is_hotp;                   /* 0 = TOTP, 1 = HOTP */
    u64 ctr;                       /* HOTP counter */
    int demo;                      /* 1 = seeded RFC demo account */
};
static struct acct accts[MAX_ACCT];
static int nacct, sel;
static int view;                   /* 0 = list, 1 = add form */
static int scroll;                 /* first visible row */
static int in_selftest;            /* 1 while selftest runs: no file writes */

static u32 acct_code(struct acct *a, u64 ctr) {
    u8 key[64];
    int kl = b32_decode(a->secret, key, 64);
    if (kl <= 0) return 0;
    return hotp_code(key, kl, ctr, 6);
}
static u64 acct_ctr(struct acct *a) {
    if (a->is_hotp) return a->ctr;
    i64 utc = utc_epoch_now();
    return (u64)(utc / 30);
}
static int totp_remain(void) {
    i64 utc = utc_epoch_now();
    int r = (int)(30 - (utc % 30));
    return r == 0 ? 30 : r;
}

/* ---- persistence: /AUTH.CFG, one line per account ----
   name|issuer|type|base32|counter   (type = TOTP or HOTP)
   Plain text on the local single-user disk -- see the header note. */
#define AUTH_PATH "/AUTH.CFG"
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_open_w(const char *path) { return (int)sc3(4, 0, (u64)path, 0x241); } /* O_WRONLY|O_CREAT|O_TRUNC */
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_write(int fd, const u8 *buf, int len) { return (int)sc3(1, (u64)fd, (u64)buf, (u64)len); }
static int file_close(int fd) { return (int)sc1(6, (u64)fd); }

/* Serialize the account set into buf; returns length (no trailing NUL
   counted). Shared by save_accounts and the self-test round-trip. */
static int accounts_text(char *buf, int cap) {
    int n = 0;
    for (int i = 0; i < nacct; i++) {
        struct acct *a = &accts[i];
        char line[160]; int ln = 0;
        const char *p;
        p = a->name; while (*p) line[ln++] = *p++;
        line[ln++] = '|';
        p = a->issuer; while (*p) line[ln++] = *p++;
        line[ln++] = '|';
        p = a->is_hotp ? "HOTP" : "TOTP"; while (*p) line[ln++] = *p++;
        line[ln++] = '|';
        p = a->secret; while (*p) line[ln++] = *p++;
        line[ln++] = '|';
        char cb[24]; fmt_u64(cb, a->ctr);
        p = cb; while (*p) line[ln++] = *p++;
        line[ln++] = '\n';
        if (n + ln >= cap) break;
        for (int j = 0; j < ln; j++) buf[n++] = line[j];
    }
    if (n < cap) buf[n] = 0;
    return n;
}

/* Parse file text into dst (up to cap accounts). Returns count; *bad gets
   the number of skipped malformed lines. Shared by load_accounts and the
   self-test round-trip. */
static int parse_accounts(const char *text, struct acct *dst, int cap, int *bad) {
    int n = 0, b = 0;
    const char *p = text;
    while (*p) {
        /* one line */
        char line[160]; int ln = 0;
        while (*p && *p != '\n' && ln < 159) line[ln++] = *p++;
        if (*p == '\n') p++;
        line[ln] = 0;
        if (ln == 0) continue;
        /* split on '|' into 5 fields */
        char *f[5]; int nf = 0;
        f[nf++] = line;
        for (int i = 0; i < ln; i++) {
            if (line[i] == '|') { line[i] = 0; if (nf < 5) f[nf++] = line + i + 1; }
        }
        if (nf != 5) { b++; continue; }
        if (!f[0][0] || slen(f[0]) > MAX_NAME || slen(f[1]) > MAX_ISSUER ||
            slen(f[3]) < 1 || slen(f[3]) > MAX_SECRET) { b++; continue; }
        if (!seq_eq(f[2], "TOTP") && !seq_eq(f[2], "HOTP")) { b++; continue; }
        u8 key[64];
        if (b32_decode(f[3], key, 64) <= 0) { b++; continue; }
        u64 ctr = 0; int okc = 1;
        for (int i = 0; f[4][i]; i++) {
            if (f[4][i] < '0' || f[4][i] > '9') { okc = 0; break; }
            ctr = ctr * 10 + (u64)(f[4][i] - '0');
        }
        if (!okc) { b++; continue; }
        if (n >= cap) { b++; continue; }
        struct acct *a = &dst[n];
        scpy(a->name, f[0], MAX_NAME + 1);
        scpy(a->issuer, f[1], MAX_ISSUER + 1);
        scpy(a->secret, f[3], MAX_SECRET + 1);
        a->is_hotp = seq_eq(f[2], "HOTP") ? 1 : 0;
        a->ctr = ctr;
        a->demo = 0;
        n++;
    }
    if (bad) *bad = b;
    return n;
}

static void save_accounts(void) {
    if (in_selftest) return;
    char buf[2048];
    int len = accounts_text(buf, sizeof(buf));
    int fd = file_open_w(AUTH_PATH);
    if (fd < 0) { puts1("AUTH-SAVE fail open\n"); return; }
    int off = 0;
    while (off < len) {
        int w = file_write(fd, (const u8 *)buf + off, len - off);
        if (w <= 0) { file_close(fd); puts1("AUTH-SAVE fail write\n"); return; }
        off += w;
    }
    file_close(fd);
    char b[48]; int n = 0;
    const char *p = "AUTH-SAVE ok n=";
    while (*p) b[n++] = *p++;
    char cb[8]; fmt_u64(cb, (u64)nacct);
    p = cb; while (*p) b[n++] = *p++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}

static void load_accounts(void) {
    int fd = file_open_ro(AUTH_PATH);
    if (fd < 0) {
        /* first run: seed the RFC demo account (clearly badged DEMO),
           then persist it so later boots load from disk. */
        nacct = 0;
        struct acct *a = &accts[nacct++];
        scpy(a->name, "Demo", MAX_NAME + 1);
        scpy(a->issuer, "RFC6238", MAX_ISSUER + 1);
        scpy(a->secret, "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", MAX_SECRET + 1);
        a->is_hotp = 0; a->ctr = 0; a->demo = 1;
        save_accounts();
        puts1("AUTH-LOAD 1 (seeded demo)\n");
        return;
    }
    static char buf[2048];
    int got = 0;
    for (;;) {
        int r = file_read(fd, (u8 *)buf + got, (int)sizeof(buf) - 1 - got);
        if (r <= 0) break;
        got += r;
        if (got >= (int)sizeof(buf) - 1) break;
    }
    file_close(fd);
    buf[got] = 0;
    int bad = 0;
    nacct = parse_accounts(buf, accts, MAX_ACCT, &bad);
    sel = 0; scroll = 0;
    char b[64]; int n = 0;
    const char *p = "AUTH-LOAD n=";
    while (*p) b[n++] = *p++;
    char cb[8]; fmt_u64(cb, (u64)nacct);
    p = cb; while (*p) b[n++] = *p++;
    p = " bad="; while (*p) b[n++] = *p++;
    fmt_u64(cb, (u64)bad);
    p = cb; while (*p) b[n++] = *p++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}

/* ---- actions: every input path funnels through here ---- */
#define A_SEL_UP 1
#define A_SEL_DOWN 2
#define A_ADD_OPEN 3
#define A_ADD_SAVE 4
#define A_ADD_CANCEL 5
#define A_ADD_FOCUS 6    /* param = field 0/1/2 */
#define A_ADD_TYPE 7     /* param 0=TOTP, 1=HOTP */
#define A_DEL 8
#define A_HOTP_NEXT 9
#define A_TYPE_CHAR 10   /* param = char to append to focused field */
#define A_TYPE_BS 11
#define A_VIEW_LIST 12

/* add-form fields */
static char f_name[MAX_NAME + 1], f_issuer[MAX_ISSUER + 1], f_secret[MAX_SECRET + 1];
static int f_focus;      /* 0 name, 1 issuer, 2 secret */
static int f_is_hotp;
static char f_err[48];
static int last_code_sel = -1;
static u64 last_code_ctr;
static u32 last_code_val;

static void print_code_line(struct acct *a, u64 ctr, u32 code) {
    char b[96]; int n = 0;
    const char *p = "AUTH-CODE ";
    while (*p) b[n++] = *p++;
    p = a->name; while (*p) b[n++] = *p++;
    b[n++] = ' ';
    char cb[8]; fmt6(cb, code);
    p = cb; while (*p) b[n++] = *p++;
    p = " ctr="; while (*p) b[n++] = *p++;
    fmt_u64(cb, ctr);
    p = cb; while (*p) b[n++] = *p++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}

/* Emit AUTH-CODE for the selected account when its (counter, code)
   changes -- the smoke harness recomputes the same counter in Python
   and compares the code string. */
static void maybe_print_code(void) {
    if (nacct == 0) return;
    if (sel < 0 || sel >= nacct) sel = 0;
    struct acct *a = &accts[sel];
    u64 ctr = acct_ctr(a);
    u32 code = acct_code(a, ctr);
    if (last_code_sel != sel || last_code_ctr != ctr || last_code_val != code) {
        last_code_sel = sel; last_code_ctr = ctr; last_code_val = code;
        print_code_line(a, ctr, code);
    }
}

static void do_action(int kind, int param) {
    switch (kind) {
    case 100:   /* select account by index (row click) */
        if (param >= 0 && param < nacct) {
            sel = param;
            if (sel < scroll) scroll = sel;
            if (sel >= scroll + 6) scroll = sel - 5;
            last_code_sel = -1;   /* force a fresh AUTH-CODE line */
        }
        break;
    case A_SEL_UP:
        if (sel > 0) { sel--; if (sel < scroll) scroll = sel; }
        break;
    case A_SEL_DOWN:
        if (sel + 1 < nacct) { sel++; if (sel >= scroll + 6) scroll = sel - 5; }
        break;
    case A_ADD_OPEN:
        if (nacct >= MAX_ACCT) { scpy(f_err, "list full (8 max)", sizeof(f_err)); break; }
        f_name[0] = 0; f_issuer[0] = 0; f_secret[0] = 0;
        f_focus = 0; f_is_hotp = 0; f_err[0] = 0;
        view = 1;
        puts1("AUTH-ADD-OPEN\n");
        break;
    case A_ADD_FOCUS:
        if (param >= 0 && param < 3) f_focus = param;
        break;
    case A_ADD_TYPE:
        f_is_hotp = param ? 1 : 0;
        puts1(f_is_hotp ? "AUTH-ADD-TYPE HOTP\n" : "AUTH-ADD-TYPE TOTP\n");
        break;
    case A_TYPE_CHAR: {
        char ch = (char)param;
        char *dst = f_focus == 0 ? f_name : (f_focus == 1 ? f_issuer : f_secret);
        int cap = f_focus == 2 ? MAX_SECRET : (f_focus == 0 ? MAX_NAME : MAX_ISSUER);
        int ln = slen(dst);
        if (ln < cap) { dst[ln] = ch; dst[ln + 1] = 0; }
        break;
    }
    case A_TYPE_BS: {
        char *dst = f_focus == 0 ? f_name : (f_focus == 1 ? f_issuer : f_secret);
        int ln = slen(dst);
        if (ln > 0) dst[ln - 1] = 0;
        break;
    }
    case A_ADD_SAVE: {
        if (!f_name[0]) { scpy(f_err, "name required", sizeof(f_err)); puts1("AUTH-ERR name\n"); break; }
        u8 key[64];
        int kl = b32_decode(f_secret, key, 64);
        if (kl <= 0) { scpy(f_err, "bad base32 key", sizeof(f_err)); puts1("AUTH-ERR base32\n"); break; }
        for (int i = 0; i < nacct; i++) {
            if (seq_eq(accts[i].name, f_name)) { scpy(f_err, "name exists", sizeof(f_err)); puts1("AUTH-ERR dup\n"); return; }
        }
        struct acct *a = &accts[nacct++];
        scpy(a->name, f_name, MAX_NAME + 1);
        scpy(a->issuer, f_issuer, MAX_ISSUER + 1);
        scpy(a->secret, f_secret, MAX_SECRET + 1);
        a->is_hotp = f_is_hotp; a->ctr = 0; a->demo = 0;
        sel = nacct - 1;
        if (sel >= scroll + 6) scroll = sel - 5;
        save_accounts();
        char b[64]; int n = 0;
        const char *p = "AUTH-ADD ";
        while (*p) b[n++] = *p++;
        p = a->name; while (*p) b[n++] = *p++;
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
        view = 0;
        last_code_sel = -1;   /* force a fresh AUTH-CODE line */
        break;
    }
    case A_ADD_CANCEL:
        view = 0;
        puts1("AUTH-ADD-CANCEL\n");
        break;
    case A_DEL: {
        if (nacct == 0) break;
        char b[64]; int n = 0;
        const char *p = "AUTH-DEL ";
        while (*p) b[n++] = *p++;
        p = accts[sel].name; while (*p) b[n++] = *p++;
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
        for (int i = sel; i + 1 < nacct; i++) au_memcpy(&accts[i], &accts[i + 1], sizeof(struct acct));
        nacct--;
        if (sel >= nacct && sel > 0) sel--;
        if (scroll > 0 && scroll + 6 > nacct) scroll = nacct - 6 < 0 ? 0 : nacct - 6;
        save_accounts();
        last_code_sel = -1;
        break;
    }
    case A_HOTP_NEXT: {
        if (nacct == 0) break;
        struct acct *a = &accts[sel];
        if (!a->is_hotp) break;
        a->ctr++;
        save_accounts();
        char b[80]; int n = 0;
        const char *p = "AUTH-HOTP-NEXT ";
        while (*p) b[n++] = *p++;
        p = a->name; while (*p) b[n++] = *p++;
        p = " ctr="; while (*p) b[n++] = *p++;
        char cb[24]; fmt_u64(cb, a->ctr);
        p = cb; while (*p) b[n++] = *p++;
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
        last_code_sel = -1;
        break;
    }
    case A_VIEW_LIST:
        view = 0;
        break;
    default: break;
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

#define WW 480
#define WH 424   /* content height 400: gui_open height includes the 24 px title bar (B-3 lesson) */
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

#define ROW_Y0 48
#define ROW_H 48
#define ROWS_VIS 6
#define BTN_Y 344

static void draw_list_rects(void) {
    for (int r = 0; r < ROWS_VIS; r++) {
        int idx = scroll + r;
        if (idx >= nacct) break;
        int y = ROW_Y0 + r * ROW_H;
        struct acct *a = &accts[idx];
        u32 bg = idx == sel ? 0x1f7a4d : 0x2b3644;
        fill_rect(8, y, WW - 16, ROW_H - 4, bg);
        if (!a->is_hotp) {
            int rem = totp_remain();
            int bw = 120;
            fill_rect(16, y + 30, bw, 6, 0x0d141b);
            fill_rect(16, y + 30, bw * rem / 30, 6, 0x1f7a4d);
        }
    }
    /* buttons */
    struct { const char *l; int kind, x, w; } btns[] = {
        { "Add", A_ADD_OPEN, 16, 100 },
        { "Delete", A_DEL, 132, 100 },
        { "Next (HOTP)", A_HOTP_NEXT, 248, 130 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        int hot = i == 2 && nacct > 0 && accts[sel].is_hotp;
        fill_rect(btns[i].x, BTN_Y, btns[i].w, 40, hot ? 0x1f7a4d : 0x2b3644);
    }
}
static void draw_list_text(void) {
    char b[64];
    int n = 0;
    const char *p = "Authenticator  ";
    while (*p) b[n++] = *p++;
    char cb[8]; fmt_u64(cb, (u64)nacct);
    p = cb; while (*p) b[n++] = *p++;
    p = " account"; while (*p) b[n++] = *p++;
    if (nacct != 1) b[n++] = 's';
    b[n] = 0;
    text2(gwin, 16, 10, 18, 0xffffff, b);
    /* remaining-seconds header (TOTP step) */
    {
        char rb[24]; int m = 0;
        const char *q = "TOTP ";
        while (*q) rb[m++] = *q++;
        fmt_u64(cb, (u64)totp_remain());
        q = cb; while (*q) rb[m++] = *q++;
        q = "s left"; while (*q) rb[m++] = *q++;
        rb[m] = 0;
        text2(gwin, 360, 12, 14, 0x9fb6c2, rb);
    }
    if (nacct == 0) {
        text_c(8, 120, WW - 16, 18, 0x9fb6c2, "no accounts - press A or Add");
    }
    for (int r = 0; r < ROWS_VIS; r++) {
        int idx = scroll + r;
        if (idx >= nacct) break;
        int y = ROW_Y0 + r * ROW_H;
        struct acct *a = &accts[idx];
        /* name (issuer) [+ DEMO badge] */
        char nb[64]; int k = 0;
        p = a->name; while (*p) nb[k++] = *p++;
        if (a->issuer[0]) {
            nb[k++] = ' '; nb[k++] = '(';
            p = a->issuer; while (*p) nb[k++] = *p++;
            nb[k++] = ')';
        }
        if (a->demo) { const char *dm = " DEMO"; while (*dm) nb[k++] = *dm++; }
        nb[k] = 0;
        text2(gwin, 16, y + 5, 15, 0xffffff, nb);
        /* code, big, right side */
        u64 ctr = acct_ctr(a);
        u32 code = acct_code(a, ctr);
        char codeb[8]; fmt6(codeb, code);
        text2(gwin, 330, y + 4, 26, 0xffffff, codeb);
        /* type + remaining bar / HOTP counter */
        if (a->is_hotp) {
            char hb[32]; int h = 0;
            const char *q = "HOTP ctr=";
            while (*q) hb[h++] = *q++;
            fmt_u64(cb, a->ctr);
            q = cb; while (*q) hb[h++] = *q++;
            hb[h] = 0;
            text2(gwin, 16, y + 26, 13, 0x9fb6c2, hb);
        } else {
            int rem = totp_remain();
            char tb[16]; int t = 0;
            fmt_u64(cb, (u64)rem);
            const char *q = cb; while (*q) tb[t++] = *q++;
            tb[t++] = 's'; tb[t] = 0;
            text2(gwin, 144, y + 26, 13, 0x9fb6c2, tb);
        }
    }
    /* buttons */
    struct { const char *l; int kind, x, w; } btns[] = {
        { "Add", A_ADD_OPEN, 16, 100 },
        { "Delete", A_DEL, 132, 100 },
        { "Next (HOTP)", A_HOTP_NEXT, 248, 130 },
    };
    for (unsigned i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        text_c(btns[i].x, BTN_Y + 11, btns[i].w, 16, 0xffffff, btns[i].l);
    }
    text2(gwin, 16, 392, 12, 0x8a97a3,
        "Secrets plain in /AUTH.CFG - local disk only, never uploaded");
}

static void draw_field_rects(int x, int y, int focused) {
    fill_rect(x, y + 20, 448, 36, focused ? 0x1f7a4d : 0x2b3644);
    fill_rect(x + 2, y + 22, 444, 32, 0x0d141b);
}
static void draw_field_text(int x, int y, const char *label, const char *val, int focused) {
    text2(gwin, x, y, 14, 0x9fb6c2, label);
    if (val[0]) text2(gwin, x + 10, y + 28, 18, 0xffffff, val);
    else text2(gwin, x + 10, y + 28, 14, 0x5a6a78, focused ? "_" : "");
}

static void draw_add_rects(void) {
    draw_field_rects(16, 48, f_focus == 0);
    draw_field_rects(16, 116, f_focus == 1);
    draw_field_rects(16, 184, f_focus == 2);
    /* type toggle */
    fill_rect(16, 296, 100, 36, !f_is_hotp ? 0x1f7a4d : 0x2b3644);
    fill_rect(132, 296, 100, 36, f_is_hotp ? 0x1f7a4d : 0x2b3644);
    /* save / cancel */
    fill_rect(248, 296, 100, 36, 0x1f7a4d);
    fill_rect(364, 296, 100, 36, 0x2b3644);
}
static void draw_add_text(void) {
    text2(gwin, 16, 10, 18, 0xffffff, "Add account");
    draw_field_text(16, 48, "Name", f_name, f_focus == 0);
    draw_field_text(16, 116, "Issuer (optional)", f_issuer, f_focus == 1);
    draw_field_text(16, 184, "Secret (base32)", f_secret, f_focus == 2);
    text2(gwin, 16, 252, 13, 0x9fb6c2, "e.g. JBSWY3DPEHPK3PXP - letters A-Z, digits 2-7");
    /* type toggle */
    text2(gwin, 16, 276, 14, 0x9fb6c2, "Type");
    text_c(16, 305, 100, 16, 0xffffff, "TOTP");
    text_c(132, 305, 100, 16, 0xffffff, "HOTP");
    /* save / cancel */
    text_c(248, 305, 100, 16, 0xffffff, "Save");
    text_c(364, 305, 100, 16, 0xffffff, "Cancel");
    if (f_err[0]) text2(gwin, 16, 344, 15, 0xe05a5a, f_err);
    text2(gwin, 16, 392, 12, 0x8a97a3,
        "Secrets plain in /AUTH.CFG - local disk only, never uploaded");
}

static void draw_rects(void) {
    fill_rect(0, 0, WW, WH - 24, 0x1a222c);
    if (view == 0) draw_list_rects();
    else draw_add_rects();
}
static void draw_text(void) {
    if (view == 0) draw_list_text();
    else draw_add_text();
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- hit testing ---- */
static int hit(int mx, int my, int *kind, int *param) {
    if (view == 1) {
        /* fields */
        if (my >= 68 && my < 104) { *kind = A_ADD_FOCUS; *param = 0; return 1; }
        if (my >= 136 && my < 172) { *kind = A_ADD_FOCUS; *param = 1; return 1; }
        if (my >= 204 && my < 240) { *kind = A_ADD_FOCUS; *param = 2; return 1; }
        if (my >= 296 && my < 332) {
            if (mx >= 16 && mx < 116) { *kind = A_ADD_TYPE; *param = 0; return 1; }
            if (mx >= 132 && mx < 232) { *kind = A_ADD_TYPE; *param = 1; return 1; }
            if (mx >= 248 && mx < 348) { *kind = A_ADD_SAVE; *param = 0; return 1; }
            if (mx >= 364 && mx < 464) { *kind = A_ADD_CANCEL; *param = 0; return 1; }
        }
        return 0;
    }
    /* list view: rows */
    if (my >= ROW_Y0 && my < ROW_Y0 + ROWS_VIS * ROW_H) {
        int r = (my - ROW_Y0) / ROW_H;
        int idx = scroll + r;
        if (idx < nacct) {
            /* a click anywhere on the row selects it (kind 100 =
               select-by-index, param = account index) */
            *kind = 100; *param = idx;
            return 1;
        }
        return 0;
    }
    if (my >= BTN_Y && my < BTN_Y + 40) {
        if (mx >= 16 && mx < 116) { *kind = A_ADD_OPEN; *param = 0; return 1; }
        if (mx >= 132 && mx < 232) { *kind = A_DEL; *param = 0; return 1; }
        if (mx >= 248 && mx < 378) { *kind = A_HOTP_NEXT; *param = 0; return 1; }
    }
    return 0;
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_D 4
#define KC_N 14
#define KC_Z 26
#define KC_1 27
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_TAB 40
#define KC_SPACE 41
#define KC_UP 69
#define KC_DOWN 68
#define KC_DELETE 70

static void type_key(u32 code, u32 mods) {
    /* map a physical key to a typed char for the add form.
       Letters: unshifted -> lowercase, shift (mods&2) -> uppercase
       (natural keyboard); the secret field forces uppercase
       (base32 canonical). Digits and space are shift-insensitive. */
    char ch = 0;
    if (code >= KC_A && code <= KC_Z) {
        ch = (char)('a' + code - KC_A);
        if (mods & 2) ch = (char)(ch - 'a' + 'A');
        if (f_focus == 2) ch = (char)('A' + code - KC_A);  /* secret: always uppercase */
    } else if (code >= KC_1 && code <= KC_1 + 8) {
        ch = (char)('1' + code - KC_1);
    } else if (code == KC_0) {
        ch = '0';
    } else if (code == KC_SPACE) {
        ch = ' ';
    }
    if (ch) do_action(A_TYPE_CHAR, ch);
}

static void on_key(u32 code, u32 mods) {
    if (view == 1) {
        if (code == KC_ESC) { do_action(A_ADD_CANCEL, 0); return; }
        if (code == KC_ENTER) { do_action(A_ADD_SAVE, 0); return; }
        if (code == KC_TAB) { do_action(A_ADD_FOCUS, (f_focus + 1) % 3); return; }
        if (code == KC_BACKSPACE) { do_action(A_TYPE_BS, 0); return; }
        type_key(code, mods);
        return;
    }
    /* list view */
    if (code == KC_ESC) { /* closes via the window loop (ev 5 / r<0 path) */ return; }
    if (code == KC_UP) { do_action(A_SEL_UP, 0); return; }
    if (code == KC_DOWN) { do_action(A_SEL_DOWN, 0); return; }
    if (code == KC_A) { do_action(A_ADD_OPEN, 0); return; }
    if (code == KC_D || code == KC_DELETE) { do_action(A_DEL, 0); return; }
    if (code == KC_N) { do_action(A_HOTP_NEXT, 0); return; }
}

/* ---- self-test typing helper: types a literal string through on_key,
   with shift exactly where the string has capitals (natural keyboard). ---- */
static void st_type(const char *s) {
    for (int i = 0; s[i]; i++) {
        int ch = s[i];
        u32 kc; int mods = 0;
        if (ch >= 'A' && ch <= 'Z') { kc = (u32)(KC_A + (ch - 'A')); mods = 2; }
        else if (ch >= 'a' && ch <= 'z') { kc = (u32)(KC_A + (ch - 'a')); mods = 0; }
        else if (ch >= '1' && ch <= '9') { kc = (u32)(KC_1 + (ch - '1')); mods = 0; }
        else if (ch == '0') { kc = (u32)KC_0; mods = 0; }
        else continue;
        on_key(kc, (u32)mods);
    }
}

/* ---- self-test: drives do_action / pure logic exactly like input ---- */
static int st_total, st_pass;
static void st_fail(const char *name) {
    char b[64]; int n = 0;
    const char *p = "AUTH-SELFTEST FAIL "; while (*p) b[n++] = *p++;
    while (*name) b[n++] = *name++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void st_ok(const char *name, int cond) {
    st_total++;
    if (cond) st_pass++;
    else st_fail(name);
}
static int bytes_eq(const u8 *a, const u8 *b, int n) {
    for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}

static void selftest(void) {
    st_total = 0; st_pass = 0;
    in_selftest = 1;
    /* snapshot live state; the test runs on a clean slate and restores
       the startup state at the end (B-3 lesson: selftest must not
       pollute the first user interaction). */
    int sv_nacct = nacct, sv_sel = sel, sv_view = view, sv_scroll = scroll;
    nacct = 0; sel = 0; view = 0; scroll = 0;

    /* RFC 4648 Base32 decode vectors */
    {
        u8 out[16]; int n;
        n = b32_decode("MY======", out, 16); st_ok("b32-f", n == 1 && out[0] == 'f');
        n = b32_decode("MZXQ====", out, 16); st_ok("b32-fo", n == 2 && bytes_eq(out, (const u8 *)"fo", 2));
        n = b32_decode("MZXW6===", out, 16); st_ok("b32-foo", n == 3 && bytes_eq(out, (const u8 *)"foo", 3));
        n = b32_decode("MZXW6YQ=", out, 16); st_ok("b32-foob", n == 4 && bytes_eq(out, (const u8 *)"foob", 4));
        n = b32_decode("MZXW6YTB", out, 16); st_ok("b32-fooba", n == 5 && bytes_eq(out, (const u8 *)"fooba", 5));
        n = b32_decode("MZXW6YTBOI======", out, 16); st_ok("b32-foobar", n == 6 && bytes_eq(out, (const u8 *)"foobar", 6));
        n = b32_decode("JBSWY3DPEHPK3PXP", out, 16);
        st_ok("b32-demo-key", n == 10 && bytes_eq(out, (const u8 *)"Hello!\xde\xad\xbe\xef", 10));
        st_ok("b32-bad-char", b32_decode("MFRG!AAA", out, 16) == -1);
        st_ok("b32-empty", b32_decode("", out, 16) == 0);
    }
    /* RFC 6238 Appendix B, SHA-1, 8-digit TOTP.
       Secret = ASCII "12345678901234567890". */
    {
        static const char *sec = "12345678901234567890";
        static const u64 times[6] = { 59ULL, 1111111109ULL, 1111111111ULL,
            1234567890ULL, 2000000000ULL, 20000000000ULL };
        static const char *want[6] = { "94287082", "07081804", "14050471",
            "89005924", "69279037", "65353130" };
        for (int i = 0; i < 6; i++) {
            char got[9];
            fmt8(got, hotp_code((const u8 *)sec, 20, times[i] / 30, 8));
            char nm[16]; int k = 0;
            const char *p = "totp-"; while (*p) nm[k++] = *p++;
            nm[k++] = (char)('0' + i); nm[k] = 0;
            st_ok(nm, seq_eq(got, want[i]));
        }
        st_ok("totp-ctr", 1111111109ULL / 30 == 37037036ULL);
    }
    /* RFC 4226 Appendix D, HOTP 6-digit, counters 0-9. */
    {
        static const char *sec = "12345678901234567890";
        static const char *want[10] = { "755224", "287082", "359152", "969429",
            "338314", "254676", "287922", "162583", "399871", "520489" };
        for (int i = 0; i < 10; i++) {
            char got[7];
            fmt6(got, hotp_code((const u8 *)sec, 20, (u64)i, 6));
            char nm[16]; int k = 0;
            const char *p = "hotp-"; while (*p) nm[k++] = *p++;
            nm[k++] = (char)('0' + i); nm[k] = 0;
            st_ok(nm, seq_eq(got, want[i]));
        }
    }
    /* add / delete / HOTP-next through the real action path */
    {
        do_action(A_ADD_OPEN, 0);
        st_ok("add-open", view == 1);
        /* type "Test" / "ACME" / "JBSWY3DPEHPK3PXP" through on_key */
        st_type("Test");
        st_ok("add-name-type", seq_eq(f_name, "Test"));
        do_action(A_ADD_FOCUS, 1);
        st_type("ACME");
        st_ok("add-issuer-type", seq_eq(f_issuer, "ACME"));
        do_action(A_ADD_FOCUS, 2);
        st_type("JBSWY3DPEHPK3PXP");
        st_ok("add-secret-type", seq_eq(f_secret, "JBSWY3DPEHPK3PXP"));
        do_action(A_ADD_SAVE, 0);
        st_ok("add-save", view == 0 && nacct == 1 && seq_eq(accts[0].name, "Test"));
        /* duplicate name is refused */
        do_action(A_ADD_OPEN, 0);
        st_type("Test");
        do_action(A_ADD_FOCUS, 2);
        st_type("JBSWY3DPEHPK3PXP");
        do_action(A_ADD_SAVE, 0);
        st_ok("add-dup-refused", view == 1 && nacct == 1);
        do_action(A_ADD_CANCEL, 0);
        /* bad base32 is refused */
        do_action(A_ADD_OPEN, 0);
        st_type("Test");
        do_action(A_ADD_FOCUS, 2);
        st_type("NOT");
        /* '!' is not a typeable key; feed the bad char directly */
        do_action(A_TYPE_CHAR, '!');
        do_action(A_ADD_SAVE, 0);
        st_ok("add-badbase32-refused", view == 1 && nacct == 1 && seq_eq(f_err, "bad base32 key"));
        do_action(A_ADD_CANCEL, 0);
        /* HOTP account + Next advances the counter through the action path */
        do_action(A_ADD_OPEN, 0);
        st_type("Hotp");
        do_action(A_ADD_FOCUS, 2);
        st_type("JBSWY3DPEHPK3PXP");
        do_action(A_ADD_TYPE, 1);
        do_action(A_ADD_SAVE, 0);
        st_ok("add-hotp", nacct == 2 && accts[1].is_hotp == 1 && accts[1].ctr == 0);
        do_action(A_HOTP_NEXT, 0);
        st_ok("hotp-next", accts[1].ctr == 1);
        /* delete removes the selected account */
        do_action(100, 0);   /* select Test */
        do_action(A_DEL, 0);
        st_ok("del-one", nacct == 1 && seq_eq(accts[0].name, "Hotp"));
        do_action(A_DEL, 0);
        st_ok("del-all", nacct == 0);
    }
    /* serialize / parse round-trip through the real format functions */
    {
        do_action(A_ADD_OPEN, 0);
        st_type("Test");
        do_action(A_ADD_FOCUS, 1);
        st_type("ACME");
        do_action(A_ADD_FOCUS, 2);
        st_type("JBSWY3DPEHPK3PXP");
        do_action(A_ADD_TYPE, 1);
        do_action(A_ADD_SAVE, 0);
        /* set a counter, then round-trip */
        accts[0].ctr = 7;
        static char buf[2048];
        int len = accounts_text(buf, sizeof(buf));
        st_ok("ser-len", len > 0);
        struct acct back[2];
        int bad = -1;
        int n = parse_accounts(buf, back, 2, &bad);
        st_ok("parse-rt", n == 1 && bad == 0 && seq_eq(back[0].name, "Test") &&
            seq_eq(back[0].issuer, "ACME") && back[0].is_hotp == 1 &&
            back[0].ctr == 7 && seq_eq(back[0].secret, "JBSWY3DPEHPK3PXP"));
        /* malformed lines are skipped, not fatal */
        int n2 = parse_accounts("junk-no-pipes\nTest|ACME|TOTP|JBSWY3DPEHPK3PXP|0\nBad|ACME|TOTP|NO!BAD|0\n", back, 2, &bad);
        st_ok("parse-bad-lines", n2 == 1 && bad == 2);
        /* restore the clean slate */
        nacct = 0; sel = 0; scroll = 0; view = 0;
    }
    /* keyboard regression (B-2 lesson): typing a letter in the add form
       must not trigger list-view shortcuts */
    {
        do_action(A_ADD_OPEN, 0);
        on_key(KC_A + ('J' - 'A'), 0);
        st_ok("key-letter-no-shortcut", view == 1 && f_secret[0] == 0 && f_name[0] == 'j');
        do_action(A_ADD_CANCEL, 0);
    }
    /* restore the startup state */
    nacct = sv_nacct; sel = sv_sel; view = sv_view; scroll = sv_scroll;
    f_name[0] = 0; f_issuer[0] = 0; f_secret[0] = 0; f_err[0] = 0;
    last_code_sel = -1;
    in_selftest = 0;
    /* summary line, one write */
    char b[48]; int n = 0;
    const char *pre = "AUTH-SELFTEST ";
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
    puts1("AUTH start\n");
    selftest();
    load_accounts();
    /* print RTC once so the smoke harness can derive the TOTP counter */
    {
        u32 tm[6]; rtc_now(tm);
        char b[48]; int n = 0;
        const char *p = "AUTH rtc ";
        while (*p) b[n++] = *p++;
        fmt_ymd(b + n, tm[0], (int)tm[1], (int)tm[2]);
        while (b[n]) n++;
        b[n++] = ' '; fmt_hms(b + n, (int)tm[3], (int)tm[4], (int)tm[5]); n += 8;
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    int win = gui_open("Authenticator", 400, 100, WW, WH);
    if (win < 0) { puts1("AUTH nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH - 24) != 0) puts1("AUTH canvas fail\n");
    draw_all();
    puts1("AUTH-OK window open\n");
    maybe_print_code();
    u32 ev[4];
    i64 last_utc_sec = -1;
    for (;;) {
        int r = evwait(win, ev, 10);   /* 100 ms tick: TOTP step + repaint */
        if (r < 0 || r == 5) {
            /* DIAG (B-4 smoke): report the loop-break reason. Kept in
               the shipped app: one line, only on exit. */
            char db[40]; int dn = 0;
            const char *pp = "AUTH break r="; while (*pp) db[dn++] = *pp++;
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
        maybe_print_code();
        i64 utc = utc_epoch_now();
        /* Layered drawing (logs round): text2 draws straight to the
           framebuffer and is NOT part of the kernel canvas copy, so a
           canvas_show recomposite wipes every text pixel. The 1 s TOTP
           tick redraw used to mask this (duty-cycle), but expose must
           repaint the text layer -- only the text layer: canvas_show
           triggers render_all which re-arms ev_expose, so a full
           redraw on expose loops forever (smoke probe 3 caught this
           app in the same 12/12 r=1 spin). text2 alone does not
           trigger render_all, so draw_text() on expose is safe. */
        int need = acted || utc != last_utc_sec;
        if (need) {
            last_utc_sec = utc;
            draw_all();
        } else if (r == 1) {
            draw_text();
        }
    }
    gui_close(win);
    puts1("AUTH closed\n");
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
