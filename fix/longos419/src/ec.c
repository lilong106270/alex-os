/* O163 step 1: P-256 — see ec.h for the design notes. */
#include "ec.h"

#define EC_MAGIC 0xEC163001u

/* FIPS 186-4 P-256 domain parameters (hex, big-endian). */
static const char P_HEX[]  = "FFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF";
static const char B_HEX[]  = "5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B";
static const char GX_HEX[] = "6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296";
static const char GY_HEX[] = "4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5";
static const char N_HEX[]  = "FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551";

/* ---- 256-bit limb helpers (little-endian u32[8]) ---- */

static void l8_zero(u32 *a) { for (int i = 0; i < 8; i++) a[i] = 0; }
static void l8_copy(u32 *d, const u32 *s) { for (int i = 0; i < 8; i++) d[i] = s[i]; }
static bool l8_is_zero(const u32 *a) {
    u32 acc = 0;
    for (int i = 0; i < 8; i++) acc |= a[i];
    return acc == 0;
}
static int l8_cmp(const u32 *a, const u32 *b) {
    for (int i = 7; i >= 0; i--) {
        if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
    }
    return 0;
}
static bool l8_eq(const u32 *a, const u32 *b) { return l8_cmp(a, b) == 0; }

/* out = a - b (mod 2^256); returns borrow out (1 if a < b). */
static u32 l8_sub(u32 *out, const u32 *a, const u32 *b) {
    u64 borrow = 0;
    for (int i = 0; i < 8; i++) {
        u64 d = (u64)a[i] - b[i] - borrow;
        out[i] = (u32)d;
        borrow = (d >> 63) & 1;
    }
    return (u32)borrow;
}
/* out = a + b (mod 2^256); returns carry out. */
static u32 l8_add(u32 *out, const u32 *a, const u32 *b) {
    u64 carry = 0;
    for (int i = 0; i < 8; i++) {
        u64 s = (u64)a[i] + b[i] + carry;
        out[i] = (u32)s;
        carry = s >> 32;
    }
    return (u32)carry;
}

static void bytes_to_l8(u32 *out, const u8 *be) {
    l8_zero(out);
    for (int i = 0; i < 32; i++) {
        u32 bitpos = (u32)(31 - i) * 8;
        out[bitpos / 32] |= (u32)be[i] << (bitpos % 32);
    }
}
static void l8_to_bytes(u8 *be, const u32 *a) {
    for (int i = 0; i < 32; i++) {
        u32 bitpos = (u32)(31 - i) * 8;
        be[i] = (u8)(a[bitpos / 32] >> (bitpos % 32));
    }
}
static int hexval(char c) { return c <= '9' ? c - '0' : c <= 'F' ? c - 'A' + 10 : c - 'a' + 10; }
static void hex_to_l8(u32 *out, const char *hex) {
    u8 be[32];
    for (int i = 0; i < 32; i++) be[i] = (u8)(hexval(hex[2 * i]) * 16 + hexval(hex[2 * i + 1]));
    bytes_to_l8(out, be);
}

/* ---- field arithmetic mod p, Montgomery domain ----
 * A stored fe_t with limbs v represents the integer v * R^-1 mod p,
 * R = 2^256. fe_from_bytes / fe_to_bytes convert at the boundary. */
typedef struct { u32 v[8]; } fe_t;

static u32 g_magic;
static u32 P_L[8];      /* curve prime, raw limbs */
static u32 N_L[8];      /* group order, raw limbs */
static u32 NP0;         /* -p^-1 mod 2^32 */
static u32 R2_L[8];     /* R^2 mod p, raw limbs */
static fe_t FE_B;       /* curve b, Montgomery form */
static fe_t FE_GX, FE_GY;
static fe_t FE_ONE;     /* 1 in Montgomery form (limbs = R mod p) */

/* defined below; ec_init uses it once P_L / NP0 / R2_L exist */
static void fe_from_bytes(fe_t *out, const u8 *be);

