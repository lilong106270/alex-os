/* aacdec.c - self-developed AAC-LC decoder (see aacdec.h).
 * Written from ISO/IEC 14496-3; Huffman/scalefactor-band tables in
 * aacdec_tab.h carry their own provenance notes. No third-party
 * decoder code (no FDK-AAC / FAAD2) was used.
 *
 * Internal math is float for spectra and double for the IMDCT
 * accumulation and all one-time table construction. libm is not
 * available in the kernel, so sin/cos/exp/log/pow and the Bessel
 * I0 for the KBD windows are implemented locally (init-time use,
 * plus a rare large-coefficient fallback). */
#include "aacdec.h"
#include "aacdec_tab.h"

#ifdef AACDEC_HOST_DEBUG
#include <stdio.h>
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while (0)
#endif

/* ---------------------------------------------------------------- */
/* small double helpers (init / rare paths)                          */

#define AAC_PI 3.14159265358979323846


/* sin/cos via Cody-Waite style reduction to [-pi/4, pi/4] and
 * Taylor polynomials; good to ~1 ulp for the arguments used here
 * (window/IMDCT tables, |x| < 16*pi after reduction by k). */
static void d_sincos(double x, double *sn, double *cs) {
    double kd = x * (2.0 / AAC_PI);
    long long k = (long long)(kd + (kd >= 0 ? 0.5 : -0.5));
    double r = x - (double)k * 1.5707963267948966
                 - (double)k * 6.123233995736766e-17;
    double r2 = r * r;
    double s = r * (1.0 + r2 * (-1.0 / 6.0 + r2 * (1.0 / 120.0 +
               r2 * (-1.0 / 5040.0 + r2 * (1.0 / 362880.0 +
               r2 * (-1.0 / 39916800.0 + r2 * (1.0 / 6227020800.0)))))));
    double c = 1.0 + r2 * (-0.5 + r2 * (1.0 / 24.0 +
               r2 * (-1.0 / 720.0 + r2 * (1.0 / 40320.0 +
               r2 * (-1.0 / 3628800.0 + r2 * (1.0 / 479001600.0))))));
    switch ((int)(k & 3)) {
    case 0:  *sn = s;  *cs = c;  break;
    case 1:  *sn = c;  *cs = -s; break;
    case 2:  *sn = -s; *cs = -c; break;
    default: *sn = -c; *cs = s;  break;
    }
}
static double d_sin(double x) { double s, c; d_sincos(x, &s, &c); return s; }
static double d_cos(double x) { double s, c; d_sincos(x, &s, &c); return c; }
static double d_sqrt(double x) {
    if (x <= 0) return 0;
    double g = x > 1 ? x : 1.0;
    for (int i = 0; i < 60; i++) {
        double ng = 0.5 * (g + x / g);
        if (ng == g) break;
        g = ng;
    }
    return g;
}
/* exp for |x| <= ~64 via ln2 split + Taylor. */
static double d_exp(double x) {
    double kd = x / 0.6931471805599453;
    long long k = (long long)(kd + (kd >= 0 ? 0.5 : -0.5));
    double r = x - (double)k * 0.6931471805599453;
    double e = 1.0 + r * (1.0 + r * (0.5 + r * (1.0 / 6.0 +
               r * (1.0 / 24.0 + r * (1.0 / 120.0 + r * (1.0 / 720.0 +
               r * (1.0 / 5040.0 + r * (1.0 / 40320.0 +
               r * (1.0 / 362880.0)))))))));
    /* multiply by 2^k through the exponent field */
    union { double d; u64 u; } v;
    v.d = e;
    long long ex = (long long)(v.u >> 52) + k;
    if (ex <= 0 || ex >= 2047) return 0;
    v.u = (v.u & 0x800FFFFFFFFFFFFFULL) | ((u64)ex << 52);
    return v.d;
}
static double d_log(double x) {
    union { double d; u64 u; } v;
    v.d = x;
    int e = (int)(v.u >> 52) - 1023;
    v.u = (v.u & 0x800FFFFFFFFFFFFFULL) | (1023ULL << 52);
    double m = v.d;                     /* [1, 2) */
    if (m > 1.4142135623730951) { m *= 0.5; e++; }
    double t = (m - 1.0) / (m + 1.0);
    double t2 = t * t;
    double s = t * (1.0 + t2 * (1.0 / 3.0 + t2 * (0.2 +
               t2 * (1.0 / 7.0 + t2 * (1.0 / 9.0 +
               t2 * (1.0 / 11.0 + t2 * (1.0 / 13.0)))))));
    return e * 0.6931471805599453 + 2.0 * s;
}
/* x^(4/3) for x > 0, double. */
static double d_pow43(double x) {
    return d_exp((4.0 / 3.0) * d_log(x));
}
/* Modified Bessel I0 via its power series. */
static double d_bessel_i0(double x) {
    double t = 0.25 * x * x;
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 80; k++) {
        term *= t / ((double)k * (double)k);
        sum += term;
        if (term < 1e-18 * sum) break;
    }
    return sum;
}

/* ---------------------------------------------------------------- */
/* sampling rate / scalefactor band tables                           */

static const int aac_sample_rates[13] = {
    96000, 88200, 64000, 48000, 44100, 32000, 24000,
    22050, 16000, 12000, 11025, 8000, 7350
};
/* table-set index per sampling index: 0=96k,1=64k,2=48k,3=32k,
 * 4=24k,5=16k,6=8k (long and short sets) */
static const int aac_long_set[13]  = { 0, 0, 1, 2, 2, 3, 4, 4, 5, 5, 5, 6, 6 };
static const int aac_short_set[13] = { 0, 0, 0, 2, 2, 2, 4, 4, 5, 5, 5, 6, 6 };
static const unsigned short *const aac_sfb_long_tab[7] = {
    aac_sfb_96_1024, aac_sfb_64_1024, aac_sfb_48_1024, aac_sfb_32_1024,
    aac_sfb_24_1024, aac_sfb_16_1024, aac_sfb_8_1024
};
static const unsigned short *const aac_sfb_short_tab[7] = {
    aac_sfb_96_128, aac_sfb_96_128, aac_sfb_48_128, aac_sfb_48_128,
    aac_sfb_24_128, aac_sfb_16_128, aac_sfb_8_128
};
static const int aac_sfb_long_n[7]  = { 41, 47, 49, 51, 47, 43, 40 };
static const int aac_sfb_short_n[7] = { 12, 12, 14, 14, 15, 15, 15 };

static int sr_index_from_rate(int rate) {
    for (int i = 0; i < 13; i++)
        if (aac_sample_rates[i] == rate) return i;
    /* nearest standard rate wins; tables only exist for these */
    int best = 0;
    for (int i = 1; i < 13; i++) {
        int d0 = rate - aac_sample_rates[best];
        int d1 = rate - aac_sample_rates[i];
        if (d0 < 0) d0 = -d0;
        if (d1 < 0) d1 = -d1;
        if (d1 < d0) best = i;
    }
    return best;
}

/* ---------------------------------------------------------------- */
/* Huffman books                                                     */

/* Book properties from ISO/IEC 14496-3 Table 4.6.2 (noiseless
 * coding): dimension, signedness, largest absolute value. */
