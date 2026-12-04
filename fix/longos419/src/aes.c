/* O33: AES-128 — see aes.h. State is kept column-major like FIPS-197:
 * state[r][c] = block[c*4 + r]. */
#include "aes.h"

static u8 sbox[256], inv_sbox[256];
static bool tables_ready;

static u8 gf_mul(u8 a, u8 b) {
    u8 r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = (u8)((a << 1) ^ ((a & 0x80) ? 0x1B : 0));
        b >>= 1;
    }
    return r;
}

static void build_tables(void) {
    if (tables_ready) return;
    /* sbox[x] = affine(x^-1) in GF(2^8) mod x^8+x^4+x^3+x+1 */
    for (int x = 0; x < 256; x++) {
        u8 inv = 0;
        if (x) {
            /* brute-force inverse: tiny one-time cost, definitionally right */
            for (int y = 1; y < 256; y++) if (gf_mul((u8)x, (u8)y) == 1) { inv = (u8)y; break; }
        }
        u8 s = inv;
        s ^= (u8)((inv << 1) | (inv >> 7));
        s ^= (u8)((inv << 2) | (inv >> 6));
        s ^= (u8)((inv << 3) | (inv >> 5));
        s ^= (u8)((inv << 4) | (inv >> 4));
        s ^= 0x63;
        sbox[x] = s;
        inv_sbox[s] = (u8)x;
    }
    tables_ready = true;
}

static const u8 RCON[10] = { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36 };

/* Key expansion shared by AES-128 (nk=4, rounds=10) and AES-256
 * (nk=8, rounds=14); FIPS-197 §5.2. AES-256 adds a plain SubWord at
 * i % nk == 4. Also derives irk[]: InvMixColumns applied to the
 * round keys 1..rounds-1 for the equivalent inverse cipher. */
static void expand(u8 *rk, u8 *irk, const u8 *key, int nk, int rounds) {
    build_tables();
    int words = 4 * (rounds + 1);
    for (int i = 0; i < nk * 4; i++) rk[i] = key[i];
    for (int i = nk; i < words; i++) {
        u8 t[4] = { rk[(i - 1) * 4], rk[(i - 1) * 4 + 1], rk[(i - 1) * 4 + 2], rk[(i - 1) * 4 + 3] };
        if (i % nk == 0) {
            u8 r0 = t[0];
            t[0] = (u8)(sbox[t[1]] ^ RCON[i / nk - 1]);
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[r0];
        } else if (nk > 6 && i % nk == 4) {
            t[0] = sbox[t[0]]; t[1] = sbox[t[1]]; t[2] = sbox[t[2]]; t[3] = sbox[t[3]];
        }
        for (int k = 0; k < 4; k++) rk[i * 4 + k] = (u8)(rk[(i - nk) * 4 + k] ^ t[k]);
    }
    for (int i = 0; i < words * 4; i++) irk[i] = rk[i];
    for (int round = 1; round < rounds; round++) {
        u8 *k = irk + round * 16;
        for (int col = 0; col < 4; col++) {
            u8 *s = k + col * 4;
            u8 a0 = s[0], a1 = s[1], a2 = s[2], a3 = s[3];
            s[0] = (u8)(gf_mul(a0, 14) ^ gf_mul(a1, 11) ^ gf_mul(a2, 13) ^ gf_mul(a3, 9));
            s[1] = (u8)(gf_mul(a0, 9) ^ gf_mul(a1, 14) ^ gf_mul(a2, 11) ^ gf_mul(a3, 13));
            s[2] = (u8)(gf_mul(a0, 13) ^ gf_mul(a1, 9) ^ gf_mul(a2, 14) ^ gf_mul(a3, 11));
            s[3] = (u8)(gf_mul(a0, 11) ^ gf_mul(a1, 13) ^ gf_mul(a2, 9) ^ gf_mul(a3, 14));
        }
    }
}

void aes128_init(aes128_ctx *c, const u8 key[16]) { expand(c->rk, c->irk, key, 4, 10); }
void aes256_init(aes256_ctx *c, const u8 key[32]) { expand(c->rk, c->irk, key, 8, 14); }

