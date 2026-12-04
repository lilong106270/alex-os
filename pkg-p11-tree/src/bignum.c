/* O33: bignum — see bignum.h. */
#include "bignum.h"

void bn_zero(bn_t *a) { for (int i = 0; i < BN_LIMBS; i++) a->w[i] = 0; }

void bn_from_bytes(bn_t *a, const u8 *be, u32 len) {
    bn_zero(a);
    for (u32 i = 0; i < len; i++) {
        u32 bitpos = (len - 1 - i) * 8;
        u32 limb = bitpos / 32;
        if (limb >= BN_LIMBS) continue;   /* oversize input: top bytes dropped (callers size-check) */
        a->w[limb] |= (u32)be[i] << (bitpos % 32);
    }
}

void bn_to_bytes(const bn_t *a, u8 *be, u32 len) {
    for (u32 i = 0; i < len; i++) {
        u32 bitpos = (len - 1 - i) * 8;
        u32 limb = bitpos / 32;
        be[i] = limb < BN_LIMBS ? (u8)(a->w[limb] >> (bitpos % 32)) : 0;
    }
}

int bn_cmp(const bn_t *a, const bn_t *b) {
    for (int i = BN_LIMBS - 1; i >= 0; i--) {
        if (a->w[i] != b->w[i]) return a->w[i] > b->w[i] ? 1 : -1;
    }
    return 0;
}

bool bn_is_zero(const bn_t *a) {
    u32 acc = 0;
    for (int i = 0; i < BN_LIMBS; i++) acc |= a->w[i];
    return acc == 0;
}

u32 bn_bits(const bn_t *a) {
    for (int i = BN_LIMBS - 1; i >= 0; i--) {
        if (a->w[i]) {
            u32 b = 32;
            u32 v = a->w[i];
            while (!(v & 0x80000000u)) { v <<= 1; b--; }
            return (u32)i * 32 + b;
        }
    }
    return 0;
}

/* rem/sub helpers on BN_LIMBS+1 limbs: the running remainder stays
 * below 2*mod, needing one extra limb of headroom. */
#define RL (BN_LIMBS + 1)
static int rl_cmp(const u32 *r, const bn_t *m) {
    if (r[BN_LIMBS]) return 1;
    for (int i = BN_LIMBS - 1; i >= 0; i--) {
        if (r[i] != m->w[i]) return r[i] > m->w[i] ? 1 : -1;
    }
    return 0;
}
static void rl_sub(u32 *r, const bn_t *m) {
    u64 borrow = 0;
    for (int i = 0; i < BN_LIMBS; i++) {
        u64 d = (u64)r[i] - m->w[i] - borrow;
        r[i] = (u32)d;
        borrow = (d >> 63) & 1;   /* wrapped negative -> borrow */
    }
    r[BN_LIMBS] -= (u32)borrow;
}
static void rl_shl1(u32 *r, u32 bit_in) {
    u32 carry = bit_in;
    for (int i = 0; i < RL; i++) {
        u32 nc = r[i] >> 31;
        r[i] = (r[i] << 1) | carry;
        carry = nc;
    }
}

/* Reduce a bit string (given as a bit source callback-free array of
 * limbs, little-endian, nbits total) modulo mod. */
static void reduce_bits(bn_t *out, const u32 *src, u32 nbits, const bn_t *mod) {
    u32 rem[RL];
    for (int i = 0; i < RL; i++) rem[i] = 0;
    for (u32 bi = nbits; bi-- > 0; ) {
        u32 bit = (src[bi / 32] >> (bi % 32)) & 1;
        rl_shl1(rem, bit);
        if (rl_cmp(rem, mod) >= 0) rl_sub(rem, mod);
    }
    for (int i = 0; i < BN_LIMBS; i++) out->w[i] = rem[i];
}

void bn_mod(bn_t *out, const bn_t *a, const bn_t *mod) {
    if (bn_is_zero(mod)) { bn_zero(out); return; }
    reduce_bits(out, a->w, BN_LIMBS * 32, mod);
}

static void bn_mul_wide(u32 *p /* 2*BN_LIMBS */, const bn_t *a, const bn_t *b) {
    for (int i = 0; i < 2 * BN_LIMBS; i++) p[i] = 0;
    for (int i = 0; i < BN_LIMBS; i++) {
        if (!a->w[i]) continue;
        u64 carry = 0;
        for (int j = 0; j < BN_LIMBS; j++) {
            u64 t = (u64)a->w[i] * b->w[j] + p[i + j] + carry;
            p[i + j] = (u32)t;
            carry = t >> 32;
        }
        p[i + BN_LIMBS] = (u32)carry;
    }
}

static void bn_modmul(bn_t *out, const bn_t *a, const bn_t *b, const bn_t *mod) {
    static u32 p[2 * BN_LIMBS];
    bn_mul_wide(p, a, b);
    reduce_bits(out, p, 2 * BN_LIMBS * 32, mod);
}

void bn_modexp(bn_t *out, const bn_t *base, const u8 *exp_be, u32 exp_len, const bn_t *mod) {
    bn_t result, b;
    bn_zero(&result);
    result.w[0] = 1;
    bn_mod(&b, base, mod);
    if (bn_cmp(&result, mod) >= 0) bn_mod(&result, &result, mod);  /* mod == 1 case */
    /* MSB-first square-and-multiply over the exponent bytes */
    for (u32 i = 0; i < exp_len; i++) {
        for (int bit = 7; bit >= 0; bit--) {
            bn_modmul(&result, &result, &result, mod);
            if ((exp_be[i] >> bit) & 1) bn_modmul(&result, &result, &b, mod);
        }
    }
    *out = result;
}