static const int hcb_dim[13]    = { 0, 4, 4, 4, 4, 2, 2, 2, 2, 2, 2, 2, 0 };
static const int hcb_signed[13] = { 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 1 };
static const int hcb_lav[13]    = { 0, 1, 1, 2, 2, 4, 4, 7, 7, 12, 12, 16, 60 };
static const int hcb_n[13]      = { 0, 81, 81, 81, 81, 81, 81, 64, 64,
                                    169, 169, 289, 121 };
static const unsigned int *const hcb_codes[13] = {
    0,
    /* codes 1..11 are u16 tables; widened copies are built at init */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    aac_hcscl
};
static const unsigned char *const hcb_lens[13] = {
    0, aac_hl1, aac_hl2, aac_hl3, aac_hl4, aac_hl5, aac_hl6,
    aac_hl7, aac_hl8, aac_hl9, aac_hl10, aac_hl11, aac_hlscl
};
/* u16 code tables 1..11 referenced individually (types differ from
 * the scalefactor book's u32 table). */
static const unsigned short *const hcb_codes16[12] = {
    0, aac_hc1, aac_hc2, aac_hc3, aac_hc4, aac_hc5, aac_hc6,
    aac_hc7, aac_hc8, aac_hc9, aac_hc10, aac_hc11
};

/* Decode tries, built once. A complete prefix code with L leaves
 * has L-1 inner nodes, so 2*289 nodes always suffice per book. */
#define HUFF_MAX_NODES 600
typedef struct { int child0; short sym; short pad; } hnode_t;
static hnode_t huff_nodes[13][HUFF_MAX_NODES];
static int huff_nnodes[13];
static int huff_maxlen[13];

/* ---------------------------------------------------------------- */
/* one-time generated tables                                         */

static float pow43_tab[4097];            /* |q|^(4/3), |q| <= 4096 */
#define GAIN_MIN (-256)
#define GAIN_MAX 512
static float gain_tab[GAIN_MAX - GAIN_MIN + 1];  /* 2^(0.25*i) */
static float win_long[2][2048];          /* [0]=sine, [1]=KBD */
static float win_short[2][256];
static double imdct_cos_long[8192];      /* cos(pi*j/4096), j<8192 */
static double imdct_cos_short[1024];     /* cos(pi*j/512),  j<1024 */
static int g_tables_ready = 0;

/* KBD window variant: 2 = ISO 14496-3 form, Bessel argument
 * pi*alpha*sqrt(1-((2k-N)/N)^2) = (2*pi*alpha/N)*sqrt(k*(N-k)).
 * Variant 1 halves the argument; kept as a compile-time switch
 * because the two readings of the formula circulate - the host
 * PCM comparison against ffmpeg arbitrates (see checkpoint). */
#ifndef AACDEC_KBD_VARIANT
#define AACDEC_KBD_VARIANT 2
#endif

static void build_kbd_half(float *h, int n, double alpha) {
    double lw[1024];
    double sum = 0;
    double f = (AACDEC_KBD_VARIANT == 2 ? 2.0 : 1.0) * alpha * AAC_PI / n;
    for (int i = 0; i < n; i++) {
        double z = f * d_sqrt((double)i * (double)(n - i));
        sum += d_bessel_i0(z);
        lw[i] = sum;
    }
    sum += 1.0;                          /* k = N term, I0(0) = 1 */
    for (int i = 0; i < n; i++)
        h[i] = (float)d_sqrt(lw[i] / sum);
}

static void aacdec_global_init(void) {
    if (g_tables_ready) return;
    g_tables_ready = 1;
    /* Huffman tries */
    for (int b = 1; b <= 12; b++) {
        int nn = 1;                      /* node 0 = root */
        huff_nodes[b][0].child0 = -1;
        huff_nodes[b][0].sym = -1;
        int maxlen = 0;
        for (int i = 0; i < hcb_n[b]; i++) {
            u32 code = (b == 12) ? hcb_codes[12][i]
                                 : (u32)hcb_codes16[b][i];
            int len = hcb_lens[b][i];
            if (len > maxlen) maxlen = len;
            int node = 0;
            for (int bit = len - 1; bit >= 0; bit--) {
                int bbit = (int)((code >> bit) & 1u);
                if (huff_nodes[b][node].child0 < 0) {
                    if (nn + 2 > HUFF_MAX_NODES) break;
                    huff_nodes[b][node].child0 = nn;
                    for (int c = 0; c < 2; c++) {
                        huff_nodes[b][nn + c].child0 = -1;
                        huff_nodes[b][nn + c].sym = -1;
                    }
                    nn += 2;
                }
                node = huff_nodes[b][node].child0 + bbit;
            }
            huff_nodes[b][node].sym = (short)i;
        }
        huff_nnodes[b] = nn;
        huff_maxlen[b] = maxlen;
    }
    /* inverse quantization + scalefactor gain tables */
    pow43_tab[0] = 0;
    for (int i = 1; i <= 4096; i++)
        pow43_tab[i] = (float)d_pow43((double)i);
    for (int i = GAIN_MIN; i <= GAIN_MAX; i++)
        gain_tab[i - GAIN_MIN] = (float)d_exp(0.25 * i * 0.6931471805599453);
    /* windows */
    for (int n = 0; n < 2048; n++)
        win_long[0][n] = (float)d_sin(AAC_PI / 2048.0 * (n + 0.5));
    for (int n = 0; n < 256; n++)
        win_short[0][n] = (float)d_sin(AAC_PI / 256.0 * (n + 0.5));
    {
        float half[1024];
        build_kbd_half(half, 1024, 4.0);
        for (int n = 0; n < 1024; n++) {
            win_long[1][n] = half[n];
            win_long[1][2047 - n] = half[n];
        }
        build_kbd_half(half, 128, 6.0);
        for (int n = 0; n < 128; n++) {
            win_short[1][n] = half[n];
            win_short[1][255 - n] = half[n];
        }
    }
    /* IMDCT cosine tables: entry j = cos(pi*j/(4N)) */
    for (int j = 0; j < 8192; j++)
        imdct_cos_long[j] = d_cos(AAC_PI * j / 4096.0);
    for (int j = 0; j < 1024; j++)
        imdct_cos_short[j] = d_cos(AAC_PI * j / 512.0);
}

/* ---------------------------------------------------------------- */
/* bit reader (MSB first, bounds-checked; overrun is a loud error)   */

typedef struct {
    const u8 *d;
    u32 len;
    u32 pos;        /* next byte to load */
    u32 bitbuf;     /* current byte */
    int bitcnt;     /* unconsumed bits in bitbuf */
    u32 total;      /* total bits consumed */
    int err;
} br_t;

static void br_init(br_t *br, const u8 *d, u32 len) {
    br->d = d; br->len = len; br->pos = 0;
    br->bitbuf = 0; br->bitcnt = 0; br->total = 0; br->err = 0;
}
static u32 br_bits(br_t *br, int n) {
    u32 v = 0;
    while (n > 0) {
        if (br->bitcnt == 0) {
            if (br->pos >= br->len) { br->err = 1; return 0; }
            br->bitbuf = br->d[br->pos++];
            br->bitcnt = 8;
        }
        int take = n < br->bitcnt ? n : br->bitcnt;
        int shift = br->bitcnt - take;
        v = (v << take) | ((br->bitbuf >> shift) & ((1u << take) - 1u));
        br->bitcnt -= take;
        br->total += (u32)take;
        n -= take;
    }
    return v;
}
static int br_bit(br_t *br) { return (int)br_bits(br, 1); }

/* ---------------------------------------------------------------- */
/* Huffman decoding                                                  */

