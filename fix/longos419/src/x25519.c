/* O163 step 2: X25519 — see x25519.h for the design notes.
 * Field elements: five u64 limbs, limb i holds bits [51*i, 51*i+51).
 * Invariant: after fe_carry(), every limb is <= 2^51; raw add/sub
 * results stay < 2^53 and every multiply normalizes its inputs first,
 * so __uint128_t accumulators (worst case ~2^109 in fe_mul) never
 * overflow. */
#include "x25519.h"

#define M51 ((((u64)1) << 51) - 1)

typedef struct { u64 v[5]; } fe_t;

static void fe_copy(fe_t *d, const fe_t *s) { for (int i = 0; i < 5; i++) d->v[i] = s->v[i]; }
static void fe_zero(fe_t *h) { for (int i = 0; i < 5; i++) h->v[i] = 0; }
static void fe_one(fe_t *h) { h->v[0] = 1; for (int i = 1; i < 5; i++) h->v[i] = 0; }

/* Carry-normalize in place; afterwards all limbs <= 2^51. */
static void fe_carry(fe_t *h) {
    u64 c;
    c = h->v[0] >> 51; h->v[0] &= M51; h->v[1] += c;
    c = h->v[1] >> 51; h->v[1] &= M51; h->v[2] += c;
    c = h->v[2] >> 51; h->v[2] &= M51; h->v[3] += c;
    c = h->v[3] >> 51; h->v[3] &= M51; h->v[4] += c;
    c = h->v[4] >> 51; h->v[4] &= M51; h->v[0] += c * 19;
    c = h->v[0] >> 51; h->v[0] &= M51; h->v[1] += c;
}

static void fe_add(fe_t *h, const fe_t *f, const fe_t *g) {
    for (int i = 0; i < 5; i++) h->v[i] = f->v[i] + g->v[i];
}

/* h = f - g. Inputs are normalized copies plus 2p, so no limb can
 * underflow: 2p limbs are (2^52-38, 2^52-2, 2^52-2, 2^52-2, 2^52-2). */
static void fe_sub(fe_t *h, const fe_t *f, const fe_t *g) {
    fe_t a, b;
    fe_copy(&a, f); fe_copy(&b, g);
    fe_carry(&a); fe_carry(&b);
    h->v[0] = a.v[0] + ((((u64)1) << 52) - 38) - b.v[0];
    for (int i = 1; i < 5; i++)
        h->v[i] = a.v[i] + ((((u64)1) << 52) - 2) - b.v[i];
}

static void fe_mul(fe_t *h, const fe_t *f, const fe_t *g) {
    fe_t a, b;
    __uint128_t s[5];
    fe_copy(&a, f); fe_copy(&b, g);
    fe_carry(&a); fe_carry(&b);
    for (int i = 0; i < 5; i++) s[i] = 0;
    for (int i = 0; i < 5; i++) {
        for (int j = 0; j < 5; j++) {
            __uint128_t prod = (__uint128_t)a.v[i] * b.v[j];
            if (i + j < 5) s[i + j] += prod;
            else           s[i + j - 5] += prod * 19;
        }
    }
    for (int i = 0; i < 4; i++) {
        h->v[i] = (u64)s[i] & M51;
        s[i + 1] += s[i] >> 51;
    }
    h->v[4] = (u64)s[4] & M51;
    h->v[0] += (u64)(s[4] >> 51) * 19;
    fe_carry(h);
}

static void fe_sq(fe_t *h, const fe_t *f) { fe_mul(h, f, f); }

/* h = f * m for a small constant m (the ladder's a24 = 121665). */
static void fe_mul_small(fe_t *h, const fe_t *f, u64 m) {
    fe_t a;
    __uint128_t s[5];
    fe_copy(&a, f);
    fe_carry(&a);
    for (int i = 0; i < 5; i++) s[i] = (__uint128_t)a.v[i] * m;
    for (int i = 0; i < 4; i++) {
        h->v[i] = (u64)s[i] & M51;
        s[i + 1] += s[i] >> 51;
    }
    h->v[4] = (u64)s[4] & M51;
    h->v[0] += (u64)(s[4] >> 51) * 19;
    fe_carry(h);
}

/* h = f^(p-2) mod p, Fermat inversion. Exponent p-2 = 2^255 - 21 as
 * little-endian bytes; bit loop from bit 254 down (bit 254 is the
 * leading set bit). */
static void fe_inv(fe_t *h, const fe_t *f) {
    static const u8 EXP[32] = {
        0xEB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F
    };
    fe_t r;
    fe_one(&r);
    for (int i = 254; i >= 0; i--) {
        fe_sq(&r, &r);
        if ((EXP[i >> 3] >> (i & 7)) & 1) fe_mul(&r, &r, f);
    }
    fe_copy(h, &r);
}

