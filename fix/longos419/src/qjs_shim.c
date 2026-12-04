/* qjs_shim.c — the libc surface QuickJS + musl libm need, on Alex OS.
 *
 * Provides: the malloc family (16-byte size header over kmalloc),
 * string/memory helpers not already in lib.c, a compact snprintf
 * family (+printf straight to the serial log), strtod/strtol/atoi,
 * time (RTC epoch, UTC civil conversions), errno, abort, the 128-bit
 * division helpers libbf's limb math calls, and sqrt/lrint glue.
 * Kernel types only; the qjsinc headers declare the libc view. */
#include "types.h"
#include "memory.h"
#include "serial.h"
#include "libbf.h"

extern u64 rtc_epoch_now(void);
extern u64 sched_ticks_count(void);
extern void *memcpy(void *, const void *, u64);
extern void *memset(void *, int, u64);
extern int memcmp(const void *, const void *, u64);

int errno = 0;

/* ---------------- allocator ---------------- */
/* Layout: [u64 size][payload...]; header is 16 bytes so the payload
   keeps kmalloc's 16-byte alignment. */
/* o151 redzone: 32 bytes of 0xC3 after every JS-heap payload; free()
   verifies them, catching out-of-bounds writes that land just past a
   block (the block-header canary cannot see those). */
#define RZ 32
static void rz_fill(void *p, u64 n) {
    u8 *t = (u8 *)p + n;
    for (int i = 0; i < RZ; i++) t[i] = 0xC3;
}
static void rz_check(void *p, u64 n) {
    u8 *t = (u8 *)p + n;
    for (int i = 0; i < RZ; i++) {
        if (t[i] != 0xC3) {
            serial_text("[HEAP] redzone hit size="); serial_hex64(n);
            serial_text(" at="); serial_hex64((u64)i);
            serial_text(" val="); serial_hex64(t[i]); serial_text("\r\n");
            return;
        }
    }
}
void *malloc(u64 n) {
    if (n == 0) n = 1;
    u64 *h = (u64 *)kmalloc(n + 16 + RZ);
    if (!h) return 0;
    h[0] = n; h[1] = 0xA1105;
    rz_fill((void *)(h + 2), n);
    return (void *)(h + 2);
}
void free(void *p) {
    if (!p) return;
    /* o151 canary: the 0xA1105 header magic is written by malloc and
       never checked - check it now. A wrong magic or a wild size means
       some writer overflowed into this block's header; print and keep
       going so the serial log shows when it started. */
    u64 *h = (u64 *)p - 2;
    if (h[1] != 0xA1105 || h[0] > (256ull << 20)) {
        serial_text("[HEAP] corrupt block hdr size="); serial_hex64(h[0]);
        serial_text(" magic="); serial_hex64(h[1]); serial_text("\r\n");
    } else {
        rz_check(p, h[0]);
    }
    kfree(h);
}
u64 malloc_usable_size(void *p) {
    if (!p) return 0;
    return (u64)((u64 *)p - 2)[0];
}
void *calloc(u64 n, u64 sz) {
    u64 total = n * sz;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}
void *realloc(void *p, u64 n) {
    if (!p) return malloc(n);
    if (n == 0) { free(p); return 0; }
    u64 old = malloc_usable_size(p);
    if (n <= old) return p;
    void *np = malloc(n);
    if (!np) return 0;
    memcpy(np, p, old);
    free(p);
    return np;
}

