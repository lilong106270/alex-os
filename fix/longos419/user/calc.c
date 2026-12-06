/* calc: Alex OS native calculator (B-1). Freestanding GUI app on the
   native int 0x80 GUI syscalls (guiq/clock pattern). No SSE2 in user
   space, so no double anywhere: arithmetic is a home-grown decimal
   floating point (18 significant digits, unsigned __int128 mantissa)
   plus an i64 integer mode for HEX/OCT/BIN. Scientific functions are
   series evaluated in decimal. Startup runs a self-test through the
   real key-action path and prints CALC-SELFTEST on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;
typedef unsigned __int128 u128;
typedef __int128 i128;

static inline i64 sc1(u64 n, u64 a) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory"); return r;
}
static inline i64 sc2(u64 n, u64 a, u64 b) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b) : "memory"); return r;
}
static inline i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory"); return r;
}
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void puts1(const char *s) { sc3(1, 1, (u64)s, (u64)slen(s)); }

/* ---- 128-bit division helpers (no compiler-rt in the link) ---- */
static u128 udiv128(u128 a, u128 b) {
    if (b == 0) return ~(u128)0;
    if (a < b) return 0;
    u128 q = 0, r = 0;
    for (int i = 127; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1);
        if (r >= b) { r -= b; q |= (u128)1 << i; }
    }
    return q;
}
static u128 umod128(u128 a, u128 b) {
    if (b == 0) return a;
    if (a < b) return a;
    u128 r = 0;
    for (int i = 127; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1);
        if (r >= b) r -= b;
    }
    return r;
}
u128 __udivti3(u128 a, u128 b) { return udiv128(a, b); }
u128 __umodti3(u128 a, u128 b) { return umod128(a, b); }
i128 __divti3(i128 a, i128 b) {
    int neg = 0;
    u128 ua = (u128)a, ub = (u128)b;
    if (a < 0) { ua = -ua; neg = !neg; }
    if (b < 0) { ub = -ub; neg = !neg; }
    u128 q = udiv128(ua, ub);
    return neg ? -(i128)q : (i128)q;
}
i128 __modti3(i128 a, i128 b) {
    int neg = 0;
    u128 ua = (u128)a, ub = (u128)b;
    if (a < 0) { ua = -ua; neg = 1; }
    if (b < 0) { ub = -ub; }
    u128 r = umod128(ua, ub);
    return neg ? -(i128)r : (i128)r;
}

/* ---- decimal floating point: value = sign * m * 10^e, m in
   [10^17, 10^18) (18 digits) or m == 0 ---- */
typedef struct { int sign; u128 m; int e; } dec;
static const u128 P10_17 = (u128)100000000000000000ULL;      /* 10^17 */
static const u128 P10_18 = (u128)1000000000000000000ULL;     /* 10^18 */
static u128 pow10u(int n) { u128 r = 1; while (n-- > 0) r *= 10; return r; }
static dec dz(void) { dec d; d.sign = 1; d.m = 0; d.e = 0; return d; }
static dec dnorm(dec d) {
    if (d.m == 0) { d.sign = 1; d.e = 0; return d; }
    while (d.m >= P10_18) {
        u128 q = d.m / 10, r = d.m % 10;
        if (r >= 5) q++;
        d.m = q; d.e++;
        if (d.m == P10_18) { d.m = P10_17; d.e++; }  /* 9.99.. rounded up */
    }
    while (d.m < P10_17) { d.m *= 10; d.e--; }
    return d;
}
static dec dfrom_i64(i64 v) {
    dec d = dz();
    if (v < 0) { d.sign = -1; d.m = (u128)(-(v + 1)) + 1; }
    else d.m = (u128)v;
    d.e = 0;   /* dnorm scales m into [1e17,1e18), decrementing e */
    return dnorm(d);
}
static dec dneg(dec a) { if (a.m) a.sign = -a.sign; return a; }
static int dcmp_abs(dec a, dec b) {
    if (a.m == 0) return b.m == 0 ? 0 : -1;
    if (b.m == 0) return 1;
    int ea = a.e, eb = b.e;  /* normalized: compare exponent then mantissa */
    if (ea != eb) return ea > eb ? 1 : -1;
    if (a.m != b.m) return a.m > b.m ? 1 : -1;
    return 0;
}
static dec dadd(dec a, dec b) {
    if (a.m == 0) return b;
    if (b.m == 0) return a;
    /* align to the larger exponent; drop digits beyond 19 of range */
    int e = a.e > b.e ? a.e : b.e;
    dec x = a, y = b;
    int da = e - x.e, db = e - y.e;
    if (da > 19) return b;
    if (db > 19) return a;
    if (da) x.m /= pow10u(da);
    if (db) y.m /= pow10u(db);
    dec r = dz(); r.e = e;
    if (x.sign == y.sign) { r.sign = x.sign; r.m = x.m + y.m; }
    else if (dcmp_abs(x, y) >= 0) { r.sign = x.sign; r.m = x.m - y.m; }
    else { r.sign = y.sign; r.m = y.m - x.m; }
    return dnorm(r);
}
static dec dsub(dec a, dec b) { return dadd(a, dneg(b)); }
static dec dmul(dec a, dec b) {
    if (a.m == 0 || b.m == 0) return dz();
    dec r = dz(); r.sign = a.sign * b.sign;
    r.m = a.m * b.m;             /* < 10^36, fits u128 */
    r.e = a.e + b.e;             /* dnorm rescales the 35-36 digit product */
    return dnorm(r);
}
static dec ddiv(dec a, dec b, int *err) {
    if (b.m == 0) { *err = 1; return dz(); }
    if (a.m == 0) return dz();
    dec r = dz(); r.sign = a.sign * b.sign;
    /* scale numerator so the quotient carries 19 digits, then round */
    u128 num = a.m * pow10u(19);
    u128 q = num / b.m;          /* 19-20 digits */
    u128 rem = num % b.m;
    if (rem * 2 >= b.m) q++;
    r.m = q; r.e = a.e - b.e - 19;
    return dnorm(r);
}
static dec dint_part(dec a) {  /* truncate toward zero to an integer */
    if (a.e >= 0) return a;
    if (a.e < -18) return dz();
    dec r = a; r.m = (r.m / pow10u(-a.e)) * pow10u(-a.e);
    return dnorm(r);
}
static int d_is_int(dec a) { dec t = dint_part(a); return t.m == a.m && t.e == a.e; }
static i64 d_to_i64(dec a) {  /* caller guarantees an integer value */
    if (a.m == 0) return 0;
    u128 v = a.e >= 0 ? a.m * pow10u(a.e) : a.m / pow10u(-a.e);
    i64 r = (i64)v;
    return a.sign < 0 ? -r : r;
}