static u8 xtime(u8 x) { return (u8)((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }

static void add_rk(u8 st[16], const u8 *rk) { for (int i = 0; i < 16; i++) st[i] ^= rk[i]; }
static void sub_bytes(u8 st[16]) { for (int i = 0; i < 16; i++) st[i] = sbox[st[i]]; }
static void inv_sub_bytes(u8 st[16]) { for (int i = 0; i < 16; i++) st[i] = inv_sbox[st[i]]; }
static void shift_rows(u8 st[16]) {
    u8 t;
    t = st[1]; st[1] = st[5]; st[5] = st[9]; st[9] = st[13]; st[13] = t;         /* row 1 <<1 */
    t = st[2]; st[2] = st[10]; st[10] = t; t = st[6]; st[6] = st[14]; st[14] = t; /* row 2 <<2 */
    t = st[15]; st[15] = st[11]; st[11] = st[7]; st[7] = st[3]; st[3] = t;       /* row 3 <<3 */
}
static void inv_shift_rows(u8 st[16]) {
    u8 t;
    t = st[13]; st[13] = st[9]; st[9] = st[5]; st[5] = st[1]; st[1] = t;         /* row 1 >>1 */
    t = st[2]; st[2] = st[10]; st[10] = t; t = st[6]; st[6] = st[14]; st[14] = t; /* row 2 >>2 */
    t = st[3]; st[3] = st[7]; st[7] = st[11]; st[11] = st[15]; st[15] = t;       /* row 3 >>3 */
}
static void mix_columns(u8 st[16]) {
    for (int col = 0; col < 4; col++) {
        u8 *s = st + col * 4;
        u8 a0 = s[0], a1 = s[1], a2 = s[2], a3 = s[3];
        s[0] = (u8)(xtime(a0) ^ (xtime(a1) ^ a1) ^ a2 ^ a3);
        s[1] = (u8)(a0 ^ xtime(a1) ^ (xtime(a2) ^ a2) ^ a3);
        s[2] = (u8)(a0 ^ a1 ^ xtime(a2) ^ (xtime(a3) ^ a3));
        s[3] = (u8)((xtime(a0) ^ a0) ^ a1 ^ a2 ^ xtime(a3));
    }
}
static void inv_mix_columns(u8 st[16]) {
    for (int col = 0; col < 4; col++) {
        u8 *s = st + col * 4;
        u8 a0 = s[0], a1 = s[1], a2 = s[2], a3 = s[3];
        s[0] = (u8)(gf_mul(a0, 14) ^ gf_mul(a1, 11) ^ gf_mul(a2, 13) ^ gf_mul(a3, 9));
        s[1] = (u8)(gf_mul(a0, 9) ^ gf_mul(a1, 14) ^ gf_mul(a2, 11) ^ gf_mul(a3, 13));
        s[2] = (u8)(gf_mul(a0, 13) ^ gf_mul(a1, 9) ^ gf_mul(a2, 14) ^ gf_mul(a3, 11));
        s[3] = (u8)(gf_mul(a0, 11) ^ gf_mul(a1, 13) ^ gf_mul(a2, 9) ^ gf_mul(a3, 14));
    }
}

static void encrypt_r(const u8 *rk, int rounds, const u8 in[16], u8 out[16]) {
    u8 st[16];
    for (int i = 0; i < 16; i++) st[i] = in[i];
    add_rk(st, rk);
    for (int round = 1; round < rounds; round++) {
        sub_bytes(st); shift_rows(st); mix_columns(st); add_rk(st, rk + round * 16);
    }
    sub_bytes(st); shift_rows(st); add_rk(st, rk + rounds * 16);
    for (int i = 0; i < 16; i++) out[i] = st[i];
}

static void decrypt_r(const u8 *rk, const u8 *irk, int rounds, const u8 in[16], u8 out[16]) {
    u8 st[16];
    for (int i = 0; i < 16; i++) st[i] = in[i];
    add_rk(st, rk + rounds * 16);
    for (int round = rounds - 1; round >= 1; round--) {
        /* Equivalent inverse cipher (FIPS-197 5.3.5): InvMixColumns on
         * the state comes BEFORE AddRoundKey with the transformed key
         * (dw = IMC(w)); the plain cipher's add-then-mix order is the
         * classic way to get this wrong. */
        inv_shift_rows(st); inv_sub_bytes(st); inv_mix_columns(st); add_rk(st, irk + round * 16);
    }
    inv_shift_rows(st); inv_sub_bytes(st); add_rk(st, rk);
    for (int i = 0; i < 16; i++) out[i] = st[i];
}

void aes128_encrypt_block(const aes128_ctx *c, const u8 in[16], u8 out[16]) { encrypt_r(c->rk, 10, in, out); }
void aes128_decrypt_block(const aes128_ctx *c, const u8 in[16], u8 out[16]) { decrypt_r(c->rk, c->irk, 10, in, out); }
void aes256_encrypt_block(const aes256_ctx *c, const u8 in[16], u8 out[16]) { encrypt_r(c->rk, 14, in, out); }
void aes256_decrypt_block(const aes256_ctx *c, const u8 in[16], u8 out[16]) { decrypt_r(c->rk, c->irk, 14, in, out); }

void aes128_cbc_encrypt(const aes128_ctx *c, u8 iv[16], const u8 *in, u8 *out, u32 len) {
    for (u32 off = 0; off < len; off += 16) {
        u8 blk[16];
        for (int i = 0; i < 16; i++) blk[i] = (u8)(in[off + i] ^ iv[i]);
        aes128_encrypt_block(c, blk, out + off);
        for (int i = 0; i < 16; i++) iv[i] = out[off + i];
    }
}

void aes128_cbc_decrypt(const aes128_ctx *c, u8 iv[16], const u8 *in, u8 *out, u32 len) {
    for (u32 off = 0; off < len; off += 16) {
        u8 saved[16];
        for (int i = 0; i < 16; i++) saved[i] = in[off + i];
        aes128_decrypt_block(c, in + off, out + off);
        for (int i = 0; i < 16; i++) { out[off + i] ^= iv[i]; iv[i] = saved[i]; }
    }
}