/* ---------------- string / memory ---------------- */
void *memmove(void *d, const void *s, u64 n) {
    u8 *D = (u8 *)d; const u8 *S = (const u8 *)s;
    if (D == S) return d;
    if (D < S) { for (u64 i = 0; i < n; i++) D[i] = S[i]; }
    else { for (u64 i = n; i > 0; i--) D[i - 1] = S[i - 1]; }
    return d;
}
void *memchr(const void *s, int c, u64 n) {
    const u8 *S = (const u8 *)s;
    for (u64 i = 0; i < n; i++) if (S[i] == (u8)c) return (void *)(S + i);
    return 0;
}
u64 strlen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
u64 strnlen(const char *s, u64 max) { u64 n = 0; while (n < max && s[n]) n++; return n; }
char *strcpy(char *d, const char *s) { u64 i = 0; while ((d[i] = s[i])) i++; return d; }
char *strncpy(char *d, const char *s, u64 n) {
    u64 i = 0; for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
char *strncat(char *d, const char *s, u64 n) {
    u64 e = strlen(d), i = 0;
    for (; i < n && s[i]; i++) d[e + i] = s[i];
    d[e + i] = 0;
    return d;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}
int strncmp(const char *a, const char *b, u64 n) {
    for (u64 i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i]) return (u8)a[i] - (u8)b[i];
    }
    return 0;
}
char *strchr(const char *s, int c) {
    for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return 0; }
}
char *strrchr(const char *s, int c) {
    const char *last = 0;
    for (;; s++) { if (*s == (char)c) last = s; if (!*s) return (char *)last; }
}
char *strstr(const char *h, const char *n) {
    if (!*n) return (char *)h;
    for (; *h; h++) {
        u64 i = 0; while (n[i] && h[i] == n[i]) i++;
        if (!n[i]) return (char *)h;
    }
    return 0;
}
u64 strspn(const char *s, const char *set) {
    u64 n = 0;
    while (s[n]) { bool in = false; for (u64 j = 0; set[j]; j++) if (s[n] == set[j]) in = true; if (!in) break; n++; }
    return n;
}
u64 strcspn(const char *s, const char *set) {
    u64 n = 0;
    while (s[n]) { for (u64 j = 0; set[j]; j++) if (s[n] == set[j]) return n; n++; }
    return n;
}
char *strpbrk(const char *s, const char *set) {
    for (; *s; s++) for (u64 j = 0; set[j]; j++) if (*s == set[j]) return (char *)s;
    return 0;
}
char *strdup(const char *s) {
    u64 n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
char *strerror(int e) { (void)e; return (char *)"error"; }

/* ---------------- stdio: formatting ---------------- */
typedef struct { char *buf; u64 cap; u64 len; } out_t;
static void out_ch(out_t *o, char c) {
    if (o->buf && o->cap && o->len < o->cap - 1) o->buf[o->len] = c;
    o->len++;
}
static void out_str(out_t *o, const char *s) { while (*s) out_ch(o, *s++); }
static void out_rep(out_t *o, char c, int n) { while (n-- > 0) out_ch(o, c); }
static int fmt_u64(out_t *o, u64 v, int base, int upper, int width, int zpad, int left, int prec) {
    char tmp[24]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v) { int d = (int)(v % (u64)base); tmp[n++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10); v /= (u64)base; }
    while (n < prec) tmp[n++] = '0';
    int total = n < width ? width : n;
    if (!left) out_rep(o, zpad ? '0' : ' ', total - n);
    for (int i = n - 1; i >= 0; i--) out_ch(o, tmp[i]);
    if (left) out_rep(o, ' ', total - n);
    return total;
}
static int fmt_i64(out_t *o, long v, int width, int zpad, int left, int plus, int space) {
    if (v < 0) { out_ch(o, '-'); return 1 + fmt_u64(o, (u64)(-(v + 1)) + 1, 10, 0, width > 0 ? width - 1 : 0, zpad, left, -1); }
    if (plus) { out_ch(o, '+'); return 1 + fmt_u64(o, (u64)v, 10, 0, width > 0 ? width - 1 : 0, zpad, left, -1); }
    if (space) { out_ch(o, ' '); return 1 + fmt_u64(o, (u64)v, 10, 0, width > 0 ? width - 1 : 0, zpad, left, -1); }
    return fmt_u64(o, (u64)v, 10, 0, width, zpad, left, -1);
}
/* ---------------- float formatting / parsing via libbf ----------------
 * QuickJS's dtoa (js_ecvt/js_fcvt) is built on libc snprintf("%.*e"/"%.*f")
 * plus a strtod round-trip check, so both must be CORRECTLY ROUNDED or
 * every non-integer double prints garbage. libbf (already linked for the
 * engine) provides exact decimal conversion both ways; fesetround is
 * real (stored mode + SSE/x87 rounding bits) because QuickJS's
 * CONFIG_PRINTF_RNDN tie-breaking dance depends on it. */