/* ---- parse / format ---- */
static void u128_digits(u128 v, char *out) {  /* out >= 40 chars */
    char t[48]; int n = 0;
    if (!v) { out[0] = '0'; out[1] = 0; return; }
    while (v) { t[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    int i = 0; while (n) out[i++] = t[--n];
    out[i] = 0;
}
/* parse "[-]ddd[.ddd][e[-]dd]" into dec */
static dec dparse(const char *s, int *ok) {
    *ok = 1;
    dec d = dz();
    int i = 0, neg = 0;
    if (s[i] == '-') { neg = 1; i++; } else if (s[i] == '+') i++;
    u128 m = 0; int frac = 0, digits = 0, extra_e = 0;
    while (s[i] >= '0' && s[i] <= '9') {
        if (digits < 19) { m = m * 10 + (u32)(s[i] - '0'); digits++; }
        else extra_e++;
        i++;
    }
    if (s[i] == '.') {
        i++;
        while (s[i] >= '0' && s[i] <= '9') {
            if (digits < 19) { m = m * 10 + (u32)(s[i] - '0'); digits++; frac++; }
            i++;
        }
    }
    int ex = 0, eneg = 0;
    if (s[i] == 'e' || s[i] == 'E') {
        i++;
        if (s[i] == '-') { eneg = 1; i++; } else if (s[i] == '+') i++;
        while (s[i] >= '0' && s[i] <= '9') { ex = ex * 10 + (s[i] - '0'); i++; }
        if (eneg) ex = -ex;
    }
    if (s[i] != 0 || digits == 0) { *ok = 0; return dz(); }
    /* value = m * 10^(ex - frac + extra_e); rescale m to 18 digits */
    int E = ex - frac + extra_e;
    if (digits < 18) { m *= pow10u(18 - digits); E -= (18 - digits); }
    d.m = m; d.e = E;
    if (neg) d.sign = -1;
    return dnorm(d);
}
/* format with 12 significant digits into out (>= 40 chars) */
static void dformat(dec d, char *out) {
    int n = 0;
    if (d.m == 0) { out[0] = '0'; out[1] = 0; return; }
    char dig[48]; u128_digits(d.m, dig);       /* exactly 18 digits */
    /* round to 12 significant digits */
    if (dig[12] >= '5') {
        int i = 11;
        while (i >= 0 && dig[i] == '9') { dig[i] = '0'; i--; }
        if (i < 0) { dig[0] = '1'; d.e++; }
        else dig[i]++;
    }
    dig[12] = 0;
    int last = 11; while (last > 0 && dig[last] == '0') last--;
    int point = d.e + 18;   /* digits left of the decimal point */
    if (d.sign < 0) out[n++] = '-';
    if (point >= 16 || point <= -5) {          /* scientific */
        out[n++] = dig[0];
        if (last >= 1) { out[n++] = '.'; for (int i = 1; i <= last; i++) out[n++] = dig[i]; }
        out[n++] = 'e';
        int ex = point - 1;
        if (ex < 0) { out[n++] = '-'; ex = -ex; }
        char t[8]; int tn = 0;
        if (!ex) t[tn++] = '0';
        while (ex) { t[tn++] = (char)('0' + ex % 10); ex /= 10; }
        while (tn) out[n++] = t[--tn];
    } else if (point <= 0) {
        out[n++] = '0'; out[n++] = '.';
        for (int i = 0; i < -point; i++) out[n++] = '0';
        for (int i = 0; i <= last; i++) out[n++] = dig[i];
    } else {
        for (int i = 0; i < point && i <= last; i++) out[n++] = dig[i];
        if (point <= last) {
            out[n++] = '.';
            for (int i = point; i <= last; i++) out[n++] = dig[i];
        } else {
            for (int i = last + 1; i < point; i++) out[n++] = '0';
        }
    }
    out[n] = 0;
}

/* ---- scientific functions (all in dec arithmetic) ---- */
static dec dconst(const char *s) { int ok; return dparse(s, &ok); }
static dec d_pi(void) { return dconst("3.141592653589793238"); }
static dec d_e(void) { return dconst("2.718281828459045235"); }
static dec d_ln10(void) { return dconst("2.302585092994045684"); }
static dec d_one(void) { return dfrom_i64(1); }
static dec dabs(dec a) { a.sign = 1; return a; }
static int d_is_small(dec a, const char *eps) { /* |a| < eps */
    dec e = dconst(eps);
    return dcmp_abs(a, e) < 0;
}
static u128 isqrt128(u128 n) {
    if (n == 0) return 0;
    u128 x = n, y = (n + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return x;
}
static dec dsqrt(dec a, int *err) {
    if (a.sign < 0) { *err = 1; return dz(); }
    if (a.m == 0) return dz();
    /* value = m * 10^e; sqrt = sqrt(m * 10^k) * 10^((e-k)/2), pick k so
       e-k even and the radicand carries 36 digits */
    int k = (a.e & 1) ? 19 : 18;         /* e-k parity: use k with same parity as e offset */
    if (((a.e - k) & 1) != 0) k++;
    u128 rad = a.m * pow10u(k);          /* 36-37 digits */
    u128 r = isqrt128(rad);              /* 18-19 digits */
    dec out = dz(); out.m = r; out.e = (a.e - k) / 2;
    return dnorm(out);
}
static dec datanh_series(dec z) {  /* atanh(z) for |z| well below 1 */
    dec sum = z, term = z;
    dec z2 = dmul(z, z);
    for (int n = 1; n < 60; n++) {
        term = dmul(term, z2);
        dec add = term; add.e -= 0; /* divide by (2n+1) below */
        int err; dec dv = ddiv(add, dfrom_i64(2 * n + 1), &err);
        sum = dadd(sum, dv);
        if (d_is_small(dv, "1e-19")) break;
    }
    return sum;
}
static dec dln(dec a, int *err) {
    if (a.sign < 0 || a.m == 0) { *err = 1; return dz(); }
    /* a = f * 10^p with f in [1,10): ln(a) = ln(f) + p*ln10.
       Reduce f by 6 square roots, use ln(f) = 2*atanh((f-1)/(f+1)) * 64. */
    int p = a.e + 17;
    dec f = a; f.e = -17;                /* f in [1,10) */
    for (int i = 0; i < 6; i++) { int e2; f = dsqrt(f, &e2); }
    dec num = dsub(f, d_one());
    dec den = dadd(f, d_one());
    int e3; dec z = ddiv(num, den, &e3);
    dec l = datanh_series(z);
    l = dmul(l, dfrom_i64(128));         /* 2 * 2^6 */
    if (p) l = dadd(l, dmul(dfrom_i64(p), d_ln10()));
    return l;
}
static dec dlog10(dec a, int *err) {
    dec l = dln(a, err);
    if (*err) return dz();
    return ddiv(l, d_ln10(), err);
}
static dec dsin_series(dec x) {  /* x in radians, |x| <= pi/2-ish */
    dec sum = x, term = x;
    dec x2 = dmul(x, x);
    for (int n = 1; n < 40; n++) {
        int err;
        term = dmul(term, x2);
        term = ddiv(term, dfrom_i64((2 * n) * (2 * n + 1)), &err);
        if (n & 1) sum = dsub(sum, term); else sum = dadd(sum, term);
        if (d_is_small(term, "1e-19")) break;
    }
    return sum;
}
static dec dcos_series(dec x) {
    dec sum = d_one(), term = d_one();
    dec x2 = dmul(x, x);
    for (int n = 1; n < 40; n++) {
        int err;
        term = dmul(term, x2);
        term = ddiv(term, dfrom_i64((2 * n - 1) * (2 * n)), &err);
        if (n & 1) sum = dsub(sum, term); else sum = dadd(sum, term);
        if (d_is_small(term, "1e-19")) break;
    }
    return sum;
}
/* degrees in, reduce mod 360 in degree space (exact in dec) */
static dec deg_reduce(dec deg) {
    int err = 0;
    dec q = ddiv(deg, dfrom_i64(360), &err);
    dec qi = dint_part(q);
    dec r = dsub(deg, dmul(qi, dfrom_i64(360)));
    if (r.sign < 0) r = dadd(r, dfrom_i64(360));
    return r;                            /* [0, 360) */
}
static dec deg2rad(dec deg) {
    dec r = deg_reduce(deg);
    return ddiv(dmul(r, d_pi()), dfrom_i64(180), &(int){0});
}
static dec dsin_deg(dec deg) {
    dec d = deg_reduce(deg);
    /* fold to [0,90] with signs for series accuracy */
    int err; dec half = dfrom_i64(180), ninety = dfrom_i64(90);
    int neg = 0;
    if (dcmp_abs(d, half) > 0) { d = dsub(d, half); neg = 1; }
    if (dcmp_abs(d, ninety) > 0) d = dsub(half, d);
    dec x = ddiv(dmul(d, d_pi()), dfrom_i64(180), &err);
    dec s = dsin_series(x);
    return neg ? dneg(s) : s;
}
static dec dcos_deg(dec deg) {
    dec d = deg_reduce(deg);
    dec half = dfrom_i64(180), ninety = dfrom_i64(90);
    int neg = 0;
    if (dcmp_abs(d, half) > 0) { d = dsub(d, half); neg = 1; }
    if (dcmp_abs(d, ninety) > 0) { d = dsub(half, d); neg = !neg; }
    int err; dec x = ddiv(dmul(d, d_pi()), dfrom_i64(180), &err);
    dec c = dcos_series(x);
    return neg ? dneg(c) : c;
}
static dec dtan_deg(dec deg, int *err) {
    dec s = dsin_deg(deg), c = dcos_deg(deg);
    if (c.m == 0) { *err = 1; return dz(); }
    return ddiv(s, c, err);
}

/* ---- expression state + evaluators ---- */
#define MODE_DEC 0
#define MODE_HEX 1
#define MODE_OCT 2
#define MODE_BIN 3
static char expr[160];
static int expr_len;
static int cmode;
static int cerr;                 /* sticky error flag */
static int just_eval;
static char result_str[48];
static dec result_val;

static void expr_clear(void) { expr_len = 0; expr[0] = 0; cerr = 0; just_eval = 0; }
static void expr_putc(char c) {
    if (expr_len < 150) { expr[expr_len++] = c; expr[expr_len] = 0; }
}
static void expr_puts(const char *s) { while (*s) expr_putc(*s++); }

/* DEC parser */
static const char *pp;
static int perr;
static dec p_expr(void);
static dec p_primary(void) {
    if (*pp == '(') { pp++; dec v = p_expr(); if (*pp == ')') pp++; else perr = 1; return v; }
    static const char *fn[6] = { "sin(", "cos(", "tan(", "ln(", "log(", "sqrt(" };
    for (int f = 0; f < 6; f++) {
        int L = slen(fn[f]);
        int match = 1;
        for (int i = 0; i < L; i++) if (pp[i] != fn[f][i]) { match = 0; break; }
        if (match) {
            pp += L;
            dec a = p_expr();
            if (*pp == ')') pp++; else { perr = 1; return dz(); }
            int err = 0; dec r = dz();
            if (f == 0) r = dsin_deg(a);
            else if (f == 1) r = dcos_deg(a);
            else if (f == 2) r = dtan_deg(a, &err);
            else if (f == 3) r = dln(a, &err);
            else if (f == 4) r = dlog10(a, &err);
            else r = dsqrt(a, &err);
            if (err) perr = 1;
            return r;
        }
    }
    if ((*pp >= '0' && *pp <= '9') || *pp == '.') {
        char buf[40]; int n = 0;
        while ((*pp >= '0' && *pp <= '9') || *pp == '.') { if (n < 38) buf[n++] = *pp; pp++; }
        buf[n] = 0;
        int ok; dec v = dparse(buf, &ok);
        if (!ok) perr = 1;
        return v;
    }
    perr = 1;
    return dz();
}
static dec p_postfix(void) {
    dec v = p_primary();
    for (;;) {
        if (*pp == '%') { pp++; int e; v = ddiv(v, dfrom_i64(100), &e); }
        else if (pp[0] == '^' && pp[1] == '2') { pp += 2; v = dmul(v, v); }
        else if (*pp == '!') {
            pp++;
            if (!d_is_int(v) || v.sign < 0) { perr = 1; return dz(); }
            i64 n = d_to_i64(v);
            if (n > 100) { perr = 1; return dz(); }
            dec r = d_one();
            for (i64 i = 2; i <= n; i++) r = dmul(r, dfrom_i64(i));
            v = r;
        } else break;
    }
    return v;
}
static dec p_unary(void) {
    if (*pp == '-') { pp++; return dneg(p_unary()); }
    if (*pp == '+') { pp++; return p_unary(); }
    return p_postfix();
}
static dec p_term(void) {
    dec v = p_unary();
    while (*pp == '*' || *pp == '/') {
        char op = *pp++;
        dec r = p_unary();
        if (op == '*') v = dmul(v, r);
        else { int e = 0; v = ddiv(v, r, &e); if (e) perr = 1; }
    }
    return v;
}
static dec p_expr(void) {
    dec v = p_term();
    while (*pp == '+' || *pp == '-') {
        char op = *pp++;
        dec r = p_term();
        v = (op == '+') ? dadd(v, r) : dsub(v, r);
    }
    return v;
}
static int eval_dec(dec *out) {
    pp = expr; perr = 0;
    dec v = p_expr();
    if (perr || *pp != 0) return -1;
    *out = v;
    return 0;
}
/* integer-mode parser (i64, base by cmode) */
static const char *ip;
static int ierr;
static int digit_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
static int ibase(void) { return cmode == MODE_HEX ? 16 : cmode == MODE_OCT ? 8 : 2; }
static i64 i_expr(void);
static i64 i_primary(void) {
    if (*ip == '(') { ip++; i64 v = i_expr(); if (*ip == ')') ip++; else ierr = 1; return v; }
    int base = ibase(), any = 0;
    i64 v = 0;
    while (digit_val(*ip) >= 0 && digit_val(*ip) < base) { v = v * base + digit_val(*ip); ip++; any = 1; }
    if (!any) { ierr = 1; return 0; }
    return v;
}
static i64 i_unary(void) {
    if (*ip == '-') { ip++; return -i_unary(); }
    if (*ip == '+') { ip++; return i_unary(); }
    return i_primary();
}
static i64 i_term(void) {
    i64 v = i_unary();
    while (*ip == '*' || *ip == '/' || *ip == '%') {
        char op = *ip++;
        i64 r = i_unary();
        if (op == '*') v = v * r;
        else if (op == '/') { if (!r) { ierr = 1; return 0; } v = v / r; }
        else { if (!r) { ierr = 1; return 0; } v = v % r; }
    }
    return v;
}
static i64 i_expr(void) {
    i64 v = i_term();
    while (*ip == '+' || *ip == '-') {
        char op = *ip++;
        i64 r = i_term();
        v = (op == '+') ? v + r : v - r;
    }
    return v;
}
static void fmt_int(i64 v, char *out) {
    int base = ibase(), n = 0;
    u64 uv = v < 0 ? (u64)(-(v + 1)) + 1 : (u64)v;
    char t[72]; int tn = 0;
    if (!uv) t[tn++] = '0';
    while (uv) { int d = (int)(uv % (u64)base); t[tn++] = (char)(d < 10 ? '0' + d : 'A' + d - 10); uv /= (u64)base; }
    if (v < 0) out[n++] = '-';
    while (tn) out[n++] = t[--tn];
    out[n] = 0;
}

/* ---- actions: mouse, keyboard and the self-test all funnel here ---- */
enum {
    A_DIGIT, A_DOT, A_OP, A_LP, A_RP, A_EQ, A_AC, A_BK, A_NEG,
    A_FUNC, A_PI, A_EC, A_SQR, A_FACT, A_INV, A_MODE
};
static const char *func_names[6] = { "sin(", "cos(", "tan(", "ln(", "log(", "sqrt(" };
static void fresh_if_eval(void) { if (just_eval) { expr_clear(); } }
static void continue_if_eval(void) {
    if (just_eval) {
        expr_len = 0; expr[0] = 0;
        expr_puts(result_str);
        just_eval = 0; cerr = 0;
    }
}
static void do_eval(void) {
    if (!expr_len) return;
    if (cmode == MODE_DEC) {
        dec v;
        if (eval_dec(&v) == 0) {
            result_val = v;
            dformat(v, result_str);
            just_eval = 1;
        } else cerr = 1;
    } else {
        ip = expr; ierr = 0;
        i64 v = i_expr();
        if (!ierr && *ip == 0) { fmt_int(v, result_str); just_eval = 1; }
        else cerr = 1;
    }
}
static void do_action(int kind, int param) {
    if (cerr && kind != A_AC) return;
    switch (kind) {
    case A_AC: expr_clear(); result_str[0] = 0; break;
    case A_MODE: cmode = param; expr_clear(); result_str[0] = 0; break;
    case A_DIGIT: {
        char c = (char)param;
        if (cmode != MODE_DEC) {
            int dv = digit_val(c), base = ibase();
            if (dv < 0 || dv >= base) return;
        }
        fresh_if_eval();
        expr_putc(c);
        break;
    }
    case A_DOT:
        if (cmode != MODE_DEC) return;
        fresh_if_eval();
        expr_putc('.');
        break;
    case A_OP:
        continue_if_eval();
        expr_putc((char)param);
        break;
    case A_LP: fresh_if_eval(); expr_putc('('); break;
    case A_RP: expr_putc(')'); break;
    case A_EQ: do_eval(); break;
    case A_BK: {
        just_eval = 0;
        static const char *sfx[6] = { "sqrt(", "sin(", "cos(", "tan(", "log(", "ln(" };
        int done = 0;
        for (int i = 0; i < 6 && !done; i++) {
            int L = slen(sfx[i]);
            if (expr_len >= L) {
                int m = 1;
                for (int j = 0; j < L; j++) if (expr[expr_len - L + j] != sfx[i][j]) { m = 0; break; }
                if (m) { expr_len -= L; expr[expr_len] = 0; done = 1; }
            }
        }
        if (!done && expr_len > 0) { expr[--expr_len] = 0; }
        break;
    }
    case A_NEG: {
        if (just_eval) {  /* negate the result and keep editing it */
            if (result_str[0] == '-') {
                int i = 0; while (result_str[i]) { result_str[i] = result_str[i + 1]; i++; }
            } else {
                int L = slen(result_str);
                for (int i = L; i >= 0; i--) result_str[i + 1] = result_str[i];
                result_str[0] = '-';
            }
            result_val = dneg(result_val);
            expr_len = 0; expr[0] = 0; expr_puts(result_str); just_eval = 0;
            break;
        }
        /* toggle the sign of the trailing number token */
        int i = expr_len;
        while (i > 0 && (digit_val(expr[i - 1]) >= 0 || expr[i - 1] == '.')) i--;
        if (i > 0 && expr[i - 1] == '-' && (i - 1 == 0 || expr[i - 2] == '+' || expr[i - 2] == '-' ||
                                           expr[i - 2] == '*' || expr[i - 2] == '/' || expr[i - 2] == '(')) {
            for (int j = i - 1; j < expr_len; j++) expr[j] = expr[j + 1];
            expr_len--;
        } else {
            if (expr_len >= 149) return;
            for (int j = expr_len; j >= i; j--) expr[j + 1] = expr[j];
            expr[i] = '-'; expr_len++; expr[expr_len] = 0;
        }
        break;
    }
    case A_FUNC:
        if (cmode != MODE_DEC) return;
        fresh_if_eval();
        expr_puts(func_names[param]);
        break;
    case A_PI:
        if (cmode != MODE_DEC) return;
        fresh_if_eval();
        expr_puts("3.14159265358979");
        break;
    case A_EC:
        if (cmode != MODE_DEC) return;
        fresh_if_eval();
        expr_puts("2.71828182845905");
        break;
    case A_SQR:
        if (cmode != MODE_DEC) return;
        continue_if_eval();
        expr_puts("^2");
        break;
    case A_FACT:
        if (cmode != MODE_DEC) return;
        continue_if_eval();
        expr_putc('!');
        break;
    case A_INV: {
        if (cmode != MODE_DEC || !expr_len) return;
        char tmp[160]; int n = 0;
        const char *pre = "1/(";
        while (*pre) tmp[n++] = *pre++;
        for (int i = 0; i < expr_len && n < 155; i++) tmp[n++] = expr[i];
        tmp[n++] = ')'; tmp[n] = 0;
        expr_len = 0; expr[0] = 0; expr_puts(tmp);
        just_eval = 0;
        break;
    }
    }
}

/* ---- GUI ---- */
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

#define WW 348
#define WH 560
static u32 band[WW * 16];
static int gwin;
static void fill_rect(int x, int y, int w, int h, u32 color) {
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(gwin, x, y + yy, w, bh, band);
    }
}
struct btn { const char *label; int kind, param; };
static const struct btn grid[7][5] = {
    { {"(", A_LP, 0}, {")", A_RP, 0}, {"%", A_OP, '%'}, {"AC", A_AC, 0}, {"DEL", A_BK, 0} },
    { {"sin", A_FUNC, 0}, {"cos", A_FUNC, 1}, {"tan", A_FUNC, 2}, {"ln", A_FUNC, 3}, {"log", A_FUNC, 4} },
    { {"sqrt", A_FUNC, 5}, {"x^2", A_SQR, 0}, {"pi", A_PI, 0}, {"e", A_EC, 0}, {"/", A_OP, '/'} },
    { {"7", A_DIGIT, '7'}, {"8", A_DIGIT, '8'}, {"9", A_DIGIT, '9'}, {"+/-", A_NEG, 0}, {"*", A_OP, '*'} },
    { {"4", A_DIGIT, '4'}, {"5", A_DIGIT, '5'}, {"6", A_DIGIT, '6'}, {"-", A_OP, '-'}, {"+", A_OP, '+'} },
    { {"1", A_DIGIT, '1'}, {"2", A_DIGIT, '2'}, {"3", A_DIGIT, '3'}, {"1/x", A_INV, 0}, {"!", A_FACT, 0} },
    { {"0", A_DIGIT, '0'}, {".", A_DOT, 0}, {"A", A_DIGIT, 'A'}, {"B", A_DIGIT, 'B'}, {"=", A_EQ, 0} },
};
static const char *mode_names[4] = { "DEC", "HEX", "OCT", "BIN" };
#define GX 4
#define GY 138
#define CWID 64
#define CHGT 52
#define CGAP 5
static void btn_geom(int r, int c, int *x, int *y) {
    *x = GX + c * (CWID + CGAP);
    *y = GY + r * (CHGT + CGAP);
}
static const char *btn_label(int r, int c, int *kind, int *param) {
    *kind = grid[r][c].kind; *param = grid[r][c].param;
    if (cmode != MODE_DEC) {
        if (r == 1) {  /* A B C D E */
            *kind = A_DIGIT; *param = 'A' + c;
            static const char *hx[5] = { "A", "B", "C", "D", "E" };
            return hx[c];
        }
        if (r == 2 && c == 0) { *kind = A_DIGIT; *param = 'F'; return "F"; }
    }
    return grid[r][c].label;
}
static int text_w(const char *s, int size) { return slen(s) * (size * 3 / 5 + 1); }
/* Layered paint (logs.c standard): rects into the canvas, canvas_show
   composites the canvas copy (wiping any direct framebuffer text2), then
   text2 is drawn on top. Expose (r==1) repaints TEXT ONLY - a full
   draw_all there would call canvas_show, re-trigger render_all and a
   new expose (the B-3/B-4 loop). */
static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, 0x1a222c);
    fill_rect(8, 8, WW - 16, 84, 0x0d141b);
    for (int m = 0; m < 4; m++) {
        int x = 8 + m * 84;
        fill_rect(x, 100, 78, 30, m == cmode ? 0x1f7a4d : 0x2b3644);
    }
    for (int r = 0; r < 7; r++)
        for (int c = 0; c < 5; c++) {
            int x, y; btn_geom(r, c, &x, &y);
            u32 col = 0x2b3644;
            if (grid[r][c].kind == A_EQ) col = 0x1f7a4d;
            else if (grid[r][c].kind == A_AC) col = 0x7a2e2e;
            else if (grid[r][c].kind == A_OP) col = 0x35507a;
            fill_rect(x, y, CWID, CHGT, col);
        }
}
static void draw_text(void) {
    /* expression tail + result */
    const char *ex = expr;
    while (text_w(ex, 18) > WW - 28 && *ex) ex++;
    text2(gwin, 14, 14, 18, 0x9fb6c2, ex);
    if (cerr) text2(gwin, 14, 44, 30, 0xff6666, "Error");
    else if (just_eval) text2(gwin, 14, 44, 30, 0xffffff, result_str);
    else text2(gwin, 14, 44, 30, 0xffffff, expr_len ? "" : "0");
    for (int m = 0; m < 4; m++) {
        int x = 8 + m * 84;
        text2(gwin, x + (78 - text_w(mode_names[m], 16)) / 2, 106, 16, 0xffffff, mode_names[m]);
    }
    for (int r = 0; r < 7; r++)
        for (int c = 0; c < 5; c++) {
            int x, y; btn_geom(r, c, &x, &y);
            int kind, param;
            const char *lb = btn_label(r, c, &kind, &param);
            int dim = (cmode != MODE_DEC) &&
                      (kind == A_FUNC || kind == A_SQR || kind == A_PI || kind == A_EC ||
                       kind == A_INV || kind == A_FACT || kind == A_DOT);
            text2(gwin, x + (CWID - text_w(lb, 20)) / 2, y + 15, 20,
                  dim ? 0x5a6a78 : 0xffffff, lb);
        }
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}
static int hit_btn(int mx, int my, int *kind, int *param) {
    if (my >= 100 && my < 130) {
        for (int m = 0; m < 4; m++) {
            int x = 8 + m * 84;
            if (mx >= x && mx < x + 78) { *kind = A_MODE; *param = m; return 1; }
        }
        return 0;
    }
    for (int r = 0; r < 7; r++)
        for (int c = 0; c < 5; c++) {
            int x, y; btn_geom(r, c, &x, &y);
            if (mx >= x && mx < x + CWID && my >= y && my < y + CHGT) {
                btn_label(r, c, kind, param);
                return 1;
            }
        }
    return 0;
}
/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_1 27
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BKSP 39
#define KC_MINUS 42
#define KC_EQUAL 43
#define KC_LBR 44
#define KC_RBR 45
#define KC_DOT 51
#define KC_SLASH 52
static void on_key(u32 code, u32 mods) {
    int shift = (mods & 2) != 0;
    if (code >= KC_1 && code <= KC_1 + 8) {
        char d = (char)('1' + (code - KC_1));
        if (shift && d == '8') { do_action(A_OP, '*'); return; }
        if (shift && d == '9') { do_action(A_LP, 0); return; }
        if (shift && d == '5') { do_action(A_OP, '%'); return; }
        do_action(A_DIGIT, d);
        return;
    }
    if (code == KC_0) {
        if (shift) { do_action(A_RP, 0); return; }
        do_action(A_DIGIT, '0');
        return;
    }
    if (code >= KC_A && code <= KC_A + 5) { do_action(A_DIGIT, 'A' + (int)(code - KC_A)); return; }
    switch (code) {
    case KC_ENTER: do_action(A_EQ, 0); break;
    case KC_EQUAL: do_action(shift ? A_OP : A_EQ, shift ? '+' : 0); break;
    case KC_MINUS: do_action(A_OP, '-'); break;
    case KC_SLASH: do_action(A_OP, '/'); break;
    case KC_DOT: do_action(A_DOT, 0); break;
    case KC_BKSP: do_action(A_BK, 0); break;
    case KC_ESC: do_action(A_AC, 0); break;
    case KC_LBR: do_action(A_LP, 0); break;
    case KC_RBR: do_action(A_RP, 0); break;
    default: break;
    }
}