static int huff_decode(br_t *br, int book) {
    int node = 0;
    for (int depth = 0; depth < huff_maxlen[book]; depth++) {
        int bit = br_bit(br);
        if (br->err) return -1;
        int c0 = huff_nodes[book][node].child0;
        if (c0 < 0) return -1;
        node = c0 + bit;
        if (huff_nodes[book][node].sym >= 0)
            return huff_nodes[book][node].sym;
    }
    return -1;
}

/* Unpack a codebook index into dim spectral values (mixed radix,
 * first component most significant; signed books are offset by
 * -lav). Per ISO/IEC 14496-3 noiseless coding tables. */
static void unpack_idx(int book, int idx, int *v) {
    int dim = hcb_dim[book];
    int lav = hcb_lav[book];
    int mod = hcb_signed[book] ? 2 * lav + 1 : lav + 1;
    for (int j = dim - 1; j >= 0; j--) {
        v[j] = idx % mod;
        idx /= mod;
        if (hcb_signed[book]) v[j] -= lav;
    }
}

/* Codebook-11 escape sequence (ISO reference getescape semantics):
 * magnitude = (1<<i) + offset, i = 4 + number of leading one bits. */
static int get_escape(br_t *br, int val, aacdec_t *d) {
    if (val != 16 && val != -16) return val;
    int neg = val < 0;
    int i = 4;
    for (;;) {
        int b = br_bit(br);
        if (br->err) return 0;
        if (!b) break;
        i++;
        if (i > 24) { br->err = 1; return 0; }
    }
    u32 off = br_bits(br, i);
    if (br->err) return 0;
    d->stats.escapes++;
    int mag = (int)((1u << i) + off);
    return neg ? -mag : mag;
}

/* Decode one spectral codeword of the given book into v[dim],
 * including sign bits (unsigned books) and escapes (book 11). */