static bf_context_t qbf_ctx;
static bool qbf_ready;
static void *qbf_realloc(void *opaque, void *ptr, u64 size) {
    (void)opaque;
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return 0; }
    return realloc(ptr, size);
}
static bf_context_t *qbf(void) {
    if (!qbf_ready) { bf_context_init(&qbf_ctx, qbf_realloc, 0); qbf_ready = true; }
    return &qbf_ctx;
}
static int qbf_rnd_mode; /* FE_* of qjsinc/fenv.h; 0 = FE_TONEAREST */
int fesetround(int m) {
    qbf_rnd_mode = m;
    unsigned int rc = (unsigned int)m & 3u; /* FE values match MXCSR/x87 RC encoding */
    unsigned int mx;
    __asm__ volatile ("stmxcsr %0" : "=m"(mx));
    mx = (mx & ~(3u << 13)) | (rc << 13);
    __asm__ volatile ("ldmxcsr %0" : : "m"(mx));
    unsigned short cw;
    __asm__ volatile ("fnstcw %0" : "=m"(cw));
    cw = (unsigned short)((cw & ~(3u << 10)) | (unsigned short)(rc << 10));
    __asm__ volatile ("fldcw %0" : : "m"(cw));
    return 0;
}
int fegetround(void) { return qbf_rnd_mode; }
static bf_flags_t qbf_rnd(void) {
    switch (qbf_rnd_mode) {
    case 1: return BF_RNDD; /* FE_DOWNWARD */
    case 2: return BF_RNDU; /* FE_UPWARD */
    case 3: return BF_RNDZ; /* FE_TOWARDZERO */
    default: return BF_RNDN;
    }
}
/* bf_ftoa scratch: returns a shim-malloc'd string (free with free()). */
static char *qbf_ftoa(const bf_t *a, limb_t prec, bf_flags_t fmt) {
    u64 len = 0;
    return bf_ftoa(&len, a, 10, prec, fmt | (bf_flags_t)qbf_rnd());
}
/* Parse a bf_ftoa FORCE_EXP string "[-]d[.ddd]e[-]X" into sign, digit
   string (no dot) and decimal exponent. dig must hold 1200 bytes. */