/* ---- self-test: drives do_action exactly like real input ---- */
static void type_str(const char *s) {
    for (; *s; s++) {
        char c = *s;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')) do_action(A_DIGIT, c);
        else if (c == '.') do_action(A_DOT, 0);
        else if (c == '(') do_action(A_LP, 0);
        else if (c == ')') do_action(A_RP, 0);
        else do_action(A_OP, c);
    }
}
static int st_total, st_pass;
static void st_check(const char *name, const char *expect) {
    st_total++;
    if (!cerr && just_eval) {
        int same = 1;
        for (int i = 0;; i++) { if (result_str[i] != expect[i]) { same = 0; break; } if (!expect[i]) break; }
        if (same) { st_pass++; return; }
    }
    puts1("CALC-SELFTEST FAIL "); puts1(name); puts1(" got ");
    puts1(cerr ? "Error" : result_str); puts1("\n");
}
static void st_check_tol(const char *name, const char *expect) {
    st_total++;
    if (!cerr && just_eval) {
        int ok; dec got = dparse(result_str, &ok);
        dec exp = dparse(expect, &ok);
        dec diff = dsub(got, exp);
        if (dcmp_abs(diff, dconst("0.000000001")) < 0) { st_pass++; return; }
    }
    puts1("CALC-SELFTEST FAIL "); puts1(name); puts1(" got ");
    puts1(cerr ? "Error" : result_str); puts1("\n");
}
static void selftest(void) {
    st_total = 0; st_pass = 0;
    do_action(A_AC, 0); type_str("7+8*2"); do_action(A_EQ, 0); st_check("arith", "23");
    do_action(A_AC, 0); type_str("(1+2)*3"); do_action(A_EQ, 0); st_check("paren", "9");
    do_action(A_AC, 0); type_str("1/3"); do_action(A_EQ, 0); st_check("div", "0.333333333333");
    do_action(A_AC, 0); type_str("200+10"); do_action(A_OP, '%'); do_action(A_EQ, 0); st_check("pct", "200.1");
    do_action(A_AC, 0); do_action(A_FUNC, 5); type_str("144"); do_action(A_RP, 0); do_action(A_EQ, 0); st_check("sqrt", "12");
    do_action(A_AC, 0); type_str("9"); do_action(A_SQR, 0); do_action(A_EQ, 0); st_check("sqr", "81");
    do_action(A_AC, 0); type_str("5"); do_action(A_FACT, 0); do_action(A_EQ, 0); st_check("fact", "120");
    do_action(A_AC, 0); do_action(A_FUNC, 0); type_str("30"); do_action(A_RP, 0); do_action(A_EQ, 0); st_check_tol("sin30", "0.5");
    do_action(A_AC, 0); do_action(A_FUNC, 1); type_str("60"); do_action(A_RP, 0); do_action(A_EQ, 0); st_check_tol("cos60", "0.5");
    do_action(A_AC, 0); do_action(A_FUNC, 3); do_action(A_EC, 0); do_action(A_RP, 0); do_action(A_EQ, 0); st_check_tol("ln_e", "1");
    do_action(A_AC, 0); do_action(A_FUNC, 4); type_str("1000"); do_action(A_RP, 0); do_action(A_EQ, 0); st_check_tol("log1000", "3");
    do_action(A_MODE, MODE_HEX); type_str("FF+1"); do_action(A_EQ, 0); st_check("hex", "100");
    type_str("/3"); do_action(A_EQ, 0); st_check("hexdiv", "55");
    do_action(A_MODE, MODE_BIN); type_str("101+1"); do_action(A_EQ, 0); st_check("bin", "110");
    do_action(A_MODE, MODE_DEC);
    do_action(A_AC, 0);
    char b[48]; int n = 0;
    const char *pre = "CALC-SELFTEST ";
    while (*pre) b[n++] = *pre++;
    if (st_pass == st_total) { const char *p2 = "PASS "; while (*p2) b[n++] = *p2++; }
    else { const char *p2 = "FAIL "; while (*p2) b[n++] = *p2++; }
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

void _start(void) {
    puts1("CALC start\n");
    selftest();
    int win = gui_open("Calc", 430, 110, WW, WH);
    if (win < 0) { puts1("CALC nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("CALC canvas fail\n");
    draw_all();
    puts1("CALC-OK window open\n");
    u32 ev[4];
    for (;;) {
        int r = evwait(win, ev, 500);
        if (r < 0 || r == 5) break;
        if (r == 1) draw_text();  /* expose: text layer only, never canvas_show */
        else if (r == 4 && (ev[3] & 1)) {
            int kind, param;
            if (hit_btn((int)ev[1], (int)ev[2], &kind, &param)) {
                do_action(kind, param);
                draw_all();
            }
        } else if (r == 3 && ev[1] == 1) {
            on_key(ev[3], ev[2]);
            draw_all();
        }
    }
    gui_close(win);
    puts1("CALC closed\n");
    sc1(0, 0);
    for (;;) { }
}