static int huff_spectral(br_t *br, int book, int *v, aacdec_t *d) {
    int idx = huff_decode(br, book);
    if (idx < 0) return -1;
    unpack_idx(book, idx, v);
    if (!hcb_signed[book]) {
        int dim = hcb_dim[book];
        for (int j = 0; j < dim; j++) {
            if (v[j]) {
                if (br_bit(br)) v[j] = -v[j];
                if (br->err) return -1;
            }
        }
    }
    if (book == 11) {
        v[0] = get_escape(br, v[0], d);
        v[1] = get_escape(br, v[1], d);
        if (br->err) return -1;
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* individual channel stream parsing                                 */

#define CB_ZERO 0
#define CB_NOISE 13
#define CB_INTENSITY 14
#define CB_INTENSITY2 15

static const unsigned short *swb_tab(const aacdec_t *d, int is_short,
                                     int *count) {
    int s = is_short ? aac_short_set[d->sr_index]
                     : aac_long_set[d->sr_index];
    if (count) *count = is_short ? aac_sfb_short_n[s] : aac_sfb_long_n[s];
    return is_short ? aac_sfb_short_tab[s] : aac_sfb_long_tab[s];
}

static int parse_ics_info(br_t *br, aacdec_t *d, aacdec_ch_t *ch) {
    br_bits(br, 1);                      /* ics_reserved_bit */
    ch->window_sequence = (u8)br_bits(br, 2);
    ch->window_shape = (u8)br_bits(br, 1);
    int is_short = ch->window_sequence == 2;
    int n = 0;
    const unsigned short *tab = swb_tab(d, is_short, &n);
    ch->num_swb = (u8)n;
    ch->swb_off[0] = 0;
    for (int i = 0; i < n; i++) ch->swb_off[i + 1] = tab[i];
    if (is_short) {
        ch->max_sfb = (u8)br_bits(br, 4);   /* 4 bits for short */
        u32 grouping = br_bits(br, 7);
        if (br->err) return -2;
        ch->num_windows = 8;
        int g = 0;
        ch->group_len[0] = 1;
        for (int i = 1; i < 8; i++) {
            int sep = (int)((grouping >> (7 - i)) & 1u);
            if (sep == 0) { g++; ch->group_len[g] = 1; }
            else ch->group_len[g]++;
        }
        ch->num_groups = (u8)(g + 1);
    } else {
        ch->max_sfb = (u8)br_bits(br, 6);
        int pred = br_bit(br);           /* predictor_present */
        if (br->err) return -2;
        if (pred) return -3;             /* main prediction/LTP: not LC */
        ch->num_windows = 1;
        ch->num_groups = 1;
        ch->group_len[0] = 1;
    }
    if (ch->max_sfb > ch->num_swb) return -4;
    return 0;
}

static int parse_section_data(br_t *br, aacdec_ch_t *ch) {
    int is_short = ch->window_sequence == 2;
    /* sect_len_incr width: 5 bits for long windows, 3 bits for
     * EIGHT_SHORT (ISO/IEC 14496-3 section_data()); the escape
     * value is all-ones of that width. */
    int esc = is_short ? 7 : 31;
    int ibits = is_short ? 3 : 5;
    for (int g = 0; g < 8; g++)
        for (int sfb = 0; sfb < 64; sfb++) ch->sect_cb[g][sfb] = 0;
    for (int g = 0; g < ch->num_groups; g++) {
        int sfb = 0;
        while (sfb < ch->max_sfb) {
            int cb = (int)br_bits(br, 4);
            if (br->err) return -2;
            if (cb == 12) return -4;     /* reserved codebook */
            int len = 0, incr;
            do {
                incr = (int)br_bits(br, ibits);
                if (br->err) return -2;
                len += incr;
            } while (incr == esc);
            if (sfb + len > ch->max_sfb) return -4;
            /* A zero-length section carries no bands; it is
             * skipped (the reference parser tolerates it and the
             * bits are still consumed, so parsing terminates). */
            for (int i = 0; i < len; i++)
                ch->sect_cb[g][sfb++] = (u8)cb;
        }
    }
    return 0;
}

/* Scalefactor data: three independent DPCM chains (ISO/IEC
 * 14496-3 4.6.2.3.2) - spectral scalefactors seeded with
 * global_gain, intensity positions seeded with 0, and noise
 * energies seeded with global_gain - 90 - 256 whose first band
 * takes the raw 9-bit noise_pcm instead of a Huffman delta.
 * Stored ch->sf[] keeps each chain's raw accumulator value; the
 * -100 exponent offset is applied where the value is used. */
static int parse_scalefactor_data(br_t *br, aacdec_ch_t *ch) {
    int acc_sf = ch->global_gain;
    int acc_is = 0;
    int acc_nrg = ch->global_gain - 90 - 256;
    int noise_seen = 0;
    for (int g = 0; g < ch->num_groups; g++) {
        for (int sfb = 0; sfb < ch->max_sfb; sfb++) {
            int cb = ch->sect_cb[g][sfb];
            ch->sf[g][sfb] = 0;
            if (cb == CB_ZERO) continue;
            if (cb == CB_INTENSITY || cb == CB_INTENSITY2) {
                int idx = huff_decode(br, 12);
                if (idx < 0) return -4;
                acc_is += idx - 60;
                ch->sf[g][sfb] = (short)acc_is;
            } else if (cb == CB_NOISE) {
                if (!noise_seen) {
                    int pcm = (int)br_bits(br, 9);
                    if (br->err) return -2;
                    acc_nrg += pcm;
                    noise_seen = 1;
                } else {
                    int idx = huff_decode(br, 12);
                    if (idx < 0) return -4;
                    acc_nrg += idx - 60;
                }
                ch->sf[g][sfb] = (short)acc_nrg;
            } else {
                int idx = huff_decode(br, 12);
                if (idx < 0) return -4;
                acc_sf += idx - 60;
                ch->sf[g][sfb] = (short)acc_sf;
            }
        }
    }
    return 0;
}

static int parse_pulse(br_t *br, aacdec_ch_t *ch) {
    int n = (int)br_bits(br, 2);
    ch->pulse_start_sfb = (u8)br_bits(br, 6);
    ch->pulse_n = (u8)(n + 1);
    for (int i = 0; i <= n; i++) {
        ch->pulse_off[i] = (u8)br_bits(br, 5);
        ch->pulse_amp[i] = (u8)br_bits(br, 4);
    }
    if (br->err) return -2;
    if (ch->pulse_start_sfb >= ch->num_swb) return -4;
    return 0;
}

static int parse_tns(br_t *br, aacdec_ch_t *ch) {
    int is_short = ch->window_sequence == 2;
    for (int w = 0; w < ch->num_windows; w++) {
        int nf = (int)br_bits(br, is_short ? 1 : 2);
        ch->tns[w].n_filt = (u8)nf;
        if (br->err) return -2;
        if (!nf) continue;
        ch->tns[w].coef_res = (u8)(br_bits(br, 1) + 3);
        if (br->err) return -2;
        int top = ch->num_swb;
        for (int f = 0; f < nf; f++) {
            int length = (int)br_bits(br, is_short ? 4 : 6);
            int start = top - length;
            if (start < 0) return -4;
            ch->tns[w].filt[f].stop_band = (u8)top;
            ch->tns[w].filt[f].start_band = (u8)start;
            top = start;
            int order = (int)br_bits(br, is_short ? 3 : 5);
            ch->tns[w].filt[f].order = (u8)order;
            ch->tns[w].filt[f].direction = 0;
            ch->tns[w].filt[f].compress = 0;
            if (br->err) return -2;
            if (order) {
                ch->tns[w].filt[f].direction = (u8)br_bit(br);
                int comp = br_bit(br);
                ch->tns[w].filt[f].compress = (u8)comp;
                if (br->err) return -2;
                int res2 = ch->tns[w].coef_res - comp;
                for (int t = 0; t < order; t++) {
                    /* the transmitted value is a two's-complement
                     * signed integer of (coef_res - coef_compress)
                     * bits; store it signed. The mapping to a
                     * reflection coefficient happens in
                     * tns_dequant_coef. */
                    int v = (int)br_bits(br, res2);
                    if (v >= (1 << (res2 - 1))) v -= (1 << res2);
                    ch->tns[w].filt[f].coef[t] = (short)v;
                }
                if (br->err) return -2;
            }
        }
    }
    return 0;
}

static int parse_spectral(br_t *br, aacdec_t *d, aacdec_ch_t *ch) {
    int is_short = ch->window_sequence == 2;
    int stride = is_short ? 128 : 1024;
    for (int i = 0; i < 1024; i++) d->quant[i] = 0;
    int wstart = 0;
    for (int g = 0; g < ch->num_groups; g++) {
        for (int sfb = 0; sfb < ch->max_sfb; sfb++) {
            int cb = ch->sect_cb[g][sfb];
            if (cb == CB_ZERO || cb == CB_NOISE || cb >= CB_INTENSITY)
                continue;
            int width = ch->swb_off[sfb + 1] - ch->swb_off[sfb];
            int dim = hcb_dim[cb];
            if (width % dim) return -4;
            for (int w = 0; w < ch->group_len[g]; w++) {
                int base = (wstart + w) * stride + ch->swb_off[sfb];
                for (int i = 0; i < width; i += dim) {
                    int v[4];
                    if (huff_spectral(br, cb, v, d) < 0) return -4;
                    for (int j = 0; j < dim; j++)
                        d->quant[base + i + j] = v[j];
                }
            }
        }
        wstart += ch->group_len[g];
    }
    return 0;
}

static void apply_pulse(aacdec_ch_t *ch, int *quant) {
    if (ch->window_sequence == 2) return;   /* pulse is a long tool */
    int k = ch->swb_off[ch->pulse_start_sfb];
    for (int i = 0; i < ch->pulse_n; i++) {
        k += ch->pulse_off[i];
        if (k >= 1024) return;
        if (quant[k] > 0) quant[k] += ch->pulse_amp[i];
        else quant[k] -= ch->pulse_amp[i];
    }
}

static int decode_ics(br_t *br, aacdec_t *d, aacdec_ch_t *ch, int common) {
    ch->global_gain = (u8)br_bits(br, 8);
    if (br->err) return -2;
    int r;
    if (!common) {
        r = parse_ics_info(br, d, ch);
        if (r) return r;
    }
    r = parse_section_data(br, ch);
    DBG("ics: gain=%d seq=%d shape=%d maxsfb=%d groups=%d sect_r=%d bits=%u\n",
        ch->global_gain, ch->window_sequence, ch->window_shape,
        ch->max_sfb, ch->num_groups, r, br->total);
    if (r) return r;
    r = parse_scalefactor_data(br, ch);
    if (r) return r;
    ch->pulse_present = (u8)br_bit(br);
    if (br->err) return -2;
    if (ch->pulse_present) {
        r = parse_pulse(br, ch);
        if (r) return r;
    }
    ch->tns_present = (u8)br_bit(br);
    if (br->err) return -2;
    if (ch->tns_present) {
        r = parse_tns(br, ch);
        if (r) return r;
        d->stats.tns_frames++;
    }
    int gain_present = br_bit(br);
    if (br->err) return -2;
    if (gain_present) return -3;         /* SSR gain control */
    r = parse_spectral(br, d, ch);
    DBG("ics: sf+tools ok, spectral_r=%d bits=%u\n", r, br->total);
    if (r) return r;
    if (ch->pulse_present) apply_pulse(ch, d->quant);
    return 0;
}

/* ---------------------------------------------------------------- */
/* inverse quantization / rescaling (noise and intensity bands are   */
/* left zero here; noise is generated after both channels exist)     */

static int iquant_rescale(aacdec_t *d, aacdec_ch_t *ch) {
    int is_short = ch->window_sequence == 2;
    int stride = is_short ? 128 : 1024;
    for (int i = 0; i < 1024; i++) ch->spec[i] = 0;
    int wstart = 0;
    for (int g = 0; g < ch->num_groups; g++) {
        for (int sfb = 0; sfb < ch->max_sfb; sfb++) {
            int cb = ch->sect_cb[g][sfb];
            if (cb == CB_ZERO || cb == CB_NOISE || cb >= CB_INTENSITY)
                continue;
            int gi = (int)ch->sf[g][sfb] - 100 - GAIN_MIN;
            if (gi < 0 || gi > GAIN_MAX - GAIN_MIN) return -4;
            float gain = gain_tab[gi];
            int width = ch->swb_off[sfb + 1] - ch->swb_off[sfb];
            for (int w = 0; w < ch->group_len[g]; w++) {
                int base = (wstart + w) * stride + ch->swb_off[sfb];
                for (int i = 0; i < width; i++) {
                    int q = d->quant[base + i];
                    if (!q) continue;
                    int aq = q < 0 ? -q : q;
                    float mag = aq <= 4096 ? pow43_tab[aq]
                                           : (float)d_pow43((double)aq);
                    ch->spec[base + i] = (q < 0 ? -mag : mag) * gain;
                }
            }
        }
        wstart += ch->group_len[g];
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* PNS noise generation. The random sequence itself is             */
/* implementation-defined by the standard; energy per band is what  */
/* the bitstream pins down.                                         */

static float rnd_signed(aacdec_t *d) {
    u32 x = d->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    d->rng = x;
    return (float)(x >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

/* Fill one noise band/window from vec (random values), scaled so
 * the band's total energy equals 2^(0.5 * nrg), where nrg is the
 * noise-energy chain accumulator: the PNS scale amplitude is
 * 2^(0.25 * nrg) with NO scalefactor -100 offset and no width
 * factor (ISO/IEC 14496-3 4.6.7.3). */
static void fill_noise(aacdec_ch_t *ch, int base, int width, int sf,
                       const float *vec) {
    double e = 0;
    for (int i = 0; i < width; i++) e += (double)vec[i] * vec[i];
    if (e <= 0) return;
    double amp = (sf >= GAIN_MIN && sf <= GAIN_MAX)
               ? gain_tab[sf - GAIN_MIN]
               : d_exp(0.25 * (double)sf * 0.6931471805599453);
    double scale = amp / d_sqrt(e);
    for (int i = 0; i < width; i++)
        ch->spec[base + i] = (float)(vec[i] * scale);
}

static void noise_band_all(aacdec_t *d, aacdec_ch_t *ch, int g, int sfb,
                           const float *vec) {
    int is_short = ch->window_sequence == 2;
    int stride = is_short ? 128 : 1024;
    int width = ch->swb_off[sfb + 1] - ch->swb_off[sfb];
    int wstart = 0;
    for (int gg = 0; gg < g; gg++) wstart += ch->group_len[gg];
    for (int w = 0; w < ch->group_len[g]; w++) {
        int base = (wstart + w) * stride + ch->swb_off[sfb];
        if (vec) fill_noise(ch, base, width, ch->sf[g][sfb], vec);
        else {
            float v2[128];
            for (int i = 0; i < width; i++) v2[i] = rnd_signed(d);
            fill_noise(ch, base, width, ch->sf[g][sfb], v2);
        }
    }
}

/* Noise pass. With chB != NULL (common-window CPE), bands where
 * both channels are NOISE share one random vector per window. */
static void noise_pass(aacdec_t *d, aacdec_ch_t *chA, aacdec_ch_t *chB) {
    for (int g = 0; g < chA->num_groups; g++) {
        for (int sfb = 0; sfb < chA->max_sfb; sfb++) {
            int nA = chA->sect_cb[g][sfb] == CB_NOISE;
            int nB = chB && chB->sect_cb[g][sfb] == CB_NOISE;
            if (!nA && !nB) continue;
            if (nA && nB) {
                int width = chA->swb_off[sfb + 1] - chA->swb_off[sfb];
                int is_short = chA->window_sequence == 2;
                int stride = is_short ? 128 : 1024;
                int wstart = 0;
                for (int gg = 0; gg < g; gg++)
                    wstart += chA->group_len[gg];
                for (int w = 0; w < chA->group_len[g]; w++) {
                    float vec[128];
                    for (int i = 0; i < width; i++)
                        vec[i] = rnd_signed(d);
                    int base = (wstart + w) * stride + chA->swb_off[sfb];
                    fill_noise(chA, base, width, chA->sf[g][sfb], vec);
                    fill_noise(chB, base, width, chB->sf[g][sfb], vec);
                }
                d->stats.noise_bands += 2;
            } else if (nA) {
                noise_band_all(d, chA, g, sfb, 0);
                d->stats.noise_bands++;
            } else {
                noise_band_all(d, chB, g, sfb, 0);
                d->stats.noise_bands++;
            }
        }
    }
}

/* ---------------------------------------------------------------- */
/* TNS: reflection coefficients -> LPC (Levinson step-up), then the  */
/* all-pole synthesis filter over the band range, per window.        */

/* TNS coefficient dequantization (ISO/IEC 14496-3 4.6.9.3, as
 * implemented by the ISO/IEC 14496-5 reference software's
 * tns_decode_coef): the signed transmitted value c is mapped to
 * a reflection coefficient by an asymmetric sine quantization,
 * k = sin(c * (pi/2) / (2^(res-1) -+ 0.5)), with the - 0.5
 * divisor for c >= 0 and + 0.5 for c < 0, so |k| never reaches
 * 1. coef_compress only narrows the transmitted field; it does
 * not rescale the value. */
static float tns_dequant_coef(int c, int res_bits) {
    double div = (double)(1 << (res_bits - 1)) + (c >= 0 ? -0.5 : 0.5);
    return (float)d_sin((double)c * (AAC_PI / 2.0) / div);
}

/* Maximum number of scalefactor bands TNS may cover, per
 * sampling-rate index 0..12, for the LC profile (ISO/IEC 14496-3
 * tns_max_bands table, as tabulated in the ISO/IEC 14496-5
 * reference software's tns_max_bands_tbl, Main/LC columns). */
static const u8 tns_max_bands_lc[13][2] = {
    /* long, short */
    { 31,  9 },   /* 96000 */
    { 31,  9 },   /* 88200 */
    { 34, 10 },   /* 64000 */
    { 40, 14 },   /* 48000 */
    { 42, 14 },   /* 44100 */
    { 51, 14 },   /* 32000 */
    { 46, 14 },   /* 24000 */
    { 46, 14 },   /* 22050 */
    { 42, 14 },   /* 16000 */
    { 42, 14 },   /* 12000 */
    { 42, 14 },   /* 11025 */
    { 39, 14 },   /*  8000 */
    { 39, 14 },   /*  7350 */
};

static void tns_apply(aacdec_t *d, aacdec_ch_t *ch) {
    if (!ch->tns_present) return;
    int is_short = ch->window_sequence == 2;
    int stride = is_short ? 128 : 1024;
    int max_band = tns_max_bands_lc[d->sr_index][is_short ? 1 : 0];
    /* The region is also bounded by max_sfb: bands at or above
     * max_sfb carry no transmitted section data, and running the
     * synthesis filter over them diverges from the reference
     * decoder. Found by the bili frame-5137 cluster hunt (G3 leg
     * 2): with this clamp the full-file match against ffmpeg
     * tightens from max|d|=119 / RMS 0.097 to max|d|=1 / RMS
     * 0.021 over 22.2M samples. */
    if (ch->max_sfb < max_band) max_band = ch->max_sfb;
    for (int w = 0; w < ch->num_windows; w++) {
        if (!ch->tns[w].n_filt) continue;
        for (int f = 0; f < ch->tns[w].n_filt; f++) {
            int order = ch->tns[w].filt[f].order;
            if (!order) continue;
            /* the filter region is clamped to max_band
             * (and thereby to the band table) */
            int sb = ch->tns[w].filt[f].start_band;
            int eb = ch->tns[w].filt[f].stop_band;
            if (sb > max_band) sb = max_band;
            if (eb > max_band) eb = max_band;
            int start = ch->swb_off[sb];
            int stop = ch->swb_off[eb];
            if (start >= stop) continue;
            int res_bits = ch->tns[w].coef_res;
            double a[32], na[32];
            for (int i = 0; i < 32; i++) { a[i] = 0; na[i] = 0; }
            a[0] = 1.0;
            for (int m = 1; m <= order; m++) {
                double km = tns_dequant_coef(
                    ch->tns[w].filt[f].coef[m - 1], res_bits);
                na[0] = 1.0;
                na[m] = km;
                for (int i = 1; i < m; i++)
                    na[i] = a[i] + km * a[m - i];
                for (int i = 0; i <= m; i++) a[i] = na[i];
            }
            float *spec = ch->spec + w * stride;
            double state[31];
            for (int i = 0; i < 31; i++) state[i] = 0;
            if (ch->tns[w].filt[f].direction == 0) {
                for (int n = start; n < stop; n++) {
                    double y = spec[n];
                    for (int j = 0; j < order; j++)
                        y -= a[j + 1] * state[j];
                    for (int j = order - 1; j > 0; j--)
                        state[j] = state[j - 1];
                    state[0] = y;
                    spec[n] = (float)y;
                }
            } else {
                for (int n = stop - 1; n >= start; n--) {
                    double y = spec[n];
                    for (int j = 0; j < order; j++)
                        y -= a[j + 1] * state[j];
                    for (int j = order - 1; j > 0; j--)
                        state[j] = state[j - 1];
                    state[0] = y;
                    spec[n] = (float)y;
                }
            }
        }
    }
}

/* ---------------------------------------------------------------- */
/* IMDCT + windowing + overlap-add.                                  */
/* out[n] = (1/N) * sum_k X[k] * cos((pi/N)*(n + N/2 + 1/2)*(k+1/2)) */
/* n = 0..2N-1, evaluated through the cos(pi*j/(4N)) table with      */
/* j = (2n + N + 1)*(2k + 1) mod 8N.                                 */

static void imdct(const float *in, float *out, int n,
                  const double *costab) {
    int mask = 8 * n - 1;
    double inv = 1.0 / (double)n;
    for (int i = 0; i < 2 * n; i++) {
        int base = 2 * i + n + 1;
        double acc = 0;
        for (int k = 0; k < n; k++) {
            int idx = (int)(((u32)base * (u32)(2 * k + 1)) & (u32)mask);
            acc += (double)in[k] * costab[idx];
        }
        out[i] = (float)(acc * inv);
    }
}

/* IMDCT + windowing + overlap-add. The 2048-point window of a
 * block is a hybrid (ISO/IEC 14496-3 4.6.11.3): its first half is
 * windowed with the PREVIOUS block's window_shape and its second
 * half with the block's own shape, because a block's left window
 * half and the previous block's right window half are mirror
 * halves of one boundary window. The only sub-window exception is
 * EIGHT_SHORT: of its eight short windows only window 0's first
 * half crosses the block boundary, so only it takes the previous
 * shape; all other short-window halves take the block's own. */
static void filterbank(aacdec_t *d, aacdec_ch_t *ch, float *out) {
    float *buf = d->tbuf;
    int seq = ch->window_sequence;
    int shape = ch->window_shape;
    int pshape = ch->prev_shape;
    if (seq == 2) {
        const float *wsp = win_short[pshape];
        const float *ws = win_short[shape];
        float tmp[256];
        for (int i = 0; i < 2048; i++) buf[i] = 0;
        for (int w = 0; w < 8; w++) {
            int base = 448 + w * 128;
            imdct(ch->spec + w * 128, tmp, 128, imdct_cos_short);
            for (int n = 0; n < 256; n++)
                buf[base + n] += tmp[n] *
                    ((w == 0 && n < 128) ? wsp[n] : ws[n]);
        }
    } else {
        const float *wlp = win_long[pshape];
        const float *wl = win_long[shape];
        const float *wsp = win_short[pshape];
        const float *ws = win_short[shape];
        imdct(ch->spec, buf, 1024, imdct_cos_long);
        if (seq == 0) {                  /* ONLY_LONG */
            for (int n = 0; n < 1024; n++) buf[n] *= wlp[n];
            for (int n = 0; n < 1024; n++) buf[1024 + n] *= wl[1024 + n];
        } else if (seq == 1) {           /* LONG_START */
            for (int n = 0; n < 1024; n++) buf[n] *= wlp[n];
            /* [1024, 1472) flat 1 */
            for (int n = 0; n < 128; n++) buf[1472 + n] *= ws[128 + n];
            for (int n = 1600; n < 2048; n++) buf[n] = 0;
        } else {                         /* LONG_STOP */
            for (int n = 0; n < 448; n++) buf[n] = 0;
            for (int n = 0; n < 128; n++) buf[448 + n] *= wsp[n];
            /* [576, 1024) flat 1 */
            for (int n = 0; n < 1024; n++) buf[1024 + n] *= wl[1024 + n];
        }
    }
    for (int n = 0; n < 1024; n++) out[n] = buf[n] + ch->overlap[n];
    for (int n = 0; n < 1024; n++) ch->overlap[n] = buf[1024 + n];
    ch->prev_shape = shape;
}

static short pcm_clip(float v) {
    int x = (int)(v >= 0 ? v + 0.5f : v - 0.5f);
    if (x > 32767) x = 32767;
    if (x < -32768) x = -32768;
    return (short)x;
}

/* ---------------------------------------------------------------- */
/* joint stereo (common-window CPE only)                             */

static int joint_stereo(aacdec_t *d) {
    aacdec_ch_t *c0 = &d->ch[0], *c1 = &d->ch[1];
    int is_short = c0->window_sequence == 2;
    int stride = is_short ? 128 : 1024;
    int wstart = 0;
    for (int g = 0; g < c0->num_groups; g++) {
        for (int sfb = 0; sfb < c0->max_sfb; sfb++) {
            int cb1 = c1->sect_cb[g][sfb];
            int width = c0->swb_off[sfb + 1] - c0->swb_off[sfb];
            if (cb1 == CB_INTENSITY || cb1 == CB_INTENSITY2) {
                /* Intensity stereo (ISO/IEC 14496-3 4.6.8.2):
                 * the right spectrum is the left spectrum scaled
                 * by 2^(-0.25 * intensity_position) - the position
                 * is NOT offset by the scalefactor -100 - with
                 * INTENSITY2 in phase and INTENSITY inverted. */
                int pos = (int)c1->sf[g][sfb];
                int gi = -pos - GAIN_MIN;
                if (gi < 0 || gi > GAIN_MAX - GAIN_MIN) return -4;
                float s = gain_tab[gi] * (cb1 == CB_INTENSITY
                                          ? -1.0f : 1.0f);
                for (int w = 0; w < c0->group_len[g]; w++) {
                    int base = (wstart + w) * stride + c0->swb_off[sfb];
                    for (int i = 0; i < width; i++)
                        c1->spec[base + i] = c0->spec[base + i] * s;
                }
                d->stats.intensity_bands++;
            } else if (d->ms_used[g][sfb]) {
                for (int w = 0; w < c0->group_len[g]; w++) {
                    int base = (wstart + w) * stride + c0->swb_off[sfb];
                    for (int i = 0; i < width; i++) {
                        float l = c0->spec[base + i];
                        float r = c1->spec[base + i];
                        c0->spec[base + i] = l + r;
                        c1->spec[base + i] = l - r;
                    }
                }
                d->stats.ms_bands++;
            }
        }
        wstart += c0->group_len[g];
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* syntax elements                                                   */

static int has_intensity(aacdec_ch_t *ch) {
    for (int g = 0; g < ch->num_groups; g++)
        for (int sfb = 0; sfb < ch->max_sfb; sfb++)
            if (ch->sect_cb[g][sfb] >= CB_INTENSITY) return 1;
    return 0;
}

static int decode_sce(br_t *br, aacdec_t *d, int chi) {
    br_bits(br, 4);                      /* element_instance_tag */
    if (br->err) return -2;
    aacdec_ch_t *ch = &d->ch[chi];
    ch->present = 1;
    int r = decode_ics(br, d, ch, 0);
    if (r) return r;
    if (has_intensity(ch)) return -4;    /* intensity needs a pair */
    r = iquant_rescale(d, ch);
    if (r) return r;
    noise_pass(d, ch, 0);
    tns_apply(d, ch);
    filterbank(d, ch, d->outbuf[chi]);
    return 0;
}

static void copy_ics_info(aacdec_ch_t *dst, const aacdec_ch_t *src) {
    dst->window_sequence = src->window_sequence;
    dst->window_shape = src->window_shape;
    dst->max_sfb = src->max_sfb;
    dst->num_windows = src->num_windows;
    dst->num_groups = src->num_groups;
    dst->num_swb = src->num_swb;
    for (int i = 0; i < 8; i++) dst->group_len[i] = src->group_len[i];
    for (int i = 0; i < 64; i++) dst->swb_off[i] = src->swb_off[i];
}

static int decode_cpe(br_t *br, aacdec_t *d) {
    br_bits(br, 4);                      /* element_instance_tag */
    if (br->err) return -2;
    aacdec_ch_t *c0 = &d->ch[0], *c1 = &d->ch[1];
    c0->present = 1;
    c1->present = 1;
    d->common_window = (u8)br_bit(br);
    if (br->err) return -2;
    int r;
    if (d->common_window) {
        r = parse_ics_info(br, d, c0);
        if (r) return r;
        copy_ics_info(c1, c0);
        int mp = (int)br_bits(br, 2);    /* ms_mask_present */
        if (br->err) return -2;
        for (int g = 0; g < c0->num_groups; g++) {
            for (int sfb = 0; sfb < 64; sfb++) {
                int u = 0;
                if (sfb < c0->max_sfb) {
                    if (mp == 2) u = 1;
                    else if (mp == 1) u = br_bit(br);
                }
                d->ms_used[g][sfb] = (u8)u;
            }
        }
        if (br->err) return -2;
        r = decode_ics(br, d, c0, 1);
        if (r) return r;
        r = iquant_rescale(d, c0);
        if (r) return r;
        r = decode_ics(br, d, c1, 1);
        if (r) return r;
        if (has_intensity(c0)) return -4;
        r = iquant_rescale(d, c1);
        if (r) return r;
        noise_pass(d, c0, c1);
        r = joint_stereo(d);
        if (r) return r;
    } else {
        r = decode_ics(br, d, c0, 0);
        if (r) return r;
        r = iquant_rescale(d, c0);
        if (r) return r;
        r = decode_ics(br, d, c1, 0);
        if (r) return r;
        r = iquant_rescale(d, c1);
        if (r) return r;
        if (has_intensity(c0) || has_intensity(c1)) return -3;
        noise_pass(d, c0, 0);
        noise_pass(d, c1, 0);
    }
    tns_apply(d, c0);
    tns_apply(d, c1);
    filterbank(d, c0, d->outbuf[0]);
    filterbank(d, c1, d->outbuf[1]);
    return 0;
}

static int skip_fill(br_t *br, aacdec_t *d) {
    int count = (int)br_bits(br, 4);
    if (count == 15) count += (int)br_bits(br, 8) - 1;
    if (br->err) return -2;
    /* A zero-count fill element (id + count only, no extension
     * type or payload) is written as a block terminator by some
     * encoders (observed in Bilibili's FDK-style streams, directly
     * before the END element); accept it as an empty fill. */
    if (count == 0) return 0;
    if (count < 0) return -4;
    int ext = (int)br_bits(br, 4);       /* extension_type */
    if (br->err) return -2;
    if (ext == 13 || ext == 14)          /* SBR payloads: counted */
        d->stats.sbr_payloads++;
    int rem = count * 8 - 4;
    while (rem > 0) {
        int take = rem > 16 ? 16 : rem;
        br_bits(br, take);
        if (br->err) return -2;
        rem -= take;
    }
    return 0;
}

static int skip_dse(br_t *br) {
    br_bits(br, 4);                      /* element_instance_tag */
    int align = br_bit(br);
    int count = (int)br_bits(br, 8);
    if (count == 255) count += (int)br_bits(br, 8);
    if (br->err) return -2;
    if (align) {
        int skip = (8 - (int)(br->total & 7)) & 7;
        if (skip) br_bits(br, skip);
    }
    while (count-- > 0) {
        br_bits(br, 8);
        if (br->err) return -2;
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* public entries                                                    */

static void aacdec_reset_state(aacdec_t *d) {
    for (int c = 0; c < 2; c++) {
        for (int i = 0; i < 1024; i++) {
            d->ch[c].overlap[i] = 0;
            d->ch[c].spec[i] = 0;
        }
        d->ch[c].prev_shape = 0;
        d->ch[c].present = 0;
    }
    d->rng = 0x12345678u;
}

int aacdec_decode(aacdec_t *d, const u8 *frame, u32 len, short *pcm) {
    aacdec_global_init();
    if (!d->configured) return -1;
    br_t br;
    br_init(&br, frame, len);
    d->ch[0].present = 0;
    d->ch[1].present = 0;
    d->common_window = 0;
    int cpe_done = 0;
    int sce_count = 0;
    int r = 0;
    for (;;) {
        if (br.err) { r = -2; break; }
        if (br.total + 3 > len * 8u) { r = -2; break; }
        int id = (int)br_bits(&br, 3);
        if (br.err) { r = -2; break; }
        if (id == 7) { DBG("block: END at bits=%u\n", br.total); break; }
        switch (id) {
        case 0:                          /* SCE */
            if (d->channels == 2 && cpe_done) { r = -4; break; }
            if (sce_count >= d->channels) { r = -4; break; }
            r = decode_sce(&br, d, sce_count);
            sce_count++;
            break;
        case 1:                          /* CPE */
            if (d->channels != 2 || cpe_done || sce_count) {
                r = -4;
                break;
            }
            r = decode_cpe(&br, d);
            cpe_done = 1;
            break;
        case 2:                          /* CCE */
        case 3:                          /* LFE */
        case 5:                          /* PCE */
            r = -3;
            break;
        case 4:                          /* DSE */
            r = skip_dse(&br);
            break;
        case 6:                          /* FIL */
            r = skip_fill(&br, d);
            break;
        default:
            r = -4;
            break;
        }
        DBG("block: id=%d r=%d bits=%u\n", id, r, br.total);
        if (r) break;
    }
    d->bits_used = br.total;
    if (r) {
        d->stats.errors++;
        return r;
    }
    if (!cpe_done && !sce_count) {
        d->stats.errors++;
        return -4;                       /* empty block */
    }
    if (d->channels == 1) {
        if (!d->ch[0].present) {
            d->stats.errors++;
            return -4;
        }
        for (int i = 0; i < 1024; i++)
            pcm[i] = pcm_clip(d->outbuf[0][i]);
    } else {
        /* a missing second SCE flushes its pending overlap */
        for (int c = 0; c < 2; c++) {
            if (!d->ch[c].present) {
                for (int i = 0; i < 1024; i++) {
                    d->outbuf[c][i] = d->ch[c].overlap[i];
                    d->ch[c].overlap[i] = 0;
                }
            }
        }
        for (int i = 0; i < 1024; i++) {
            pcm[2 * i] = pcm_clip(d->outbuf[0][i]);
            pcm[2 * i + 1] = pcm_clip(d->outbuf[1][i]);
        }
    }
    if (d->ch[0].present && d->ch[0].window_sequence == 2)
        d->stats.short_frames++;
    d->stats.frames++;
    return 1024;
}

/* ---------------------------------------------------------------- */
/* configuration: AudioSpecificConfig / esds / ADTS                  */

static int asc_parse(aacdec_t *d, const u8 *p, u32 len) {
    br_t br;
    br_init(&br, p, len);
    int aot = (int)br_bits(&br, 5);
    if (aot == 31) aot = 32 + (int)br_bits(&br, 6);
    if (br.err) return -2;
    if (aot != 2) return aot == 5 || aot == 29 ? -3 : -1;
    int sfi = (int)br_bits(&br, 4);
    int rate;
    if (sfi == 0xF) {
        rate = (int)br_bits(&br, 24);
        sfi = sr_index_from_rate(rate);
    } else if (sfi <= 12) {
        rate = aac_sample_rates[sfi];
    } else {
        return -1;                       /* reserved sampling index */
    }
    int cfg = (int)br_bits(&br, 4);
    if (br.err) return -2;
    if (cfg == 0) return -3;             /* channel config in PCE */
    if (cfg > 2) return -1;              /* >2ch not supported */
    /* GASpecificConfig */
    int flf = br_bit(&br);
    if (flf) return -3;                  /* 960-sample frames */
    int dep = br_bit(&br);
    if (dep) br_bits(&br, 14);
    br_bit(&br);                         /* extensionFlag */
    if (br.err) return -2;
    d->sr_index = sfi;
    d->sample_rate = rate;
    d->channels = cfg;
    d->configured = 1;
    return 0;
}

int aacdec_open_asc(aacdec_t *d, const u8 *asc, u32 len) {
    for (u32 i = 0; i < sizeof(*d); i++) ((u8 *)d)[i] = 0;
    aacdec_global_init();
    int r = asc_parse(d, asc, len);
    if (r) return r;
    aacdec_reset_state(d);
    return 0;
}

/* one ISO 14496-1 descriptor: returns header size or -1 */
static int desc_head(const u8 *p, u32 avail, int *tag, u32 *dlen) {
    if (avail < 2) return -1;
    *tag = p[0];
    u32 v = 0;
    u32 i = 1;
    for (;;) {
        if (i >= avail || i > 5) return -1;
        u8 b = p[i++];
        v = (v << 7) | (u32)(b & 0x7F);
        if (!(b & 0x80)) break;
    }
    *dlen = v;
    if (i + v > avail) return -1;
    return (int)i;
}

int aacdec_open_esds(aacdec_t *d, const u8 *esds, u32 len) {
    for (u32 i = 0; i < sizeof(*d); i++) ((u8 *)d)[i] = 0;
    aacdec_global_init();
    if (len < 4) return -2;
    const u8 *p = esds + 4;              /* version/flags */
    u32 avail = len - 4;
    int tag;
    u32 dlen;
    int h = desc_head(p, avail, &tag, &dlen);
    if (h < 0) return -2;
    if (tag == 0x03) {                   /* ES_Descriptor */
        const u8 *q = p + h;
        u32 qlen = dlen;
        if (qlen < 3) return -2;
        u8 flags = q[2];
        u32 off = 3;
        if (flags & 0x80) off += 2;      /* dependsOn_ES_ID */
        if (flags & 0x40) {              /* URL */
            if (off >= qlen) return -2;
            off += 1u + q[off];
        }
        if (flags & 0x20) off += 2;      /* OCR_ES_ID */
        if (off > qlen) return -2;
        p = q + off;
        avail = qlen - off;
        h = desc_head(p, avail, &tag, &dlen);
        if (h < 0) return -2;
    }
    if (tag != 0x04) return -1;          /* DecoderConfigDescriptor */
    const u8 *q = p + h;
    if (dlen < 13) return -2;
    if (q[0] != 0x40) return -1;         /* MPEG-4 Audio only */
    p = q + 13;
    avail = dlen - 13;
    h = desc_head(p, avail, &tag, &dlen);
    if (h < 0) return -2;
    if (tag != 0x05) return -1;          /* DecoderSpecificInfo */
    int r = asc_parse(d, p + h, dlen);
    if (r) return r;
    aacdec_reset_state(d);
    return 0;
}

int aacdec_init_adts(aacdec_t *d, int sample_rate_index, int channels) {
    for (u32 i = 0; i < sizeof(*d); i++) ((u8 *)d)[i] = 0;
    aacdec_global_init();
    if (sample_rate_index < 0 || sample_rate_index > 12) return -1;
    if (channels < 1 || channels > 2) return -1;
    d->sr_index = sample_rate_index;
    d->sample_rate = aac_sample_rates[sample_rate_index];
    d->channels = channels;
    d->configured = 1;
    aacdec_reset_state(d);
    return 0;
}

int aacdec_decode_adts(aacdec_t *d, const u8 *pkt, u32 len,
                       short *pcm, u32 *consumed) {
    if (consumed) *consumed = 0;
    if (len < 7) return -2;
    if (pkt[0] != 0xFF || (pkt[1] & 0xF0) != 0xF0) return -4;
    int layer = (pkt[1] >> 1) & 3;
    if (layer != 0) return -4;
    int protection_absent = pkt[1] & 1;
    int profile = (pkt[2] >> 6) & 3;
    if (profile != 1) return -1;         /* LC only */
    int sfi = (pkt[2] >> 2) & 0xF;
    int cfg = ((pkt[2] & 1) << 2) | ((pkt[3] >> 6) & 3);
    int frame_length = ((pkt[3] & 3) << 11) | (pkt[4] << 3) |
                       ((pkt[5] >> 5) & 7);
    int num_blocks = pkt[6] & 3;
    if (sfi > 12) return -1;
    if (cfg == 0 || cfg > 2) return cfg > 2 ? -1 : -3;
    if (frame_length < 7 || (u32)frame_length > len) return -2;
    if (!d->configured || d->sr_index != sfi || d->channels != cfg) {
        int r = aacdec_init_adts(d, sfi, cfg);
        if (r) return r;
    }
    int hdr = protection_absent ? 7 : 9;
    if (frame_length <= hdr) return -2;
    if (num_blocks == 0) {
        int r = aacdec_decode(d, pkt + hdr, (u32)(frame_length - hdr),
                              pcm);
        if (r < 0) return r;
        if (consumed) *consumed = (u32)frame_length;
        return r;
    }
    /* Multiple raw blocks share the frame: only decodable without
     * CRC (block boundaries come from the decoder's bit counter). */
    if (!protection_absent) return -3;
    const u8 *p = pkt + hdr;
    int remain = frame_length - hdr;
    int total = 0;
    for (int b = 0; b <= num_blocks; b++) {
        int r = aacdec_decode(d, p, (u32)remain, pcm + total * cfg);
        if (r < 0) return r;
        total += r;
        int bytes = (int)((d->bits_used + 7) / 8);
        if (bytes > remain) return -2;
        p += bytes;
        remain -= bytes;
    }
    if (consumed) *consumed = (u32)frame_length;
    return total;
}