static int qbf_split_exp(const char *s, char *dig, int *pexp, bool *pneg) {
    int nd = 0;
    *pneg = false;
    if (*s == '-') { *pneg = true; s++; } else if (*s == '+') s++;
    for (; *s && *s != 'e' && *s != 'E'; s++) {
        if (*s == '.') continue;
        if (*s >= '0' && *s <= '9' && nd < 1100) dig[nd++] = *s;
    }
    dig[nd] = 0;
    int e = 0; bool en = false;
    if (*s == 'e' || *s == 'E') {
        s++;
        if (*s == '-') { en = true; s++; } else if (*s == '+') s++;
        for (; *s >= '0' && *s <= '9'; s++) e = e * 10 + (*s - '0');
    }
    *pexp = en ? -e : e;
    return nd;
}
static int fmt_f64(out_t *o, double v, int prec, int width, int zpad, int left, int plus, int space, int alt, char mode) {
    union { double f; u64 i; } u; u.f = v;
    bool neg = (u.i >> 63) != 0;
    int bexp = (int)((u.i >> 52) & 0x7FF);
    char body[1300]; int bl = 0; /* rendered number without width padding */
    if (bexp == 0x7FF) {
        const char *w = (u.i & 0xFFFFFFFFFFFFFULL) ? "nan" : "inf";
        if (neg) body[bl++] = '-'; else if (plus) body[bl++] = '+'; else if (space) body[bl++] = ' ';
        for (const char *p = w; *p; p++) body[bl++] = *p;
        body[bl] = 0;
        int pad = width - bl;
        if (!left) out_rep(o, ' ', pad > 0 ? pad : 0);
        out_str(o, body);
        if (left) out_rep(o, ' ', pad > 0 ? pad : 0);
        return bl + (pad > 0 ? pad : 0);
    }
    if (neg) body[bl++] = '-'; else if (plus) body[bl++] = '+'; else if (space) body[bl++] = ' ';
    bf_t a; bf_init(qbf(), &a); bf_set_float64(&a, v);
    if (mode == 'f') {
        if (prec < 0) prec = 6;
        char *s = qbf_ftoa(&a, (limb_t)prec, BF_FTOA_FORMAT_FRAC);
        if (s) {
            const char *p = s; if (*p == '-') p++; /* sign already emitted */
            for (; *p && bl < 1250; p++) body[bl++] = *p;
            free(s);
        }
    } else if (mode == 'e') {
        if (prec < 0) prec = 6;
        char *s = qbf_ftoa(&a, (limb_t)(prec + 1), BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP);
        if (s) {
            static char dig[1200]; int e10 = 0; bool sn = false;
            int nd = qbf_split_exp(s, dig, &e10, &sn);
            free(s);
            body[bl++] = nd > 0 ? dig[0] : '0';
            if (prec > 0 || alt) {
                body[bl++] = '.';
                for (int i = 0; i < prec; i++) body[bl++] = (1 + i < nd) ? dig[1 + i] : '0';
            }
            body[bl++] = 'e';
            body[bl++] = e10 < 0 ? '-' : '+';
            int ae = e10 < 0 ? -e10 : e10;
            if (ae >= 100) body[bl++] = (char)('0' + ae / 100);
            body[bl++] = (char)('0' + (ae / 10) % 10);
            body[bl++] = (char)('0' + ae % 10);
        }
    } else { /* 'g' */
        int P = prec < 0 ? 6 : (prec == 0 ? 1 : prec);
        char *s = qbf_ftoa(&a, (limb_t)P, BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP);
        if (s) {
            static char dig[1200]; int e10 = 0; bool sn = false;
            int nd = qbf_split_exp(s, dig, &e10, &sn);
            free(s);
            if (nd == 0) { dig[0] = '0'; nd = 1; }
            while (nd < P) dig[nd++] = '0'; /* bf strips? keep P sig digits */
            dig[nd] = 0;
            if (e10 < -4 || e10 >= P) {
                /* scientific, fraction = P-1 digits, strip trailing zeros */
                int last = P - 1;
                if (!alt) { while (last > 0 && dig[last] == '0') last--; }
                body[bl++] = dig[0];
                if (last > 0 || alt) {
                    body[bl++] = '.';
                    for (int i = 1; i <= last; i++) body[bl++] = dig[i];
                }
                body[bl++] = 'e';
                body[bl++] = e10 < 0 ? '-' : '+';
                int ae = e10 < 0 ? -e10 : e10;
                if (ae >= 100) body[bl++] = (char)('0' + ae / 100);
                body[bl++] = (char)('0' + (ae / 10) % 10);
                body[bl++] = (char)('0' + ae % 10);
            } else if (e10 >= 0) {
                for (int i = 0; i <= e10; i++) body[bl++] = dig[i];
                int last = P - 1;
                if (!alt) { while (last > e10 && dig[last] == '0') last--; }
                if (last > e10 || alt) {
                    body[bl++] = '.';
                    for (int i = e10 + 1; i <= last; i++) body[bl++] = dig[i];
                }
            } else {
                body[bl++] = '0';
                int last = P - 1;
                if (!alt) { while (last > 0 && dig[last] == '0') last--; }
                body[bl++] = '.';
                for (int i = 0; i < -e10 - 1; i++) body[bl++] = '0';
                for (int i = 0; i <= last; i++) body[bl++] = dig[i];
            }
        }
    }
    bf_delete(&a);
    body[bl] = 0;
    int pad = width - bl;
    if (pad < 0) pad = 0;
    if (!left && zpad) {
        /* zero padding goes after the sign */
        int signlen = (bl > 0 && (body[0] == '-' || body[0] == '+' || body[0] == ' ')) ? 1 : 0;
        if (signlen) { char sc = body[0]; out_ch(o, sc); out_rep(o, '0', pad); out_str(o, body + 1); }
        else { out_rep(o, '0', pad); out_str(o, body); }
        if (left) out_rep(o, ' ', pad);
    } else {
        if (!left) out_rep(o, ' ', pad);
        out_str(o, body);
        if (left) out_rep(o, ' ', pad);
    }
    return bl + pad;
}
typedef unsigned long va_dummy_t;
extern double pow(double, double);