static void ec_init(void) {
    if (g_magic == EC_MAGIC) return;
    hex_to_l8(P_L, P_HEX);
    hex_to_l8(N_L, N_HEX);
    /* np0: Newton iteration for inv = p^-1 mod 2^32, then negate. */
    u32 inv = 1;
    for (int i = 0; i < 5; i++) inv = inv * (2u - P_L[0] * inv);
    NP0 = 0u - inv;
    /* R^2 mod p = 2^512 mod p by 512 doublings of 1 (x < p, so
     * 2x < 2p: shift, then conditional subtract on the 9-limb value). */
    u32 x[8];
    l8_zero(x); x[0] = 1;
    for (int it = 0; it < 512; it++) {
        u32 carry = 0;
        for (int i = 0; i < 8; i++) {
            u32 nc = x[i] >> 31;
            x[i] = (x[i] << 1) | carry;
            carry = nc;
        }
        if (carry || l8_cmp(x, P_L) >= 0) {
            u32 d[8];
            u32 borrow = l8_sub(d, x, P_L);
            (void)borrow;   /* 9-limb value minus p always fits */
            l8_copy(x, d);
        }
    }
    l8_copy(R2_L, x);
    /* Montgomery forms of b, G and 1 via fe_from_bytes (it only needs
     * P_L / NP0 / R2_L, all set by now). FE_ONE's limbs end up as
     * R mod p, the stored form of the value 1. */
    {
        u8 be[32];
        for (int i = 0; i < 32; i++) be[i] = (u8)(hexval(B_HEX[2 * i]) * 16 + hexval(B_HEX[2 * i + 1]));
        fe_from_bytes(&FE_B, be);
        for (int i = 0; i < 32; i++) be[i] = (u8)(hexval(GX_HEX[2 * i]) * 16 + hexval(GX_HEX[2 * i + 1]));
        fe_from_bytes(&FE_GX, be);
        for (int i = 0; i < 32; i++) be[i] = (u8)(hexval(GY_HEX[2 * i]) * 16 + hexval(GY_HEX[2 * i + 1]));
        fe_from_bytes(&FE_GY, be);
        for (int i = 0; i < 32; i++) be[i] = 0;
        be[31] = 1;
        fe_from_bytes(&FE_ONE, be);
    }
    g_magic = EC_MAGIC;
}

static void fe_add(fe_t *out, const fe_t *a, const fe_t *b) {
    u32 t[8], d[8];
    u32 carry = l8_add(t, a->v, b->v);
    u32 borrow = l8_sub(d, t, P_L);
    /* keep d iff a+b >= p, i.e. carry set or subtraction did not borrow */
    if (carry || !borrow) l8_copy(out->v, d);
    else l8_copy(out->v, t);
}
static void fe_sub(fe_t *out, const fe_t *a, const fe_t *b) {
    u32 d[8];
    if (l8_sub(d, a->v, b->v)) l8_add(d, d, P_L);   /* wrapped: add p back */
    l8_copy(out->v, d);
}
static bool fe_is_zero(const fe_t *a) { return l8_is_zero(a->v); }
static bool fe_eq(const fe_t *a, const fe_t *b) { return l8_eq(a->v, b->v); }