/* Swap f and g iff b == 1 (mask arithmetic, no data-dependent branch
 * on the values themselves). */
static void fe_cswap(fe_t *f, fe_t *g, u64 b) {
    u64 mask = (u64)0 - b;
    for (int i = 0; i < 5; i++) {
        u64 t = mask & (f->v[i] ^ g->v[i]);
        f->v[i] ^= t;
        g->v[i] ^= t;
    }
}

static void fe_frombytes(fe_t *h, const u8 in[32]) {
    u8 buf[32];
    for (int i = 0; i < 32; i++) buf[i] = in[i];
    buf[31] &= 0x7F;    /* RFC 7748: u-coordinate bit 255 is ignored */
    fe_zero(h);
    /* Each byte is ORed in whole at its bit position; a byte that
     * straddles a limb boundary leaves its high bits above bit 51 of
     * the limb word, which fe_carry() folds upward (the represented
     * integer is unchanged). Adding a separate spill term here would
     * count those bits twice. */
    for (int i = 0; i < 32; i++) {
        int bitpos = i * 8, limb = bitpos / 51, off = bitpos % 51;
        h->v[limb] |= (u64)buf[i] << off;
    }
}

/* Fully reduce (canonical representative in [0, p)) and serialize
 * little-endian. After fe_carry the value is < 2^255, so a single
 * conditional subtraction of p suffices. */
static void fe_tobytes(u8 out[32], const fe_t *f) {
    static const u64 P[5] = {
        ((((u64)1) << 51) - 19), M51, M51, M51, M51
    };
    fe_t h;
    fe_copy(&h, f);
    fe_carry(&h);
    fe_carry(&h);
    /* d = h - p with per-limb borrow; take d iff no final borrow. */
    {
        u64 d[5];
        u64 borrow = 0;
        for (int i = 0; i < 5; i++) {
            u64 diff = h.v[i] - P[i] - borrow;
            d[i] = diff;
            borrow = (diff >> 63) & 1;
        }
        if (!borrow) for (int i = 0; i < 5; i++) h.v[i] = d[i];
    }
    for (int i = 0; i < 32; i++) {
        int bitpos = i * 8, limb = bitpos / 51, off = bitpos % 51;
        u64 w = h.v[limb] >> off;
        if (off > 43 && limb < 4)
            w |= h.v[limb + 1] << (51 - off);
        out[i] = (u8)w;
    }
}

bool x25519_output_all_zero(const u8 v[32]) {
    u8 acc = 0;
    for (int i = 0; i < 32; i++) acc |= v[i];
    return acc == 0;
}

bool x25519(u8 out[32], const u8 scalar[32], const u8 u[32]) {
    u8 k[32];
    fe_t x1, x2, z2, x3, z3;
    fe_t A, AA, B, BB, E, C, D, DA, CB, t;
    u64 swap = 0;

    for (int i = 0; i < 32; i++) k[i] = scalar[i];
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;

    fe_frombytes(&x1, u);
    fe_copy(&x3, &x1);
    fe_one(&x2);
    fe_zero(&z2);
    fe_one(&z3);

    /* RFC 7748 section 5 Montgomery ladder, a24 = 121665. */
    for (int i = 254; i >= 0; i--) {
        u64 kt = (u64)((k[i >> 3] >> (i & 7)) & 1);
        swap ^= kt;
        fe_cswap(&x2, &x3, swap);
        fe_cswap(&z2, &z3, swap);
        swap = kt;

        fe_add(&A, &x2, &z2);
        fe_sq(&AA, &A);
        fe_sub(&B, &x2, &z2);
        fe_sq(&BB, &B);
        fe_sub(&E, &AA, &BB);
        fe_add(&C, &x3, &z3);
        fe_sub(&D, &x3, &z3);
        fe_mul(&DA, &D, &A);
        fe_mul(&CB, &C, &B);
        fe_add(&t, &DA, &CB);
        fe_sq(&x3, &t);
        fe_sub(&t, &DA, &CB);
        fe_sq(&t, &t);
        fe_mul(&z3, &x1, &t);
        fe_mul(&x2, &AA, &BB);
        fe_mul_small(&t, &E, 121665);
        fe_add(&t, &AA, &t);
        fe_mul(&z2, &E, &t);
    }
    fe_cswap(&x2, &x3, swap);
    fe_cswap(&z2, &z3, swap);

    fe_inv(&z2, &z2);
    fe_mul(&x2, &x2, &z2);
    fe_tobytes(out, &x2);
    return !x25519_output_all_zero(out);
}

bool x25519_base(u8 out[32], const u8 scalar[32]) {
    u8 nine[32];
    nine[0] = 9;
    for (int i = 1; i < 32; i++) nine[i] = 0;
    return x25519(out, scalar, nine);
}