static int qvsnprintf(char *buf, u64 cap, const char *fmt, __builtin_va_list ap) {
    out_t o; o.buf = buf; o.cap = cap; o.len = 0;
    for (const char *f = fmt; *f; f++) {
        if (*f != '%') { out_ch(&o, *f); continue; }
        f++;
        int left = 0, zpad = 0, plus = 0, space = 0, alt = 0;
        while (*f == '-' || *f == '0' || *f == '+' || *f == ' ' || *f == '#') {
            if (*f == '-') left = 1; else if (*f == '0') zpad = 1;
            else if (*f == '+') plus = 1; else if (*f == ' ') space = 1; else alt = 1;
            f++;
        }
        int width = 0;
        if (*f == '*') { width = __builtin_va_arg(ap, int); f++; }
        else while (*f >= '0' && *f <= '9') { width = width * 10 + (*f - '0'); f++; }
        int prec = -1;
        if (*f == '.') {
            f++;
            if (*f == '*') { prec = __builtin_va_arg(ap, int); f++; }
            else { prec = 0; while (*f >= '0' && *f <= '9') { prec = prec * 10 + (*f - '0'); f++; } }
        }
        int lm = 0; /* 0=int 1=long 2=llong 3=size_t */
        if (*f == 'l') { lm = 1; f++; if (*f == 'l') { lm = 2; f++; } }
        else if (*f == 'z') { lm = 3; f++; }
        else if (*f == 'h') { f++; if (*f == 'h') f++; }
        else if (*f == 't') { lm = 2; f++; }
        else if (*f == 'j') { lm = 2; f++; }
        char c = *f;
        switch (c) {
        case 'd': case 'i': {
            long v = (lm == 2) ? __builtin_va_arg(ap, long) :
                     (lm >= 1) ? __builtin_va_arg(ap, long) : __builtin_va_arg(ap, int);
            fmt_i64(&o, v, width, zpad, left, plus, space);
            break; }
        case 'u': case 'x': case 'X': case 'o': {
            u64 v = (lm == 2) ? __builtin_va_arg(ap, u64) :
                    (lm >= 1) ? __builtin_va_arg(ap, unsigned long) : __builtin_va_arg(ap, unsigned int);
            if (alt && c != 'u' && v) { out_ch(&o, '0'); if (c != 'o') out_ch(&o, c); }
            fmt_u64(&o, v, c == 'u' ? 10 : (c == 'o' ? 8 : 16), c == 'X', width, zpad, left, prec);
            break; }
        case 'p': {
            void *p = __builtin_va_arg(ap, void *);
            out_str(&o, "0x");
            fmt_u64(&o, (u64)p, 16, 0, 0, 0, 0, -1);
            break; }
        case 'c': {
            char ch = (char)__builtin_va_arg(ap, int);
            if (!left) out_rep(&o, ' ', width - 1);
            out_ch(&o, ch);
            if (left) out_rep(&o, ' ', width - 1);
            break; }
        case 's': {
            const char *s = __builtin_va_arg(ap, const char *);
            if (!s) s = "(null)";
            u64 n = strlen(s);
            if (prec >= 0 && (u64)prec < n) n = (u64)prec;
            if (!left) out_rep(&o, ' ', (int)n < width ? width - (int)n : 0);
            for (u64 i = 0; i < n; i++) out_ch(&o, s[i]);
            if (left) out_rep(&o, ' ', (int)n < width ? width - (int)n : 0);
            break; }
        case 'f': case 'e': case 'g': case 'E': case 'G': {
            double v = __builtin_va_arg(ap, double);
            fmt_f64(&o, v, prec, width, zpad, left, plus, space, alt, (c == 'e' || c == 'E') ? 'e' : (c == 'f' ? 'f' : 'g'));
            break; }
        case '%': out_ch(&o, '%'); break;
        case 'n': { int *np = __builtin_va_arg(ap, int *); if (np) *np = (int)o.len; break; }
        default: out_ch(&o, '%'); if (c) out_ch(&o, c); break;
        }
    }
    if (buf && cap) buf[o.len < cap ? o.len : cap - 1] = 0;
    return (int)o.len;
}
int vsnprintf(char *buf, u64 cap, const char *fmt, __builtin_va_list ap) { return qvsnprintf(buf, cap, fmt, ap); }
int snprintf(char *buf, u64 cap, const char *fmt, ...) {
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int r = qvsnprintf(buf, cap, fmt, ap);
    __builtin_va_end(ap);
    return r;
}
int vsprintf(char *buf, const char *fmt, __builtin_va_list ap) { return qvsnprintf(buf, 1ULL << 30, fmt, ap); }
int sprintf(char *buf, const char *fmt, ...) {
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int r = qvsnprintf(buf, 1ULL << 30, fmt, ap);
    __builtin_va_end(ap);
    return r;
}
/* printf family goes to the serial log (the kernel's console). */
struct QJS_FILE { int dummy; };
static struct QJS_FILE qjs_stdout_f, qjs_stderr_f, qjs_stdin_f;
struct QJS_FILE *stdout = &qjs_stdout_f;
struct QJS_FILE *stderr = &qjs_stderr_f;
struct QJS_FILE *stdin = &qjs_stdin_f;
int vfprintf(struct QJS_FILE *f, const char *fmt, __builtin_va_list ap) {
    (void)f;
    static char buf[2048];
    int r = qvsnprintf(buf, sizeof(buf), fmt, ap);
    serial_text(buf);
    return r;
}
int fprintf(struct QJS_FILE *f, const char *fmt, ...) {
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int r = vfprintf(f, fmt, ap);
    __builtin_va_end(ap);
    return r;
}
int printf(const char *fmt, ...) {
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int r = vfprintf(&qjs_stdout_f, fmt, ap);
    __builtin_va_end(ap);
    return r;
}
int fputc(int c, struct QJS_FILE *f) { (void)f; serial_putc((char)c); return c; }
int putc(int c, struct QJS_FILE *f) { return fputc(c, f); }
int putchar(int c) { serial_putc((char)c); return c; }
int fputs(const char *s, struct QJS_FILE *f) { (void)f; serial_text(s); return 0; }
int puts(const char *s) { serial_text(s); serial_putc('\n'); return 0; }
u64 fwrite(const void *p, u64 sz, u64 n, struct QJS_FILE *f) {
    (void)f;
    const char *c = (const char *)p;
    for (u64 i = 0; i < sz * n; i++) serial_putc(c[i]);
    return n;
}
u64 fread(void *p, u64 sz, u64 n, struct QJS_FILE *f) { (void)p; (void)sz; (void)f; return 0; }
int fflush(struct QJS_FILE *f) { (void)f; return 0; }