/* Montgomery product: out = a * b * R^-1 mod p (limb-level). */
static void mont_mul(u32 *out, const u32 *a, const u32 *b) {
    u32 t[18];
    for (int i = 0; i < 18; i++) t[i] = 0;
    for (int i = 0; i < 8; i++) {
        u64 carry = 0;
        for (int j = 0; j < 8; j++) {
            u64 s = (u64)a[i] * b[j] + t[i + j] + carry;
            t[i + j] = (u32)s;
            carry = s >> 32;
        }
        t[i + 8] = (u32)carry;
    }
    for (int i = 0; i < 8; i++) {
        u32 m = t[i] * NP0;
        u64 carry = 0;
        for (int j = 0; j < 8; j++) {
            u64 s = (u64)t[i + j] + (u64)m * P_L[j] + carry;
            t[i + j] = (u32)s;
            carry = s >> 32;
        }
        int k = i + 8;
        while (carry) {
            u64 s = (u64)t[k] + carry;
            t[k] = (u32)s;
            carry = s >> 32;
            k++;
        }
    }
    /* Result is the 9-limb value T = t[8..16] (t[16] is 0 or 1), with
     * T < 2p guaranteed by the Montgomery bound (inputs < p... stored
     * operands are < p, so product < p^2 and reduction yields < 2p).
     * Conditional subtract of p over 9 limbs: compute d = T - p;
     * if t[16] is set, T >= 2^256 > p and d is the answer; else keep
     * d iff t[8..15] >= p limbwise, otherwise keep T. */
    {
        u32 d[8];
        l8_sub(d, t + 8, P_L);
        if (t[16] || l8_cmp(t + 8, P_L) >= 0) l8_copy(out, d);
        else l8_copy(out, t + 8);
    }
}
static void fe_mul(fe_t *out, const fe_t *a, const fe_t *b) { mont_mul(out->v, a->v, b->v); }
static void fe_sqr(fe_t *out, const fe_t *a) { mont_mul(out->v, a->v, a->v); }

static void fe_from_bytes(fe_t *out, const u8 *be) {
    u32 raw[8];
    bytes_to_l8(raw, be);
    mont_mul(out->v, raw, R2_L);   /* raw * R^2 * R^-1 = raw * R (mod p) */
}
static void fe_to_bytes(u8 *be, const fe_t *a) {
    u32 one[8], raw[8];
    l8_zero(one); one[0] = 1;
    mont_mul(raw, a->v, one);      /* a * 1 * R^-1 = raw value */
    l8_to_bytes(be, raw);
}

/* a^(p-2) mod p via square-and-multiply over the bits of P_L - 2. */
static void fe_inv(fe_t *out, const fe_t *a) {
    u32 e[8];
    l8_copy(e, P_L);
    u64 borrow = 0;
    {   /* e = p - 2 */
        u64 d = (u64)e[0] - 2 - borrow;
        e[0] = (u32)d;
        borrow = (d >> 63) & 1;
        for (int i = 1; i < 8; i++) {
            d = (u64)e[i] - borrow;
            e[i] = (u32)d;
            borrow = (d >> 63) & 1;
        }
    }
    fe_t r = FE_ONE, base = *a;
    for (int bit = 255; bit >= 0; bit--) {
        fe_sqr(&r, &r);
        if ((e[bit / 32] >> (bit % 32)) & 1) fe_mul(&r, &r, &base);
    }
    *out = r;
}

/* ---- scalar arithmetic mod n (plain limbs, NOT Montgomery) ----
 * Only a handful of operations per verify/ECDH, so the reduction is
 * binary long division over 9-limb remainders: obviously correct,
 * and ~512 cheap steps per multiply is irrelevant at this call rate. */

typedef struct { u32 v[8]; } sn_t;

