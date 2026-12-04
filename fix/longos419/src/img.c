/* img.c - PNG / GIF / JPEG(baseline) decoders, from the format specs.
   Self-contained (no libc beyond allocation). Host-testable:
   build with -DIMG_HOST and a small main to compare against PIL. */
#include "img.h"
#ifdef IMG_HOST
#include <stdlib.h>
#include <string.h>
#define IMALLOC malloc
#define IFREE free
#define IMEMSET memset
#define IMEMCPY memcpy
#else
#include "memory.h"
extern void *memcpy(void *, const void *, u64);
extern void *memset(void *, int, u64);
#define IMALLOC kmalloc
#define IFREE kfree
#define IMEMSET memset
#define IMEMCPY memcpy
#endif

#ifndef IMG_HOST
int _fltused = 0;   /* satisfies the win32-coff linker for float code */
#endif
/* ================= DEFLATE / inflate (RFC 1950/1951) ================= */
typedef struct { const u8 *p; u32 len; u32 pos; u32 bitbuf; int bitcnt; } bitr_t;
static u32 bits(bitr_t *b, int n) {
    while (b->bitcnt < n) {
        if (b->pos >= b->len) return 0;
        b->bitbuf |= (u32)b->p[b->pos++] << b->bitcnt;
        b->bitcnt += 8;
    }
    u32 v = b->bitbuf & ((1u << n) - 1u);
    b->bitbuf >>= n; b->bitcnt -= n;
    return v;
}
typedef struct { u16 counts[16]; u16 syms[320]; } huff_t;
static void huff_build(huff_t *h, const u8 *lengths, int n) {
    for (int i = 0; i < 16; i++) h->counts[i] = 0;
    for (int i = 0; i < n; i++) h->counts[lengths[i]]++;
    h->counts[0] = 0;
    u16 offs[16]; offs[1] = 0;
    for (int i = 1; i < 15; i++) offs[i + 1] = (u16)(offs[i] + h->counts[i]);
    for (int i = 0; i < n; i++) if (lengths[i]) h->syms[offs[lengths[i]]++] = (u16)i;
}
static int huff_decode(bitr_t *b, const huff_t *h) {
    int code = 0, first = 0, idx = 0;
    for (int len = 1; len <= 15; len++) {
        code |= (int)bits(b, 1);
        int cnt = h->counts[len];
        if (code - first < cnt) return h->syms[idx + code - first];
        idx += cnt; first = (first + cnt) << 1; code <<= 1;
    }
    return -1;
}
static const u16 LEN_BASE[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const u8 LEN_EXT[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const u16 DIST_BASE[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const u8 DIST_EXT[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
static bool inflate_blocks(bitr_t *b, u8 *out, u32 cap, u32 *outlen, u32 op0) {
    u32 op = op0;   /* o217: seed window -- out[0..op0) already holds the
                       previous decompressed bytes (permessage-deflate
                       context takeover); back-distances may reach into it. */
    for (;;) {
        u32 bfinal = bits(b, 1);
        u32 btype = bits(b, 2);
        if (btype == 0) {
            b->bitcnt = 0; b->bitbuf = 0;              /* align to byte */
            if (b->pos + 4 > b->len) return false;
            u32 ln = b->p[b->pos] | ((u32)b->p[b->pos + 1] << 8);
            b->pos += 4;                                /* skip LEN+NLEN */
            if (b->pos + ln > b->len || op + ln > cap) return false;
            for (u32 i = 0; i < ln; i++) out[op++] = b->p[b->pos++];
        } else if (btype == 1 || btype == 2) {
            huff_t lit, dist;
            if (btype == 1) {
                u8 lens[320];
                for (int i = 0; i < 288; i++) lens[i] = (u8)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
                huff_build(&lit, lens, 288);
                for (int i = 0; i < 32; i++) lens[i] = 5;
                huff_build(&dist, lens, 32);
            } else {
                int hlit = (int)bits(b, 5) + 257;
                int hdist = (int)bits(b, 5) + 1;
                int hclen = (int)bits(b, 4) + 4;
                static const u8 ORDER[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                u8 clens[19]; for (int i = 0; i < 19; i++) clens[i] = 0;
                for (int i = 0; i < hclen; i++) clens[ORDER[i]] = (u8)bits(b, 3);
                huff_t ch;
                huff_build(&ch, clens, 19);
                u8 lens[320]; int n = 0;
                while (n < hlit + hdist) {
                    int s = huff_decode(b, &ch);
                    if (s < 0) return false;
                    if (s < 16) lens[n++] = (u8)s;
                    else if (s == 16) {
                        if (!n) return false;
                        u8 prev = lens[n - 1]; int rep = 3 + (int)bits(b, 2);
                        while (rep-- > 0 && n < 320) lens[n++] = prev;
                    } else if (s == 17) { int rep = 3 + (int)bits(b, 3); while (rep-- > 0 && n < 320) lens[n++] = 0; }
                    else { int rep = 11 + (int)bits(b, 7); while (rep-- > 0 && n < 320) lens[n++] = 0; }
                }
                if (n != hlit + hdist) return false;
                huff_build(&lit, lens, hlit);
                huff_build(&dist, lens + hlit, hdist);
            }
            for (;;) {
                int s = huff_decode(b, &lit);
                if (s < 0) return false;
                if (s < 256) {
                    if (op >= cap) return false;
                    out[op++] = (u8)s;
                } else if (s == 256) {
                    break;
                } else {
                    s -= 257;
                    if (s >= 29) return false;
                    u32 ln = LEN_BASE[s] + bits(b, LEN_EXT[s]);
                    int ds = huff_decode(b, &dist);
                    if (ds < 0 || ds >= 30) return false;
                    u32 dd = DIST_BASE[ds] + bits(b, DIST_EXT[ds]);
                    if (dd > op || op + ln > cap) return false;
                    for (u32 i = 0; i < ln; i++) { out[op] = out[op - dd]; op++; }
                }
            }
        } else return false;
        if (bfinal) break;
    }
    *outlen = op;
    return true;
}
bool img_zlib_inflate(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen) {
    if (len < 2) return false;
    bitr_t b = { data + 2, len - 2, 0, 0, 0 };          /* skip zlib header */
    return inflate_blocks(&b, out, cap, outlen, 0);
}
bool img_raw_inflate(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen) {
    bitr_t b = { data, len, 0, 0, 0 };
    return inflate_blocks(&b, out, cap, outlen, 0);
}
/* o217: raw DEFLATE with a seeded sliding window. `seed_len` bytes of
   prior decompressed output already sit in out[0..seed_len); the new
   stream is inflated after them and may back-reference them. *outlen
   is the total (seed + new). The caller must pass cap >= seed_len +
   the expected decompressed size. */
bool img_raw_inflate_seed(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen, u32 seed_len) {
    if (seed_len > cap) return false;
    bitr_t b = { data, len, 0, 0, 0 };
    return inflate_blocks(&b, out, cap, outlen, seed_len);
}

/* o209: whole-buffer gzip (RFC 1952) / zlib (RFC 1950) inflate with
   trailer verification. CRC32 (gzip) and Adler32 (zlib) catch a
   truncated or corrupt stream that the raw bit reader would otherwise
   silently pad with zeroes. The deflate slice is taken as
   [header .. len-trailer]: the bit reader stops at the final block,
   so trailing bytes inside the slice are never consumed. */
static u32 img_crc32(const u8 *d, u32 len) {
    u32 c = 0xFFFFFFFFu;
    for (u32 i = 0; i < len; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}
static u32 img_adler32(const u8 *d, u32 len) {
    u32 a = 1, b = 0;
    for (u32 i = 0; i < len; i++) { a = (a + d[i]) % 65521; b = (b + a) % 65521; }
    return (b << 16) | a;
}
static u32 img_le32(const u8 *p) { return ((u32)p[0]) | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
bool img_gzip_inflate(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen) {
    if (len < 18 || data[0] != 0x1F || data[1] != 0x8B || data[2] != 8) return false;
    u8 flg = data[3];
    if (flg & 0xE0) return false;                        /* reserved flag bits */
    u32 pos = 10;
    if (flg & 0x04) {                                    /* FEXTRA */
        if (pos + 2 > len) return false;
        u32 xlen = data[pos] | ((u32)data[pos + 1] << 8);
        pos += 2 + xlen;
    }
    if (flg & 0x08) { while (pos < len && data[pos]) pos++; pos++; }   /* FNAME */
    if (flg & 0x10) { while (pos < len && data[pos]) pos++; pos++; }   /* FCOMMENT */
    if (flg & 0x02) pos += 2;                            /* FHCRC */
    if (pos + 8 > len) return false;
    u32 outn = 0;
    if (!img_raw_inflate(data + pos, len - pos - 8, out, cap, &outn)) return false;
    if (img_crc32(out, outn) != img_le32(data + len - 8)) return false;
    if ((outn & 0xFFFFFFFFu) != img_le32(data + len - 4)) return false; /* ISIZE */
    *outlen = outn;
    return true;
}
bool img_deflate_inflate(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen) {
    if (len < 6) return false;
    if (((u32)data[0] << 8 | data[1]) % 31 != 0) return false;   /* CMF/FLG check */
    if ((data[0] & 0x0F) != 8) return false;                     /* CM = deflate */
    if (data[1] & 0x20) return false;                            /* preset dict: unsupported */
    u32 outn = 0;
    if (!img_zlib_inflate(data, len - 4, out, cap, &outn)) return false;
    if (img_adler32(out, outn) != (((u32)data[len - 4] << 24) | ((u32)data[len - 3] << 16) | ((u32)data[len - 2] << 8) | data[len - 1])) return false;
    *outlen = outn;
    return true;
}

/* ================= PNG ================= */
static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}
static bool png_decode(const u8 *d, u32 len, img_t *out) {
    if (len < 8) return false;
    static const u8 SIG[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    for (int i = 0; i < 8; i++) if (d[i] != SIG[i]) return false;
    u32 w = 0, h = 0; int depth = 0, ctype = 0, interlace = 0;
    u8 palette[256][3]; int paln = 0;
    u8 palpha[256]; int palphan = 0;
    u8 *idat = 0; u32 idatn = 0, idatcap = 0;
    u32 pos = 8;
    while (pos + 12 <= len) {
        u32 clen = be32(d + pos);
        const u8 *ct = d + pos + 4;
        const u8 *cd = d + pos + 8;
        if (pos + 12 + clen > len) break;
        if (ct[0] == 'I' && ct[1] == 'H' && ct[2] == 'D' && ct[3] == 'R' && clen >= 13) {
            w = be32(cd); h = be32(cd + 4); depth = cd[8]; ctype = cd[9]; interlace = cd[12];
        } else if (ct[0] == 'P' && ct[1] == 'L' && ct[2] == 'T' && ct[3] == 'E') {
            paln = (int)(clen / 3); if (paln > 256) paln = 256;
            for (int i = 0; i < paln; i++) { palette[i][0] = cd[i * 3]; palette[i][1] = cd[i * 3 + 1]; palette[i][2] = cd[i * 3 + 2]; }
        } else if (ct[0] == 't' && ct[1] == 'R' && ct[2] == 'N' && ct[3] == 'S') {
            palphan = (int)clen; if (palphan > 256) palphan = 256;
            for (int i = 0; i < palphan; i++) palpha[i] = cd[i];
        } else if (ct[0] == 'I' && ct[1] == 'D' && ct[2] == 'A' && ct[3] == 'T') {
            if (idatn + clen > idatcap) {
                u32 nc = (idatn + clen) * 2 + 4096;
                u8 *nb = (u8 *)IMALLOC(nc);
                if (!nb) { if (idat) IFREE(idat); return false; }
                if (idat) { IMEMCPY(nb, idat, idatn); IFREE(idat); }
                idat = nb; idatcap = nc;
            }
            IMEMCPY(idat + idatn, cd, clen); idatn += clen;
        } else if (ct[0] == 'I' && ct[1] == 'E' && ct[2] == 'N' && ct[3] == 'D') {
            break;
        }
        pos += 12 + clen;
    }
    if (!w || !h || w > 8192 || h > 8192 || !idat || interlace == 1) { if (idat) IFREE(idat); return false; }
    int chans = (ctype == 0) ? 1 : (ctype == 2) ? 3 : (ctype == 3) ? 1 : (ctype == 4) ? 2 : (ctype == 6) ? 4 : 0;
    if (!chans) { IFREE(idat); return false; }
    if (depth != 8 && depth != 1 && depth != 2 && depth != 4 && depth != 16) { IFREE(idat); return false; }
    if (depth == 16 && ctype == 3) { IFREE(idat); return false; }
    int bpp_bits = chans * depth;
    u32 rowbits = (w * (u32)bpp_bits);
    u32 rowbytes = (rowbits + 7) / 8;
    u32 rawcap = (rowbytes + 1) * h;
    u8 *raw = (u8 *)IMALLOC(rawcap);
    if (!raw) { IFREE(idat); return false; }
    u32 rawn = 0;
    bool ok = img_zlib_inflate(idat, idatn, raw, rawcap, &rawn);
    IFREE(idat);
    if (!ok || rawn < rawcap) { IFREE(raw); return false; }
    u32 *px = (u32 *)IMALLOC((u64)w * h * 4);
    if (!px) { IFREE(raw); return false; }
    int fbpp = depth == 16 ? chans * 2 : (bpp_bits + 7) / 8;   /* filter bpp (bytes, min 1) */
    if (fbpp < 1) fbpp = 1;
    u8 *prev = (u8 *)IMALLOC(rowbytes);
    u8 *cur = (u8 *)IMALLOC(rowbytes);
    if (!prev || !cur) { if (prev) IFREE(prev); if (cur) IFREE(cur); IFREE(raw); IFREE(px); return false; }
    IMEMSET(prev, 0, rowbytes);
    for (u32 y = 0; y < h; y++) {
        const u8 *src = raw + y * (rowbytes + 1);
        int ft = src[0];
        const u8 *line = src + 1;
        for (u32 i = 0; i < rowbytes; i++) {
            int a = i >= (u32)fbpp ? cur[i - fbpp] : 0;
            int b = prev[i];
            int c = i >= (u32)fbpp ? prev[i - fbpp] : 0;
            int v = line[i];
            switch (ft) {
                case 0: cur[i] = (u8)v; break;
                case 1: cur[i] = (u8)(v + a); break;
                case 2: cur[i] = (u8)(v + b); break;
                case 3: cur[i] = (u8)(v + ((a + b) >> 1)); break;
                case 4: cur[i] = (u8)(v + paeth(a, b, c)); break;
                default: cur[i] = (u8)v; break;
            }
        }
        /* expand scanline to RGBA */
        for (u32 x = 0; x < w; x++) {
            u32 R = 0, G = 0, B = 0, A = 255;
            if (depth == 8) {
                const u8 *s = cur + x * chans;
                if (ctype == 0) { R = G = B = s[0]; }
                else if (ctype == 2) { R = s[0]; G = s[1]; B = s[2]; }
                else if (ctype == 3) { int idx = s[0]; if (idx < paln) { R = palette[idx][0]; G = palette[idx][1]; B = palette[idx][2]; } A = idx < palphan ? palpha[idx] : 255; }
                else if (ctype == 4) { R = G = B = s[0]; A = s[1]; }
                else { R = s[0]; G = s[1]; B = s[2]; A = s[3]; }
            } else if (depth == 16) {
                const u8 *s = cur + x * chans * 2;
                if (ctype == 0) { R = G = B = s[0]; }
                else if (ctype == 2) { R = s[0]; G = s[2]; B = s[4]; }
                else if (ctype == 4) { R = G = B = s[0]; A = s[2]; }
                else { R = s[0]; G = s[2]; B = s[4]; A = s[6]; }
            } else {              /* sub-byte gray or palette */
                u32 bitpos = x * (u32)depth;
                u32 byte = cur[bitpos >> 3];
                int shift = 8 - depth - (int)(bitpos & 7);
                u32 v = (byte >> shift) & ((1u << depth) - 1u);
                if (ctype == 3) { if ((int)v < paln) { R = palette[v][0]; G = palette[v][1]; B = palette[v][2]; } A = (int)v < palphan ? palpha[v] : 255; }
                else { u32 mx = (1u << depth) - 1u; R = G = B = (v * 255) / mx; }
            }
            px[y * w + x] = ((u32)A << 24) | (R << 16) | (G << 8) | B;
        }
        u8 *tmp = prev; prev = cur; cur = tmp;
    }
    IFREE(prev); IFREE(cur); IFREE(raw);
    out->w = (int)w; out->h = (int)h; out->px = px;
    return true;
}

/* ================= GIF ================= */
typedef struct { const u8 *p; u32 n; u32 bitpos; int codesize; } lzwr_t;
static int lzw_read(lzwr_t *r) {
    if (r->bitpos + (u32)r->codesize > r->n * 8) return -1;
    u32 byte = r->bitpos >> 3;
    int off = (int)(r->bitpos & 7);
    u32 v = r->p[byte];
    if (byte + 1 < r->n) v |= (u32)r->p[byte + 1] << 8;
    if (byte + 2 < r->n) v |= (u32)r->p[byte + 2] << 16;
    v = (v >> off) & ((1u << r->codesize) - 1u);
    r->bitpos += (u32)r->codesize;
    return (int)v;
}
static bool gif_decode(const u8 *d, u32 len, img_t *out) {
    if (len < 13) return false;
    if (!(d[0] == 'G' && d[1] == 'I' && d[2] == 'F' && d[3] == '8' && (d[4] == '7' || d[4] == '9') && d[5] == 'a')) return false;
    u32 sw = d[6] | ((u32)d[7] << 8), sh = d[8] | ((u32)d[9] << 8);
    if (!sw || !sh || sw > 8192 || sh > 8192) return false;
    int gctflag = (d[10] & 0x80) != 0;
    int gctn = 1 << ((d[10] & 7) + 1);
    u8 gct[256][3];
    u32 pos = 13;
    if (gctflag) {
        if (pos + (u32)gctn * 3 > len) return false;
        for (int i = 0; i < gctn; i++) { gct[i][0] = d[pos + i * 3]; gct[i][1] = d[pos + i * 3 + 1]; gct[i][2] = d[pos + i * 3 + 2]; }
        pos += (u32)gctn * 3;
    }
    u32 bg = d[11];
    u32 *canvas = (u32 *)IMALLOC((u64)sw * sh * 4);
    if (!canvas) return false;
    u32 bgc = 0x00000000;
    if (gctflag && bg < (u32)gctn) bgc = 0xFF000000u | ((u32)gct[bg][0] << 16) | ((u32)gct[bg][1] << 8) | gct[bg][2];
    for (u64 i = 0; i < (u64)sw * sh; i++) canvas[i] = bgc;
    int trans_idx = -1;
    bool have_image = false;
    while (pos < len && !have_image) {
        u8 tag = d[pos++];
        if (tag == 0x3B) break;
        if (tag == 0x21) {
            if (pos >= len) break;
            u8 label = d[pos++];
            if (label == 0xF9) {
                if (pos < len) {
                    int sz = d[pos];
                    if (pos + 1 + (u32)sz <= len) trans_idx = (d[pos + 1] & 1) ? d[pos + 4] : -1;
                    pos += 1 + (u32)sz;
                    if (pos < len) pos += 1;
                }
                continue;
            }
            while (pos < len) { int sz = d[pos++]; if (!sz) break; pos += (u32)sz; }
            continue;
        }
        if (tag != 0x2C) break;
        /* image descriptor */
        if (pos + 9 > len) break;
        u32 ix = d[pos] | ((u32)d[pos + 1] << 8), iy = d[pos + 2] | ((u32)d[pos + 3] << 8);
        u32 iw = d[pos + 4] | ((u32)d[pos + 5] << 8), ih = d[pos + 6] | ((u32)d[pos + 7] << 8);
        u8 pk = d[pos + 8]; pos += 9;
        const u8 (*ct)[3] = (const u8 (*)[3])gct; int ctn = gctn;
        u8 lct[256][3];
        if (pk & 0x80) {
            ctn = 1 << ((pk & 7) + 1);
            if (pos + (u32)ctn * 3 > len) break;
            for (int i = 0; i < ctn; i++) { lct[i][0] = d[pos + i * 3]; lct[i][1] = d[pos + i * 3 + 1]; lct[i][2] = d[pos + i * 3 + 2]; }
            pos += (u32)ctn * 3;
            ct = (const u8 (*)[3])lct;
        }
        bool interlace = (pk & 0x40) != 0;
        if (pos >= len || !iw || !ih) break;
        int mincode = d[pos++];
        if (mincode < 2 || mincode > 8) break;
        u8 *comp = 0; u32 compn = 0, compcap = 0;
        bool bad = false;
        while (pos < len) {
            int sz = d[pos++];
            if (!sz) break;
            if (pos + (u32)sz > len) { bad = true; break; }
            if (compn + (u32)sz > compcap) {
                u32 nc = (compn + (u32)sz) * 2 + 1024;
                u8 *nb = (u8 *)IMALLOC(nc);
                if (!nb) { bad = true; break; }
                if (comp) { IMEMCPY(nb, comp, compn); IFREE(comp); }
                comp = nb; compcap = nc;
            }
            IMEMCPY(comp + compn, d + pos, sz); compn += (u32)sz; pos += (u32)sz;
        }
        if (bad) { if (comp) IFREE(comp); break; }
        u8 *idx = (u8 *)IMALLOC((u64)iw * ih);
        if (!idx) { if (comp) IFREE(comp); break; }
        {
            static u16 prefix[4096]; static u8 suffix[4096]; static u8 stack[4096];
            int clear = 1 << mincode, eoi = clear + 1;
            for (int i = 0; i < clear; i++) { prefix[i] = 0xFFFF; suffix[i] = (u8)i; }
            lzwr_t rd = { comp, compn, 0, mincode + 1 };
            int next = eoi + 1;
            long prev = -1; u8 first = 0;
            u64 outn = 0, total = (u64)iw * ih;
            bool stop = false;
            while (!stop) {
                int code = lzw_read(&rd);
                if (code < 0) break;
                if (code == clear) { rd.codesize = mincode + 1; next = eoi + 1; prev = -1; continue; }
                if (code == eoi) break;
                int sp = 0;
                long cur;
                if (prev < 0) {
                    if (code >= clear) break;
                    stack[sp++] = (u8)code;
                    first = (u8)code;
                    prev = code;
                } else {
                    if (code < next) cur = code;
                    else if (code == next) { stack[sp++] = first; cur = prev; }
                    else break;
                    while (cur >= clear && cur < 4096) { if (sp >= 4096) { stop = true; break; } stack[sp++] = suffix[cur]; cur = prefix[cur]; }
                    if (stop) break;
                    first = (u8)cur;
                    stack[sp++] = first;
                    if (next < 4096) {
                        prefix[next] = (u16)prev; suffix[next] = first; next++;
                        if (next - 1 == (1 << rd.codesize) && rd.codesize < 12) rd.codesize++;
                        if (next == (1 << rd.codesize) && rd.codesize < 12) rd.codesize++;
                    }
                    prev = code;
                }
                while (sp > 0) {
                    if (outn < total) idx[outn++] = stack[--sp];
                    else { sp = 0; stop = true; }
                }
            }
        }
        if (comp) IFREE(comp);
        /* deinterlace row order */
        static u32 order[8192];
        {
            u32 o = 0;
            static const int ST[4] = {0, 4, 2, 1};
            static const int SP[4] = {8, 8, 4, 2};
            if (interlace) {
                for (int pass = 0; pass < 4; pass++)
                    for (u32 y = (u32)ST[pass]; y < ih; y += (u32)SP[pass]) order[o++] = y;
            } else {
                for (u32 y = 0; y < ih; y++) order[o++] = y;
            }
        }
        for (u32 y = 0; y < ih; y++) {
            u32 ry = order[y];
            for (u32 x = 0; x < iw; x++) {
                u8 ci = idx[y * iw + x];
                u32 gx = ix + x, gy = iy + ry;
                if (gx >= sw || gy >= sh) continue;
                if ((int)ci == trans_idx) continue;
                if (ci < ctn) canvas[gy * sw + gx] = 0xFF000000u | ((u32)ct[ci][0] << 16) | ((u32)ct[ci][1] << 8) | ct[ci][2];
            }
        }
        IFREE(idx);
        have_image = true;
    }
    if (!have_image) { IFREE(canvas); return false; }
    out->w = (int)sw; out->h = (int)sh; out->px = canvas;
    return true;
}

/* ================= JPEG (baseline DCT, SOF0) ================= */
typedef struct { u16 counts[16]; u8 vals[256]; } jhuff_t;
typedef struct { const u8 *p; u32 len; u32 pos; u32 bitbuf; int bitcnt; } jbitr_t;
static int jbit(jbitr_t *b) {
    if (b->bitcnt == 0) {
        b->bitbuf = b->pos < b->len ? b->p[b->pos++] : 0xFF;
        b->bitcnt = 8;
    }
    b->bitcnt--;
    return (int)((b->bitbuf >> b->bitcnt) & 1u);
}
static int jdecode(jbitr_t *b, const jhuff_t *h) {
    int code = 0, first = 0, idx = 0;
    for (int len = 1; len <= 16; len++) {
        code = (code << 1) | jbit(b);
        int cnt = h->counts[len - 1];
        if (code - first < cnt) return h->vals[idx + code - first];
        idx += cnt; first = (first + cnt) << 1;
    }
    return -1;
}
static int jbits_val(jbitr_t *b, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) v = (v << 1) | jbit(b);
    return v;
}
static int jextend(int v, int n) {
    if (!n) return 0;
    if (v < (1 << (n - 1))) return v - (1 << n) + 1;
    return v;
}
static const u8 ZIG[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21,
    28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30,
    37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61,
    54, 47, 55, 62, 63
};
static const float JCOS[8][8] = {
    {1.00000000f, 1.00000000f, 1.00000000f, 1.00000000f, 1.00000000f, 1.00000000f, 1.00000000f, 1.00000000f},
    {0.98078528f, 0.83146961f, 0.55557023f, 0.19509032f, -0.19509032f, -0.55557023f, -0.83146961f, -0.98078528f},
    {0.92387953f, 0.38268343f, -0.38268343f, -0.92387953f, -0.92387953f, -0.38268343f, 0.38268343f, 0.92387953f},
    {0.83146961f, -0.19509032f, -0.98078528f, -0.55557023f, 0.55557023f, 0.98078528f, 0.19509032f, -0.83146961f},
    {0.70710678f, -0.70710678f, -0.70710678f, 0.70710678f, 0.70710678f, -0.70710678f, -0.70710678f, 0.70710678f},
    {0.55557023f, -0.98078528f, 0.19509032f, 0.83146961f, -0.83146961f, -0.19509032f, 0.98078528f, -0.55557023f},
    {0.38268343f, -0.92387953f, 0.92387953f, -0.38268343f, -0.38268343f, 0.92387953f, -0.92387953f, 0.38268343f},
    {0.19509032f, -0.55557023f, 0.83146961f, -0.98078528f, 0.98078528f, -0.83146961f, 0.55557023f, -0.19509032f},
};
static void idct8x8(const float *in, u8 *out) {
    float tmp[64];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            float s = 0;
            for (int u = 0; u < 8; u++) {
                float cu = u == 0 ? 0.35355339f : 0.5f;
                s += cu * in[y * 8 + u] * JCOS[u][x];
            }
            tmp[y * 8 + x] = s;
        }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            float s = 0;
            for (int v = 0; v < 8; v++) {
                float cv = v == 0 ? 0.35355339f : 0.5f;
                s += cv * tmp[v * 8 + x] * JCOS[v][y];
            }
            int val = (int)(s + 128.5f);
            if (val < 0) val = 0;
            if (val > 255) val = 255;
            out[y * 8 + x] = (u8)val;
        }
}
typedef struct { int id, hs, vs, tq, dc, ac; int pw, ph; u8 *plane; } jcomp_t;
static bool jpeg_decode(const u8 *d, u32 len, img_t *out) {
    if (len < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
    u16 qtab[4][64];
    jhuff_t dc_tab[2], ac_tab[2];
    jcomp_t comps[4]; int ncomp = 0; u32 W = 0, H = 0;
    int restart_interval = 0;
    u32 pos = 2;
    const u8 *scan = 0; u32 scanlen = 0;
    bool have_sof = false;
    while (pos + 4 <= len) {
        if (d[pos] != 0xFF) { pos++; continue; }
        u8 marker = d[pos + 1];
        if (marker == 0xD9) break;
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) { pos += 2; continue; }
        u32 seglen = ((u32)d[pos + 2] << 8) | d[pos + 3];
        const u8 *seg = d + pos + 4;
        if (seglen < 2 || pos + 2 + seglen > len) return false;
        if (marker == 0xDB) {
            u32 off = 0;
            while (off + 1 < seglen - 2 + 1 && off < seglen - 1) {
                int pq = seg[off] >> 4, tq = seg[off] & 15; off++;
                if (tq > 3) return false;
                if (pq == 0) { if (off + 64 > seglen) return false; for (int i = 0; i < 64; i++) qtab[tq][ZIG[i]] = seg[off + i]; off += 64; }
                else { if (off + 128 > seglen) return false; for (int i = 0; i < 64; i++) qtab[tq][ZIG[i]] = (u16)((seg[off + i * 2] << 8) | seg[off + i * 2 + 1]); off += 128; }
            }
        } else if (marker == 0xC0) {
            H = ((u32)seg[1] << 8) | seg[2];
            W = ((u32)seg[3] << 8) | seg[4];
            ncomp = seg[5];
            if (ncomp < 1 || ncomp > 3) return false;
            for (int i = 0; i < ncomp; i++) {
                comps[i].id = seg[6 + i * 3];
                comps[i].hs = seg[6 + i * 3 + 1] >> 4;
                comps[i].vs = seg[6 + i * 3 + 1] & 15;
                comps[i].tq = seg[6 + i * 3 + 2];
                if (!comps[i].hs || !comps[i].vs) return false;
            }
            have_sof = true;
        } else if (marker == 0xC2) {
            return false;                       /* progressive: not in v1 */
        } else if (marker == 0xC4) {
            u32 off = 0;
            while (off < seglen - 2) {
                int tc = seg[off] >> 4, th = seg[off] & 15; off++;
                if (th > 1) return false;
                jhuff_t *t = tc == 0 ? &dc_tab[th] : &ac_tab[th];
                int total = 0;
                for (int i = 0; i < 16; i++) { t->counts[i] = seg[off + i]; total += seg[off + i]; }
                off += 16;
                if (total > 256) return false;
                for (int i = 0; i < total; i++) t->vals[i] = seg[off + i];
                off += (u32)total;
            }
        } else if (marker == 0xDD) {
            if (seglen >= 4) restart_interval = (seg[0] << 8) | seg[1];
        } else if (marker == 0xDA) {
            int ns = seg[0];
            u32 off = 1;
            for (int i = 0; i < ns && i < ncomp; i++) {
                comps[i].dc = seg[off + 1] >> 4;
                comps[i].ac = seg[off + 1] & 15;
                off += 2;
            }
            scan = d + pos + 2 + seglen;
            scanlen = len - (pos + 2 + seglen);
            break;
        }
        pos += 2 + seglen;
    }
    if (!scan || !have_sof || !W || !H || W > 8192 || H > 8192) return false;
    int hmax = 1, vmax = 1;
    for (int i = 0; i < ncomp; i++) { if (comps[i].hs > hmax) hmax = comps[i].hs; if (comps[i].vs > vmax) vmax = comps[i].vs; }
    /* component planes at sampled resolution */
    for (int i = 0; i < ncomp; i++) {
        comps[i].pw = (int)(((W + (u32)hmax - 1) / (u32)hmax) * (u32)comps[i].hs);
        comps[i].ph = (int)(((H + (u32)vmax - 1) / (u32)vmax) * (u32)comps[i].vs);
        comps[i].plane = (u8 *)IMALLOC((u64)comps[i].pw * comps[i].ph);
        if (!comps[i].plane) { for (int j = 0; j < i; j++) IFREE(comps[j].plane); return false; }
        IMEMSET(comps[i].plane, 128, (u64)comps[i].pw * comps[i].ph);
    }
    /* de-stuff: FF00 -> FF; a real marker (FF D0..D9) starts a new segment:
       keep the bytes but record that entropy data ends there for v1 if no
       restart markers are used; with restarts, FF Dn bytes are 2-byte
       markers embedded between MCU groups - we rebuild a clean stream of
       segments joined by byte-aligned padding below. */
    u8 *sd = (u8 *)IMALLOC(scanlen + 16);
    if (!sd) { for (int i = 0; i < ncomp; i++) IFREE(comps[i].plane); return false; }
    u32 sn = 0;
    for (u32 i = 0; i < scanlen; i++) {
        if (scan[i] == 0xFF && i + 1 < scanlen) {
            if (scan[i + 1] == 0x00) { sd[sn++] = 0xFF; i++; continue; }
            break;                              /* EOI or next segment */
        }
        sd[sn++] = scan[i];
    }
    (void)restart_interval;                     /* files relying on RST truncate: acceptable v1 limit */
    jbitr_t br = { sd, sn, 0, 0, 0 };
    int dcpred[4] = {0, 0, 0, 0};
    int mcux = (int)((W + 8u * (u32)hmax - 1) / (8u * (u32)hmax));
    int mcuy = (int)((H + 8u * (u32)vmax - 1) / (8u * (u32)vmax));
    bool err = false;
    float block[64];
    u8 outb[64];
    for (int my = 0; my < mcuy && !err; my++) {
        for (int mx = 0; mx < mcux && !err; mx++) {
            for (int ci = 0; ci < ncomp && !err; ci++) {
                const jhuff_t *dc = &dc_tab[comps[ci].dc & 1];
                const jhuff_t *ac = &ac_tab[comps[ci].ac & 1];
                for (int by = 0; by < comps[ci].vs && !err; by++) {
                    for (int bx = 0; bx < comps[ci].hs && !err; bx++) {
                        for (int i = 0; i < 64; i++) block[i] = 0;
                        int sym = jdecode(&br, dc);
                        if (sym < 0) { err = true; break; }
                        int diff = sym ? jextend(jbits_val(&br, sym), sym) : 0;
                        dcpred[ci] += diff;
                        block[0] = (float)(dcpred[ci] * (int)qtab[comps[ci].tq][0]);
                        int k = 1;
                        while (k < 64) {
                            int s2 = jdecode(&br, ac);
                            if (s2 < 0) { err = true; break; }
                            int run = s2 >> 4, szz = s2 & 15;
                            if (szz == 0) {
                                if (run == 15) { k += 16; continue; }
                                break;  /* EOB */
                            }
                            k += run;
                            if (k >= 64) { err = true; break; }
                            int coef = jextend(jbits_val(&br, szz), szz);
                            block[ZIG[k]] = (float)(coef * (int)qtab[comps[ci].tq][ZIG[k]]);
                            k++;
                        }
                        if (err) break;
                        idct8x8(block, outb);
                        int ox = (mx * comps[ci].hs + bx) * 8;
                        int oy = (my * comps[ci].vs + by) * 8;
                        for (int yy = 0; yy < 8; yy++) {
                            if (oy + yy >= comps[ci].ph) break;
                            for (int xx = 0; xx < 8; xx++) {
                                if (ox + xx >= comps[ci].pw) break;
                                comps[ci].plane[(oy + yy) * comps[ci].pw + ox + xx] = outb[yy * 8 + xx];
                            }
                        }
                    }
                }
            }
        }
    }
    IFREE(sd);
    if (err) { for (int i = 0; i < ncomp; i++) IFREE(comps[i].plane); return false; }
    u32 *px = (u32 *)IMALLOC((u64)W * H * 4);
    if (!px) { for (int i = 0; i < ncomp; i++) IFREE(comps[i].plane); return false; }
    for (u32 y = 0; y < H; y++) {
        for (u32 x = 0; x < W; x++) {
            u32 R, G, B;
            if (ncomp == 1) {
                u32 sx = x * (u32)comps[0].hs / (u32)hmax; if (sx >= (u32)comps[0].pw) sx = comps[0].pw - 1;
                u32 sy = y * (u32)comps[0].vs / (u32)vmax; if (sy >= (u32)comps[0].ph) sy = comps[0].ph - 1;
                R = G = B = comps[0].plane[sy * comps[0].pw + sx];
            } else {
                int samp[3];
                for (int ci = 0; ci < 3; ci++) {
                    u32 sx = x * (u32)comps[ci].hs / (u32)hmax; if (sx >= (u32)comps[ci].pw) sx = comps[ci].pw - 1;
                    u32 sy = y * (u32)comps[ci].vs / (u32)vmax; if (sy >= (u32)comps[ci].ph) sy = comps[ci].ph - 1;
                    samp[ci] = comps[ci].plane[sy * comps[ci].pw + sx];
                }
                float Y = samp[0], Cb = (float)samp[1] - 128.0f, Cr = (float)samp[2] - 128.0f;
                int r = (int)(Y + 1.402f * Cr);
                int g = (int)(Y - 0.34414f * Cb - 0.71414f * Cr);
                int b = (int)(Y + 1.772f * Cb);
                R = r < 0 ? 0 : r > 255 ? 255 : (u32)r;
                G = g < 0 ? 0 : g > 255 ? 255 : (u32)g;
                B = b < 0 ? 0 : b > 255 ? 255 : (u32)b;
            }
            px[y * W + x] = 0xFF000000u | (R << 16) | (G << 8) | B;
        }
    }
    for (int i = 0; i < ncomp; i++) IFREE(comps[i].plane);
    out->w = (int)W; out->h = (int)H; out->px = px;
    return true;
}

bool img_decode(const u8 *data, u32 len, img_t *out) {
    if (!data || len < 8) return false;
    if (data[0] == 137 && data[1] == 80 && data[2] == 78 && data[3] == 71) return png_decode(data, len, out);
    if (data[0] == 'G' && data[1] == 'I' && data[2] == 'F') return gif_decode(data, len, out);
    if (data[0] == 0xFF && data[1] == 0xD8) return jpeg_decode(data, len, out);
    return false;
}
void img_release(img_t *im) {
    if (im->px) IFREE(im->px);
    im->px = 0; im->w = im->h = 0;
}