/* ---------------- stdlib numbers ---------------- */
void abort(void) {
    serial_text("[QJS] abort() called\r\n");
    for (;;) { __asm__ __volatile__("hlt"); }
}
void exit(int code) { (void)code; abort(); }
static bool is_space_c(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }
static bool is_digit_c(char c) { return c >= '0' && c <= '9'; }
long strtol(const char *s, char **end, int base) {
    while (is_space_c(*s)) s++;
    bool neg = false;
    if (*s == '-') { neg = true; s++; } else if (*s == '+') s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { s += 2; base = 16; }
    if (base == 0) base = (*s == '0') ? 8 : 10;
    unsigned long v = 0; bool any = false;
    for (;; s++) {
        int d;
        if (is_digit_c(*s)) d = *s - '0';
        else if (*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
        else break;
        if (d >= base) break;
        v = v * (unsigned long)base + (unsigned long)d;
        any = true;
    }
    if (end) *end = (char *)(any ? s : s - (neg ? 1 : 0));
    return neg ? -(long)v : (long)v;
}
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)strtol(s, end, base); }
long long strtoll(const char *s, char **end, int base) { return (long long)strtol(s, end, base); }
unsigned long long strtoull(const char *s, char **end, int base) { return (unsigned long long)strtol(s, end, base); }
int atoi(const char *s) { return (int)strtol(s, 0, 10); }
long atol(const char *s) { return strtol(s, 0, 10); }
long long atoll(const char *s) { return (long long)strtol(s, 0, 10); }
double strtod(const char *s, char **end) {
    const char *p = s;
    while (is_space_c(*p)) p++;
    bool neg = false;
    if (*p == '-') { neg = true; p++; } else if (*p == '+') p++;
    if ((p[0] == 'i' || p[0] == 'I') && (p[1] == 'n' || p[1] == 'N') && (p[2] == 'f' || p[2] == 'F')) {
        if (end) *end = (char *)(p + 3);
        union { double f; u64 i; } u; u.i = 0x7FF0000000000000ULL | (neg ? 0x8000000000000000ULL : 0);
        return u.f;
    }
    if ((p[0] == 'n' || p[0] == 'N') && (p[1] == 'a' || p[1] == 'A') && (p[2] == 'n' || p[2] == 'N')) {
        if (end) *end = (char *)(p + 3);
        union { double f; u64 i; } u; u.i = 0x7FF8000000000000ULL;
        return u.f;
    }
    double mant = 0; int digits = 0; long exp10 = 0; bool any = false;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        /* hex float: exact-ish via integer accumulation */
        p += 2;
        u64 hv = 0; int hd = 0; long bexp = 0;
        for (; ; p++) {
            int d;
            if (is_digit_c(*p)) d = *p - '0';
            else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
            else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
            else break;
            if (hd < 15) { hv = hv * 16 + (u64)d; hd++; } else bexp += 4;
            any = true;
        }
        if (*p == '.') {
            p++;
            for (; ; p++) {
                int d;
                if (is_digit_c(*p)) d = *p - '0';
                else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
                else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
                else break;
                bexp -= 4;
                if (hd < 15) { hv = hv * 16 + (u64)d; hd++; } else { /* dropped */ }
                any = true;
            }
        }
        if (*p == 'p' || *p == 'P') {
            p++;
            bool en = false; if (*p == '-') { en = true; p++; } else if (*p == '+') p++;
            long ev = 0; while (is_digit_c(*p)) { ev = ev * 10 + (*p - '0'); p++; }
            bexp += en ? -ev : ev;
        }
        double v = (double)hv;
        while (bexp > 0) { v *= 2.0; bexp--; }
        while (bexp < 0) { v /= 2.0; bexp++; }
        if (end) *end = (char *)p;
        return neg ? -v : v;
    }
    /* decimal: exact parse via libbf, correctly rounded to double */
    (void)any;
    {
        const char *num_start = s;
        while (is_space_c(*num_start)) num_start++;
        bf_t a; bf_init(qbf(), &a);
        const char *next = num_start;
        bf_atof2(&a, 0, num_start, &next, 10, BF_PREC_INF, BF_RNDN);
        bool got_digit = false;
        for (const char *q = num_start; q < next; q++) if (is_digit_c(*q)) { got_digit = true; break; }
        if (!got_digit) { bf_delete(&a); if (end) *end = (char *)s; return 0.0; }
        double v = 0;
        int fl = bf_get_float64(&a, &v, BF_RNDN);
        if (fl) errno = 34; /* ERANGE: over/underflow (value already inf/0/subnormal) */
        bf_delete(&a);
        if (end) *end = (char *)next;
        return v;
    }
}
float strtof(const char *s, char **end) { return (float)strtod(s, end); }
double atof(const char *s) { return strtod(s, 0); }
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }
void qsort(void *base, u64 n, u64 sz, int (*cmp)(const void *, const void *)) {
    /* simple in-place quicksort with insertion-sort finish */
    if (n < 2) return;
    u8 *b = (u8 *)base;
    /* stack of ranges */
    u64 lo[64], hi[64]; int sp = 0;
    lo[0] = 0; hi[0] = n - 1; sp = 1;
    u8 tmp[256];
    while (sp > 0) {
        sp--;
        u64 l = lo[sp], h = hi[sp];
        while (l < h) {
            u64 m = (l + h) / 2;
            /* median-of-three pivot into tmp-sized swaps via element swaps */
            #define SWAP(i, j) do { if ((i) != (j)) { u64 a1 = (i) * sz, a2 = (j) * sz; for (u64 k = 0; k < sz; k++) { u8 t = b[a1 + k]; b[a1 + k] = b[a2 + k]; b[a2 + k] = t; } } } while (0)
            if (cmp(b + m * sz, b + l * sz) < 0) SWAP(m, l);
            if (cmp(b + h * sz, b + m * sz) < 0) SWAP(h, m);
            if (cmp(b + m * sz, b + l * sz) < 0) SWAP(m, l);
            /* pivot = element at m; move it to h-1 style partition (Lomuto on pivot copy) */
            if (sz <= sizeof(tmp)) {
                memcpy(tmp, b + m * sz, sz);
                SWAP(m, h);
                u64 store = l;
                for (u64 i = l; i < h; i++) if (cmp(b + i * sz, tmp) < 0) { SWAP(i, store); store++; }
                SWAP(store, h);
                if (store - l < h - store && sp < 60) { lo[sp] = store + 1; hi[sp] = h; sp++; h = store > 0 ? store - 1 : l; if (store == 0) { l = h + 1; } }
                else if (sp < 60) { lo[sp] = l; hi[sp] = store > 0 ? store - 1 : l; sp++; l = store + 1; }
                else { l = h + 1; }
            } else {
                l = h + 1; /* oversized elements: give up (not used by QuickJS core) */
            }
            #undef SWAP
        }
    }
}
static u64 rand_state = 0x9E3779B97F4A7C15ULL;
void srand(unsigned seed) { rand_state = seed ? seed : 1; }
int rand(void) {
    rand_state ^= rand_state >> 12; rand_state ^= rand_state << 25; rand_state ^= rand_state >> 27;
    return (int)((rand_state * 0x2545F4914F6CDD1DULL) >> 33) & 0x7FFFFFFF;
}