/* rem-driven reduction of a bit string: src has `nbits` bits (LE limbs). */
static void sn_reduce_bits(u32 *out, const u32 *src, int nbits) {
    u32 rem[9];
    for (int i = 0; i < 9; i++) rem[i] = 0;
    for (int bi = nbits - 1; bi >= 0; bi--) {
        u32 bit = (src[bi / 32] >> (bi % 32)) & 1;
        u32 carry = bit;
        for (int i = 0; i < 9; i++) {
            u32 nc = rem[i] >> 31;
            rem[i] = (rem[i] << 1) | carry;
            carry = nc;
        }
        /* rem < 2n here: subtract n once if rem >= n (9-limb compare) */
        bool ge;
        if (rem[8]) ge = true;
        else ge = l8_cmp(rem, N_L) >= 0;
        if (ge) {
            u64 borrow = 0;
            for (int i = 0; i < 8; i++) {
                u64 d = (u64)rem[i] - N_L[i] - borrow;
                rem[i] = (u32)d;
                borrow = (d >> 63) & 1;
            }
            rem[8] -= (u32)borrow;
        }
    }
    l8_copy(out, rem);
}
static void sn_mod(sn_t *out, const sn_t *a) { sn_reduce_bits(out->v, a->v, 256); }
static void sn_mul(sn_t *out, const sn_t *a, const sn_t *b) {
    u32 p[16];
    for (int i = 0; i < 16; i++) p[i] = 0;
    for (int i = 0; i < 8; i++) {
        u64 carry = 0;
        for (int j = 0; j < 8; j++) {
            u64 s = (u64)a->v[i] * b->v[j] + p[i + j] + carry;
            p[i + j] = (u32)s;
            carry = s >> 32;
        }
        p[i + 8] = (u32)carry;
    }
    sn_reduce_bits(out->v, p, 512);
}
/* Fermat inversion: a^(n-2) mod n, n prime. a must be nonzero. */
static void sn_inv(sn_t *out, const sn_t *a) {
    u32 e[8];
    l8_copy(e, N_L);
    u64 borrow = 0;
    {
        u64 d = (u64)e[0] - 2 - borrow;
        e[0] = (u32)d;
        borrow = (d >> 63) & 1;
        for (int i = 1; i < 8; i++) {
            d = (u64)e[i] - borrow;
            e[i] = (u32)d;
            borrow = (d >> 63) & 1;
        }
    }
    sn_t r, base = *a;
    l8_zero(r.v); r.v[0] = 1;
    for (int bit = 255; bit >= 0; bit--) {
        sn_mul(&r, &r, &r);
        if ((e[bit / 32] >> (bit % 32)) & 1) sn_mul(&r, &r, &base);
    }
    *out = r;
}
static bool sn_in_range(const sn_t *a) {   /* 1 <= a < n */
    return !l8_is_zero(a->v) && l8_cmp(a->v, N_L) < 0;
}

/* ---- points: Jacobian coordinates over fe_t, affine z == 1 for G/Q ---- */

typedef struct { fe_t x, y, z; bool inf; } pt_t;

static void pt_set_inf(pt_t *p) {
    l8_zero(p->x.v); l8_zero(p->y.v); l8_zero(p->z.v);
    p->inf = true;
}

/* Doubling, EFD dbl-2001-b (uses a = -3). */
static void pt_double(pt_t *r, const pt_t *p) {
    if (p->inf || fe_is_zero(&p->y)) { pt_set_inf(r); return; }
    fe_t delta, gamma, beta, alpha, t1, t2, x3, y3, z3;
    fe_sqr(&delta, &p->z);
    fe_sqr(&gamma, &p->y);
    fe_mul(&beta, &p->x, &gamma);
    fe_sub(&t1, &p->x, &delta);
    fe_add(&t2, &p->x, &delta);
    fe_mul(&alpha, &t1, &t2);
    fe_add(&t1, &alpha, &alpha);
    fe_add(&alpha, &t1, &alpha);                    /* alpha = 3*(...) */
    fe_add(&t1, &beta, &beta);
    fe_add(&t1, &t1, &t1);                          /* t1 = 4*beta */
    fe_sqr(&x3, &alpha);
    fe_add(&t2, &t1, &t1);                          /* t2 = 8*beta */
    fe_sub(&x3, &x3, &t2);
    fe_add(&t2, &p->y, &p->z);
    fe_sqr(&z3, &t2);
    fe_sub(&z3, &z3, &gamma);
    fe_sub(&z3, &z3, &delta);
    fe_sub(&t2, &t1, &x3);
    fe_mul(&y3, &alpha, &t2);
    fe_sqr(&t1, &gamma);
    fe_add(&t1, &t1, &t1);
    fe_add(&t1, &t1, &t1);
    fe_add(&t1, &t1, &t1);                          /* t1 = 8*gamma^2 */
    fe_sub(&y3, &y3, &t1);
    r->x = x3; r->y = y3; r->z = z3; r->inf = false;
}

