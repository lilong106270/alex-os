/* ed25519.c - Ed25519 verification (RFC 8032) for Alex OS (O17).
   Field arithmetic in radix-2^51 limbs over u64 with u128 products;
   extended twisted-Edwards coordinates with the Hisil add-2008-hwcd
   and dbl-2008 formulas; scalar multiplication by plain
   double-and-add; h mod L by bitwise reduction. Verify-only: the
   OS never signs. Constants come from ed25519_const.h (generated
   from the curve definitions by tools/build_ed25519.py). */
#include "ed25519.h"
#include "ed25519_const.h"

#define MASK51 0x7FFFFFFFFFFFFULL
typedef unsigned __int128 u128;
typedef u64 fe[5];

static void fe_copy(fe r, const fe a) { for (int i = 0; i < 5; i++) r[i] = a[i]; }
static void fe_0(fe r) { for (int i = 0; i < 5; i++) r[i] = 0; }
static void fe_1(fe r) { r[0] = 1; for (int i = 1; i < 5; i++) r[i] = 0; }

static void fe_carry(fe h) {
    u64 c;
    c = h[0] >> 51; h[0] &= MASK51; h[1] += c;
    c = h[1] >> 51; h[1] &= MASK51; h[2] += c;
    c = h[2] >> 51; h[2] &= MASK51; h[3] += c;
    c = h[3] >> 51; h[3] &= MASK51; h[4] += c;
    c = h[4] >> 51; h[4] &= MASK51; h[0] += c * 19;
    c = h[0] >> 51; h[0] &= MASK51; h[1] += c;
}

/* Invariant: every fe op returns limbs below 2^51 + 1 (fe_carry). */
static void fe_add(fe r, const fe a, const fe b) {
    for (int i = 0; i < 5; i++) r[i] = a[i] + b[i];
    fe_carry(r);
}
static void fe_sub(fe r, const fe a, const fe b) {
    /* + 2p (limbs 2^52-38, 2^52-2 x4) keeps every limb positive */
    static const u64 P2[5] = { 0xFFFFFFFFFFFDAULL, 0xFFFFFFFFFFFFEULL, 0xFFFFFFFFFFFFEULL,
                               0xFFFFFFFFFFFFEULL, 0xFFFFFFFFFFFFEULL };
    for (int i = 0; i < 5; i++) r[i] = a[i] + P2[i] - b[i];
    fe_carry(r);
}
static void fe_neg(fe r, const fe a) {
    static const u64 P2[5] = { 0xFFFFFFFFFFFDAULL, 0xFFFFFFFFFFFFEULL, 0xFFFFFFFFFFFFEULL,
                               0xFFFFFFFFFFFFEULL, 0xFFFFFFFFFFFFEULL };
    for (int i = 0; i < 5; i++) r[i] = P2[i] - a[i];
    fe_carry(r);
}

static void fe_mul(fe r, const fe a, const fe b) {
    u64 b1_19 = b[1] * 19, b2_19 = b[2] * 19, b3_19 = b[3] * 19, b4_19 = b[4] * 19;
    u128 s0 = (u128)a[0] * b[0] + (u128)a[1] * b4_19 + (u128)a[2] * b3_19 + (u128)a[3] * b2_19 + (u128)a[4] * b1_19;
    u128 s1 = (u128)a[0] * b[1] + (u128)a[1] * b[0] + (u128)a[2] * b4_19 + (u128)a[3] * b3_19 + (u128)a[4] * b2_19;
    u128 s2 = (u128)a[0] * b[2] + (u128)a[1] * b[1] + (u128)a[2] * b[0] + (u128)a[3] * b4_19 + (u128)a[4] * b3_19;
    u128 s3 = (u128)a[0] * b[3] + (u128)a[1] * b[2] + (u128)a[2] * b[1] + (u128)a[3] * b[0] + (u128)a[4] * b4_19;
    u128 s4 = (u128)a[0] * b[4] + (u128)a[1] * b[3] + (u128)a[2] * b[2] + (u128)a[3] * b[1] + (u128)a[4] * b[0];
    u64 c;
    c = (u64)(s0 >> 51); r[0] = (u64)s0 & MASK51; s1 += c;
    c = (u64)(s1 >> 51); r[1] = (u64)s1 & MASK51; s2 += c;
    c = (u64)(s2 >> 51); r[2] = (u64)s2 & MASK51; s3 += c;
    c = (u64)(s3 >> 51); r[3] = (u64)s3 & MASK51; s4 += c;
    c = (u64)(s4 >> 51); r[4] = (u64)s4 & MASK51;
    r[0] += c * 19;
    fe_carry(r);
}
static void fe_sq(fe r, const fe a) { fe_mul(r, a, a); }