/* ---------------- time ---------------- */
typedef long time_t;
struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    long tm_gmtoff;
    const char *tm_zone;
};
struct timeval { time_t tv_sec; long tv_usec; };
static void civil_from_days(long z, int *yy, int *mm, int *dd) {
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long y = (long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *dd = (int)(doy - (153 * mp + 2) / 5 + 1);
    *mm = (int)(mp < 10 ? mp + 3 : mp - 9);
    *yy = (int)(y + (*mm <= 2));
}
static long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + (unsigned)d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}
struct tm *gmtime_r(const time_t *tp, struct tm *out) {
    time_t t = *tp;
    long days = t / 86400;
    long rem = t % 86400;
    if (rem < 0) { rem += 86400; days--; }
    int y, m, d;
    civil_from_days(days, &y, &m, &d);
    out->tm_year = y - 1900;
    out->tm_mon = m - 1;
    out->tm_mday = d;
    out->tm_hour = (int)(rem / 3600);
    out->tm_min = (int)(rem % 3600 / 60);
    out->tm_sec = (int)(rem % 60);
    out->tm_wday = (int)((days + 4) % 7); if (out->tm_wday < 0) out->tm_wday += 7;
    out->tm_yday = (int)(days - days_from_civil(y, 1, 1));
    out->tm_isdst = 0;
    out->tm_gmtoff = 0;
    out->tm_zone = "UTC";
    return out;
}
struct tm *localtime_r(const time_t *tp, struct tm *out) { return gmtime_r(tp, out); }
static struct tm tm_static;
struct tm *gmtime(const time_t *tp) { return gmtime_r(tp, &tm_static); }
struct tm *localtime(const time_t *tp) { return gmtime_r(tp, &tm_static); }
time_t mktime(struct tm *tm) {
    long days = days_from_civil(tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday);
    return (time_t)(days * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec);
}
time_t time(time_t *t) {
    time_t v = (time_t)rtc_epoch_now();
    if (t) *t = v;
    return v;
}
int gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    if (tv) { tv->tv_sec = (time_t)rtc_epoch_now(); tv->tv_usec = (long)((sched_ticks_count() % 100) * 10000); }
    return 0;
}
struct timespec { long tv_sec; long tv_nsec; };
int clock_gettime(int clk, struct timespec *ts) {
    (void)clk;
    if (ts) { ts->tv_sec = (time_t)rtc_epoch_now(); ts->tv_nsec = (long)((sched_ticks_count() % 100) * 10000000); }
    return 0;
}
long clock(void) { return (long)(sched_ticks_count() * 10000); }
double difftime(time_t a, time_t b) { return (double)(a - b); }
u64 strftime(char *s, u64 max, const char *fmt, const struct tm *tm) {
    (void)tm;
    /* minimal: only used by Date toString paths in libc layers we don't ship */
    if (max) { u64 i = 0; while (fmt[i] && i < max - 1) { s[i] = fmt[i]; i++; } s[i] = 0; return i; }
    return 0;
}