/* Mixed addition r = p (Jacobian) + q (affine, Montgomery coords).
 * EFD madd: H == 0 resolves to doubling (same point) or infinity. */
static void pt_add_affine(pt_t *r, const pt_t *p, const fe_t *qx, const fe_t *qy) {
    if (p->inf) {
        r->x = *qx; r->y = *qy; r->z = FE_ONE; r->inf = false;
        return;
    }
    fe_t z1z1, u2, s2, h, hh, i4, j, rr, v, x3, y3, z3, t;
    fe_sqr(&z1z1, &p->z);
    fe_mul(&u2, qx, &z1z1);
    fe_mul(&s2, qy, &p->z);
    fe_mul(&s2, &s2, &z1z1);
    fe_sub(&h, &u2, &p->x);
    fe_sub(&rr, &s2, &p->y);
    if (fe_is_zero(&h)) {
        if (fe_is_zero(&rr)) { pt_double(r, p); return; }
        pt_set_inf(r);
        return;
    }
    fe_sqr(&hh, &h);
    fe_add(&i4, &hh, &hh);
    fe_add(&i4, &i4, &i4);                          /* I = 4*HH */
    fe_mul(&j, &h, &i4);
    fe_add(&rr, &rr, &rr);                          /* r = 2*(S2 - Y1) */
    fe_mul(&v, &p->x, &i4);
    fe_sqr(&x3, &rr);
    fe_sub(&x3, &x3, &j);
    fe_add(&t, &v, &v);
    fe_sub(&x3, &x3, &t);                           /* X3 = r^2 - J - 2V */
    fe_sub(&t, &v, &x3);
    fe_mul(&y3, &rr, &t);
    fe_mul(&t, &p->y, &j);
    fe_add(&t, &t, &t);                             /* 2*Y1*J */
    fe_sub(&y3, &y3, &t);
    fe_add(&t, &p->z, &h);
    fe_sqr(&z3, &t);
    fe_sub(&z3, &z3, &z1z1);
    fe_sub(&z3, &z3, &hh);                          /* Z3 = 2*Z1*H */
    r->x = x3; r->y = y3; r->z = z3; r->inf = false;
}

static void pt_to_affine(fe_t *ax, fe_t *ay, const pt_t *p) {
    fe_t zinv, zinv2;
    fe_inv(&zinv, &p->z);
    fe_sqr(&zinv2, &zinv);
    fe_mul(ax, &p->x, &zinv2);
    fe_mul(&zinv, &zinv, &zinv2);
    fe_mul(ay, &p->y, &zinv);
}

/* out = k * (ax, ay); k given as raw limbs, may be 0 (-> infinity).
 * (ax, ay) are Montgomery-form affine coordinates. */
static void pt_mul(pt_t *out, const u32 *k, const fe_t *ax, const fe_t *ay) {
    pt_t r;
    pt_set_inf(&r);
    for (int bit = 255; bit >= 0; bit--) {
        if (!r.inf) pt_double(&r, &r);
        if ((k[bit / 32] >> (bit % 32)) & 1) pt_add_affine(&r, &r, ax, ay);
    }
    *out = r;
}

/* ---- public API ---- */

bool ec_p256_point_on_curve(const u8 x[32], const u8 y[32]) {
    ec_init();
    u32 xl[8], yl[8];
    bytes_to_l8(xl, x);
    bytes_to_l8(yl, y);
    if (l8_cmp(xl, P_L) >= 0 || l8_cmp(yl, P_L) >= 0) return false;
    fe_t fx, fy, lhs, rhs, t;
    fe_from_bytes(&fx, x);
    fe_from_bytes(&fy, y);
    fe_sqr(&lhs, &fy);
    fe_sqr(&t, &fx);
    fe_mul(&rhs, &t, &fx);                          /* x^3 */
    fe_add(&t, &fx, &fx);
    fe_add(&t, &t, &fx);                            /* 3x */
    fe_sub(&rhs, &rhs, &t);
    fe_add(&rhs, &rhs, &FE_B);
    return fe_eq(&lhs, &rhs);
}