static u64 load64(const u8 *p) {
    u64 v = 0;
    for (int i = 0; i < 8; i++) v |= (u64)p[i] << (8 * i);
    return v;
}
static void fe_frombytes(fe r, const u8 *s) {
    u64 t0 = load64(s), t1 = load64(s + 8), t2 = load64(s + 16), t3 = load64(s + 24);
    r[0] = t0 & MASK51;
    r[1] = ((t0 >> 51) | (t1 << 13)) & MASK51;
    r[2] = ((t1 >> 38) | (t2 << 26)) & MASK51;
    r[3] = ((t2 >> 25) | (t3 << 39)) & MASK51;
    r[4] = (t3 >> 12) & MASK51;
}

static void fe_tobytes(u8 *out, const fe a) {
    fe h; fe_copy(h, a); fe_carry(h); fe_carry(h);
    /* canonical form: subtract p if h >= p */
    static const u64 PL[5] = { 0x7FFFFFFFFFFEDULL, 0x7FFFFFFFFFFFFULL, 0x7FFFFFFFFFFFFULL,
                               0x7FFFFFFFFFFFFULL, 0x7FFFFFFFFFFFFULL };
    u64 diff[5]; u64 borrow = 0;
    for (int i = 0; i < 5; i++) {
        u64 sub = PL[i] + borrow;
        borrow = h[i] < sub ? 1 : 0;
        diff[i] = h[i] - sub;
    }
    if (!borrow) fe_copy(h, diff);
    u64 v0 = h[0] | (h[1] << 51);
    u64 v1 = (h[1] >> 13) | (h[2] << 38);
    u64 v2 = (h[2] >> 26) | (h[3] << 25);
    u64 v3 = (h[3] >> 39) | (h[4] << 12);
    const u64 vs[4] = { v0, v1, v2, v3 };
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 8; j++)
            out[i * 8 + j] = (u8)(vs[i] >> (8 * j));
}
static int fe_isodd(const fe a) { u8 b[32]; fe_tobytes(b, a); return b[0] & 1; }

static void fe_pow(fe r, const fe a, const u8 e[32]) {   /* e little-endian */
    fe acc, base;
    fe_1(acc); fe_copy(base, a);
    for (int i = 0; i < 255; i++) {
        if ((e[i >> 3] >> (i & 7)) & 1) fe_mul(acc, acc, base);
        fe_sq(base, base);
    }
    fe_copy(r, acc);
}
static void fe_invert(fe r, const fe a) {
    static const u8 E[32] = { 0xEB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                              0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                              0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                              0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F };
    fe_pow(r, a, E);                                     /* a^(p-2) */
}
static void fe_pow22523(fe r, const fe a) {              /* a^((p+3)/8) = a^(2^252-2) */
    static const u8 E[32] = { 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                              0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                              0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                              0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F };
    fe_pow(r, a, E);
}

/* ---- extended coordinates: point = (X, Y, Z, T), x = X/Z, y = Y/Z, T = XY/Z ---- */
typedef struct { fe X, Y, Z, T; } ge_p3;
typedef struct { fe X, Y, Z, T; } ge_p1p1;   /* completed form: see ge_p1p1_to_p3 */