/* ---------------- 128-bit division (compiler-rt surface) ---------------- */
typedef unsigned __int128 u128;
static void udivmod128(u128 n, u128 d, u128 *pq, u128 *pr) {
    if (d == 0) { if (pq) *pq = ~(u128)0; if (pr) *pr = n; return; }
    u128 q = 0, r = 0;
    for (int i = 127; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= (u128)1 << i; }
    }
    if (pq) *pq = q;
    if (pr) *pr = r;
}
u128 __udivti3(u128 n, u128 d) { u128 q; udivmod128(n, d, &q, 0); return q; }
u128 __umodti3(u128 n, u128 d) { u128 r; udivmod128(n, d, 0, &r); return r; }
typedef __int128 i128;
i128 __divti3(i128 n, i128 d) {
    bool neg = false;
    u128 un = (u128)n, ud = (u128)d;
    if (n < 0) { un = -un; neg = !neg; }
    if (d < 0) { ud = -ud; neg = !neg; }
    u128 q = __udivti3(un, ud);
    return neg ? -(i128)q : (i128)q;
}
i128 __modti3(i128 n, i128 d) {
    u128 un = (u128)n, ud = (u128)d;
    bool neg = false;
    if (n < 0) { un = -un; neg = true; }
    if (d < 0) ud = -ud;
    u128 r = __umodti3(un, ud);
    return neg ? -(i128)r : (i128)r;
}

/* ---------------- math glue not in the musl set ---------------- */
double sqrt(double x) {
    if (x < 0) { union { double f; u64 i; } u; u.i = 0x7FF8000000000000ULL; return u.f; }
    double r;
    __asm__ __volatile__("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
}
float sqrtf(float x) {
    float r;
    __asm__ __volatile__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
}
extern double rint(double);
extern double round(double);
long lrint(double x) { return (long)rint(x); }
long long llrint(double x) { return (long long)rint(x); }
long lround(double x) { return (long)round(x); }
long long llround(double x) { return (long long)round(x); }