bool ec_p256_scalarmult(u8 out_x[32], u8 out_y[32], const u8 k[32],
                        const u8 px[32], const u8 py[32]) {
    ec_init();
    if (!ec_p256_point_on_curve(px, py)) return false;
    sn_t sk;
    bytes_to_l8(sk.v, k);
    sn_mod(&sk, &sk);
    if (l8_is_zero(sk.v)) return false;
    fe_t fx, fy, ax, ay;
    fe_from_bytes(&fx, px);
    fe_from_bytes(&fy, py);
    pt_t r;
    pt_mul(&r, sk.v, &fx, &fy);
    if (r.inf) return false;   /* cannot happen for 1 <= k < n on a prime-order curve */
    pt_to_affine(&ax, &ay, &r);
    fe_to_bytes(out_x, &ax);
    fe_to_bytes(out_y, &ay);
    return true;
}

bool ec_p256_base_mul(u8 out_x[32], u8 out_y[32], const u8 k[32]) {
    ec_init();
    sn_t sk;
    bytes_to_l8(sk.v, k);
    sn_mod(&sk, &sk);
    if (l8_is_zero(sk.v)) return false;
    pt_t r;
    pt_mul(&r, sk.v, &FE_GX, &FE_GY);
    if (r.inf) return false;
    fe_t ax, ay;
    pt_to_affine(&ax, &ay, &r);
    fe_to_bytes(out_x, &ax);
    fe_to_bytes(out_y, &ay);
    return true;
}

bool ec_p256_ecdsa_verify(const u8 pub_x[32], const u8 pub_y[32],
                          const u8 digest[32], const u8 r[32], const u8 s[32]) {
    ec_init();
    if (!ec_p256_point_on_curve(pub_x, pub_y)) return false;
    sn_t sr, ss, e, w, u1, u2;
    bytes_to_l8(sr.v, r);
    bytes_to_l8(ss.v, s);
    if (!sn_in_range(&sr) || !sn_in_range(&ss)) return false;
    bytes_to_l8(e.v, digest);
    sn_mod(&e, &e);
    sn_inv(&w, &ss);
    sn_mul(&u1, &e, &w);
    sn_mul(&u2, &sr, &w);
    fe_t qx, qy;
    fe_from_bytes(&qx, pub_x);
    fe_from_bytes(&qy, pub_y);
    pt_t p1, p2, sum;
    pt_mul(&p1, u1.v, &FE_GX, &FE_GY);              /* u1 == 0 -> infinity, fine */
    pt_mul(&p2, u2.v, &qx, &qy);
    if (p2.inf) sum = p1;
    else if (p1.inf) sum = p2;
    else {
        fe_t ax, ay;
        pt_to_affine(&ax, &ay, &p2);
        pt_add_affine(&sum, &p1, &ax, &ay);
    }
    if (sum.inf) return false;
    fe_t fx, fy;
    pt_to_affine(&fx, &fy, &sum);
    u8 xb[32];
    fe_to_bytes(xb, &fx);
    sn_t sx;
    bytes_to_l8(sx.v, xb);
    sn_mod(&sx, &sx);
    return l8_eq(sx.v, sr.v);
}

bool ec_p256_ecdh(u8 shared_x[32], const u8 my_priv[32],
                  const u8 peer_x[32], const u8 peer_y[32]) {
    u8 sink_y[32];
    return ec_p256_scalarmult(shared_x, sink_y, my_priv, peer_x, peer_y);
}