static void ge_p1p1_to_p3(ge_p3 *r, const ge_p1p1 *q) {
    fe_mul(r->X, q->X, q->T);
    fe_mul(r->Y, q->Y, q->Z);
    fe_mul(r->Z, q->Z, q->T);
    fe_mul(r->T, q->X, q->Y);
}
static void ge_add(ge_p1p1 *r, const ge_p3 *a, const ge_p3 *b) {
    fe A, B, C, D, E, F, G, H, t1, t2;
    fe_sub(t1, a->Y, a->X); fe_sub(t2, b->Y, b->X); fe_mul(A, t1, t2);
    fe_add(t1, a->Y, a->X); fe_add(t2, b->Y, b->X); fe_mul(B, t1, t2);
    fe_mul(t1, a->T, b->T); fe_mul(C, t1, FE_D2);
    fe_mul(t1, a->Z, b->Z); fe_add(D, t1, t1);
    fe_sub(E, B, A);
    fe_sub(F, D, C);
    fe_add(G, D, C);
    fe_add(H, B, A);
    fe_copy(r->X, E); fe_copy(r->Y, H); fe_copy(r->Z, G); fe_copy(r->T, F);
}
static void ge_dbl(ge_p1p1 *r, const ge_p3 *a) {
    fe A, B, C, D, E, F, G, H, t1;
    fe_sq(A, a->X);
    fe_sq(B, a->Y);
    fe_sq(t1, a->Z); fe_add(C, t1, t1);
    fe_neg(D, A);
    fe_add(t1, a->X, a->Y); fe_sq(E, t1); fe_sub(E, E, A); fe_sub(E, E, B);
    fe_add(G, D, B);
    fe_sub(F, G, C);
    fe_sub(H, D, B);
    fe_copy(r->X, E); fe_copy(r->Y, H); fe_copy(r->Z, G); fe_copy(r->T, F);
}
static void ge_scalarmult(ge_p3 *r, const ge_p3 *p, const u8 s[32]) {
    ge_p3 acc; ge_p1p1 t;
    fe_0(acc.X); fe_1(acc.Y); fe_1(acc.Z); fe_0(acc.T);
    for (int i = 255; i >= 0; i--) {
        ge_dbl(&t, &acc); ge_p1p1_to_p3(&acc, &t);
        if ((s[i >> 3] >> (i & 7)) & 1) { ge_add(&t, &acc, p); ge_p1p1_to_p3(&acc, &t); }
    }
    *r = acc;
}
static bool ge_frombytes(ge_p3 *r, const u8 *s) {
    fe y, yy, u, v, x, xx, chk;
    fe_frombytes(y, s);
    int sign = s[31] >> 7;
    fe_sq(yy, y);
    fe_1(u); fe_sub(u, yy, u);                            /* u = y^2 - 1 */
    fe_mul(v, yy, FE_D); fe_1(xx); fe_add(v, v, xx);   /* v = d y^2 + 1 */
    fe_invert(xx, v); fe_mul(xx, u, xx);                  /* xx = u/v */
    fe_pow22523(x, xx);
    fe_sq(chk, x);
    if (chk[0] != xx[0] || chk[1] != xx[1] || chk[2] != xx[2] || chk[3] != xx[3] || chk[4] != xx[4]) {
        /* limbs are not canonical; compare via serialized form */
        u8 bx[32], bc[32]; fe_tobytes(bx, xx); fe_tobytes(bc, chk);
        int eq = 1; for (int i = 0; i < 32; i++) if (bx[i] != bc[i]) eq = 0;
        if (!eq) {
            fe_mul(x, x, FE_SQRTM1);
            fe_sq(chk, x);
            fe_tobytes(bc, chk);
            eq = 1; for (int i = 0; i < 32; i++) if (bx[i] != bc[i]) eq = 0;
            if (!eq) return false;
        }
    }
    if (fe_isodd(x) != sign) fe_neg(x, x);
    fe_copy(r->X, x); fe_copy(r->Y, y); fe_1(r->Z);
    fe_mul(r->T, x, y);
    return true;
}
static void ge_tobytes(u8 *out, const ge_p3 *p) {
    fe zinv, x, y;
    fe_invert(zinv, p->Z);
    fe_mul(x, p->X, zinv);
    fe_mul(y, p->Y, zinv);
    fe_tobytes(out, y);
    if (fe_isodd(x)) out[31] |= 0x80;
}

/* ---- scalars mod L ---- */
static bool sc_islt_l(const u8 s[32]) {                   /* s < L ? */
    for (int i = 31; i >= 0; i--) {
        if (s[i] < ED_L[i]) return true;
        if (s[i] > ED_L[i]) return false;
    }
    return false;                                         /* s == L */
}
static void sc_reduce(u8 out[32], const u8 in[64]) {
    /* acc (9 x u32, little-endian) = in mod L, bitwise: 64 rounds of
       acc = acc*256 + byte, subtracting L while acc >= L. After the
       shift acc < 2^8 * L + 255 < 2^261, so the loop is short. */
    u32 acc[9];
    u32 ll[9];
    for (int i = 0; i < 9; i++) { acc[i] = 0; ll[i] = 0; }
    for (int i = 0; i < 32; i++) ll[i >> 2] |= (u32)ED_L[i] << (8 * (i & 3));
    for (int b = 63; b >= 0; b--) {
        u32 carry = in[b];
        for (int i = 0; i < 9; i++) { u32 nc = acc[i] >> 24; acc[i] = (acc[i] << 8) | carry; carry = nc; }
        for (;;) {
            int cmp = 0;
            for (int i = 8; i >= 0; i--) {
                if (acc[i] < ll[i]) { cmp = -1; break; }
                if (acc[i] > ll[i]) { cmp = 1; break; }
            }
            if (cmp < 0) break;
            u64 bor = 0;
            for (int i = 0; i < 9; i++) {
                u64 cur = (u64)acc[i] - ll[i] - bor;
                acc[i] = (u32)cur;
                bor = (cur >> 63) & 1;
            }
        }
    }
    for (int i = 0; i < 32; i++) out[i] = (u8)(acc[i >> 2] >> (8 * (i & 3)));
}

/* ---- verification ---- */
void ed25519_vbegin(ed25519_vctx *v, const u8 pk[32], const u8 sig[64]) {
    sha512_init(&v->h);
    sha512_update(&v->h, sig, 32);                        /* R */
    sha512_update(&v->h, pk, 32);                         /* A */
}
void ed25519_vupdate(ed25519_vctx *v, const u8 *data, u64 n) {
    sha512_update(&v->h, data, n);
}
bool ed25519_vend(ed25519_vctx *v, const u8 pk[32], const u8 sig[64]) {
    if (!sc_islt_l(sig + 32)) return false;
    static ge_p3 A, R, QB, QA, sum;   /* static: keep stack frames small */
    static ge_p1p1 t;                 /* (the kernel has no __chkstk) */
    if (!ge_frombytes(&A, pk)) return false;
    if (!ge_frombytes(&R, sig)) return false;
    u8 digest[64];
    sha512_final(&v->h, digest);
    u8 h[32];
    sc_reduce(h, digest);
    static const u8 BENC[32] = { 0x58, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
                                 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
                                 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
                                 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66 };
    static ge_p3 B;
    if (!ge_frombytes(&B, BENC)) return false;
    ge_scalarmult(&QB, &B, sig + 32);                     /* [S]B */
    ge_scalarmult(&QA, &A, h);                            /* [h]A */
    ge_add(&t, &R, &QA); ge_p1p1_to_p3(&sum, &t);          /* R + [h]A */
    u8 e1[32], e2[32];
    ge_tobytes(e1, &QB);
    ge_tobytes(e2, &sum);
    for (int i = 0; i < 32; i++) if (e1[i] != e2[i]) return false;
    return true;
}
bool ed25519_verify(const u8 pk[32], const u8 sig[64], const u8 *msg, u64 len) {
    ed25519_vctx v;
    ed25519_vbegin(&v, pk, sig);
    ed25519_vupdate(&v, msg, len);
    return ed25519_vend(&v, pk, sig);
}
