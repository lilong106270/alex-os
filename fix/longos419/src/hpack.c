/* hpack.c - HPACK header compression (RFC 7541) for HTTP/2 (o210).
 * Decoder + minimal client request encoder. No .bss assumptions:
 * the Huffman tree is rebuilt explicitly per connection and the
 * dynamic table is initialised explicitly (see hpack.h). */
#include "hpack.h"
#include "hpack_huff.h"
#include "hpack_static.h"

static int hs_len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void hs_memcpy(u8 *d, const u8 *s, u32 n) {
    u32 i; for (i = 0; i < n; i++) d[i] = s[i];
}
static bool hs_eq_ci(const char *a, const char *b) {
    int i = 0;
    for (;; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
        if (!x) return true;
    }
}

/* ---------- Huffman decode tree (rebuilt per connection) ---------- */
#define HUFF_NODES 600
static int huff_l[HUFF_NODES], huff_r[HUFF_NODES], huff_sym[HUFF_NODES];
static int huff_n;

void hpack_huff_build(void) {
    int i, b, node;
    huff_n = 1;                       /* node 0 = root */
    huff_l[0] = huff_r[0] = -1; huff_sym[0] = -1;
    for (i = 0; i < 257; i++) {
        u32 code = hpack_huff_codes[i].code;
        int nbits = hpack_huff_codes[i].nbits;
        node = 0;
        for (b = nbits - 1; b >= 0; b--) {
            int bit = (int)((code >> b) & 1u);
            int *next = bit ? &huff_r[node] : &huff_l[node];
            if (*next < 0) {
                *next = huff_n;
                huff_l[huff_n] = huff_r[huff_n] = -1;
                huff_sym[huff_n] = -1;
                huff_n++;
                if (huff_n >= HUFF_NODES) return;  /* cannot happen (257 leaves) */
            }
            node = *next;
        }
        huff_sym[node] = i;           /* leaf: last writer wins (EOS is unique) */
    }
}

/* Decode a Huffman-coded string of `len` bytes into `out` (cap bytes
 * incl. NUL). Returns bytes written (excl. NUL) or -1 on error.
 * A trailing partial symbol is accepted only as EOS padding: fewer
 * than 8 bits, all ones (RFC 7541 5.2). */
static int huff_decode_str(const u8 *p, u32 len, char *out, u32 cap) {
    u32 bitpos = 0, outlen = 0;
    int node = 0, pbits = 0;
    u32 pval = 0;
    while (bitpos < len * 8u) {
        u8 byte = p[bitpos >> 3];
        int bit = (byte >> (7 - (bitpos & 7u))) & 1;
        bitpos++;
        pbits++;
        pval = (pval << 1) | (u32)bit;
        node = bit ? huff_r[node] : huff_l[node];
        if (node < 0) return -1;
        if (huff_sym[node] >= 0) {
            int sym = huff_sym[node];
            if (sym == 256) return -1;         /* EOS inside a string */
            if (outlen + 1 >= cap) return -1;
            out[outlen++] = (char)sym;
            node = 0; pbits = 0; pval = 0;
        }
    }
    if (node != 0) {
        if (pbits >= 8) return -1;
        if (pval != (u32)((1u << pbits) - 1u)) return -1;
    }
    out[outlen] = 0;
    return (int)outlen;
}

/* ---------- Integer coding (RFC 7541 5.1) ---------- */
/* Decode an integer whose first byte is `first` with `prefix` bits.
 * `pos` points just past `first`. Returns false on truncation/overflow. */
static bool hpack_int_dec(u8 first, u32 prefix, const u8 *p, u32 len,
                          u32 *pos, u32 *out) {
    u32 max = (1u << prefix) - 1u;
    u32 v = first & (u8)max;
    u32 shift = 0;
    if (v < max) { *out = v; return true; }
    for (;;) {
        u8 b;
        if (*pos >= len) return false;
        if (shift > 28) return false;   /* overflow guard */
        b = p[*pos]; (*pos)++;
        v += (u32)(b & 0x7f) << shift;
        shift += 7;
        if (!(b & 0x80)) break;
    }
    *out = v;
    return true;
}

/* Encode an integer with `prefix` bits into out (cap bytes).
 * Returns bytes written or -1. */
static int hpack_int_enc(u8 *out, u32 cap, u32 prefix, u8 first_mask,
                         u32 v) {
    u32 max = (1u << prefix) - 1u;
    u32 n = 0;
    if (cap < 1) return -1;
    if (v < max) { out[0] = (u8)(first_mask | v); return 1; }
    out[0] = (u8)(first_mask | max);
    n = 1;
    v -= max;
    while (v >= 0x80) {
        if (n >= cap) return -1;
        out[n++] = (u8)((v & 0x7f) | 0x80);
        v >>= 7;
    }
    if (n >= cap) return -1;
    out[n++] = (u8)v;
    return (int)n;
}

/* Decode a string at *pos (length-prefixed, Huffman flag in the
 * length byte). Copies into out (cap incl. NUL). Returns false on
 * truncation, overlong string, or bad Huffman data. */
static bool hpack_str_dec(const u8 *p, u32 len, u32 *pos, char *out,
                          u32 cap) {
    u8 first; u32 slen, avail;
    bool huff;
    if (*pos >= len) return false;
    first = p[*pos]; (*pos)++;
    huff = (first & 0x80) != 0;
    if (!hpack_int_dec(first, 7, p, len, pos, &slen)) return false;
    avail = len - *pos;
    if (slen > avail) return false;
    if (huff) {
        int n = huff_decode_str(p + *pos, slen, out, cap);
        if (n < 0) return false;
    } else {
        if (slen + 1 > cap) return false;
        hs_memcpy((u8 *)out, p + *pos, slen);
        out[slen] = 0;
    }
    *pos += slen;
    return true;
}

/* Encode a plain (non-Huffman) string at *n. Returns false on overflow. */
static bool hpack_str_enc(u8 *out, u32 cap, u32 *n, const char *s) {
    int slen = hs_len(s);
    int w = hpack_int_enc(out + *n, cap - *n, 7, 0, (u32)slen);
    if (w < 0) return false;
    if (*n + (u32)w + (u32)slen > cap) return false;
    hs_memcpy(out + *n + (u32)w, (const u8 *)s, (u32)slen);
    *n += (u32)w + (u32)slen;
    return true;
}

/* ---------- Dynamic table ---------- */
void hpack_dec_init(hpack_dec_t *d) {
    d->count = 0;
    d->total = 0;
    d->max_size = HPACK_DYN_MAX_BYTES;
}

static void dyn_evict(hpack_dec_t *d) {
    while (d->count > 0 && d->total > d->max_size) {
        d->total -= d->sizes[d->count - 1];
        d->count--;
    }
}

static bool dyn_insert(hpack_dec_t *d, const char *name, const char *value) {
    /* Snapshot first: name/value may point into the dynamic table
     * itself, which the shift below rewrites. */
    char nbuf[HPACK_NAME_MAX], vbuf[HPACK_VAL_MAX];
    int nl = hs_len(name), vl = hs_len(value);
    u32 size;
    int i;
    if (nl >= HPACK_NAME_MAX || vl >= HPACK_VAL_MAX) return false;
    hs_memcpy((u8 *)nbuf, (const u8 *)name, (u32)nl + 1);
    hs_memcpy((u8 *)vbuf, (const u8 *)value, (u32)vl + 1);
    name = nbuf; value = vbuf;
    size = (u32)(nl + vl + 32);
    if (size > d->max_size) return false;   /* entry alone too big: drop it */
    while (d->count > 0 && d->total + size > d->max_size) {
        d->total -= d->sizes[d->count - 1];
        d->count--;
    }
    if (d->count >= HPACK_DYN_MAX_ENT) {
        d->total -= d->sizes[d->count - 1];
        d->count--;
    }
    for (i = d->count; i > 0; i--) {
        int j;
        for (j = 0; j < HPACK_NAME_MAX; j++) d->names[i][j] = d->names[i - 1][j];
        for (j = 0; j < HPACK_VAL_MAX; j++) d->values[i][j] = d->values[i - 1][j];
        d->sizes[i] = d->sizes[i - 1];
    }
    hs_memcpy((u8 *)d->names[0], (const u8 *)name, (u32)nl + 1);
    hs_memcpy((u8 *)d->values[0], (const u8 *)value, (u32)vl + 1);
    d->sizes[0] = (u16)size;
    d->count++;
    d->total += size;
    return true;
}

/* Resolve a 1-based HPACK index into name/value. Returns false if the
 * index is out of range. */
static bool dyn_lookup(hpack_dec_t *d, u32 idx, const char **name,
                       const char **value) {
    if (idx == 0) return false;
    if (idx <= 61) {
        *name = hpack_static_table[idx - 1].name;
        *value = hpack_static_table[idx - 1].value;
        return true;
    }
    idx -= 62;
    if ((int)idx >= d->count) return false;
    *name = d->names[idx];
    *value = d->values[idx];
    return true;
}

/* ---------- Block decode ---------- */
int hpack_decode(hpack_dec_t *d, const u8 *block, u32 len,
                 hpack_hdr_t *out, int max_hdrs) {
    u32 pos = 0;
    int n = 0;
    while (pos < len) {
        u8 b = block[pos++];
        if (b & 0x80) {
            /* Indexed field (7-bit prefix). */
            u32 idx; const char *name, *value;
            if (!hpack_int_dec(b, 7, block, len, &pos, &idx)) return -1;
            if (!dyn_lookup(d, idx, &name, &value)) return -1;
            if (n >= max_hdrs) return -1;
            if (hs_len(name) >= HPACK_NAME_MAX ||
                hs_len(value) >= HPACK_VAL_MAX) return -1;
            hs_memcpy((u8 *)out[n].name, (const u8 *)name, (u32)hs_len(name) + 1);
            hs_memcpy((u8 *)out[n].value, (const u8 *)value, (u32)hs_len(value) + 1);
            n++;
        } else if ((b & 0xc0) == 0x40) {
            /* Literal with incremental indexing (6-bit name index). */
            u32 nidx; const char *name;
            char namebuf[HPACK_NAME_MAX], valbuf[HPACK_VAL_MAX];
            if (!hpack_int_dec(b, 6, block, len, &pos, &nidx)) return -1;
            if (nidx == 0) {
                if (!hpack_str_dec(block, len, &pos, namebuf, HPACK_NAME_MAX)) return -1;
                name = namebuf;
            } else {
                const char *v;
                if (!dyn_lookup(d, nidx, &name, &v)) return -1;
            }
            if (!hpack_str_dec(block, len, &pos, valbuf, HPACK_VAL_MAX)) return -1;
            if (n >= max_hdrs) return -1;
            hs_memcpy((u8 *)out[n].name, (const u8 *)name, (u32)hs_len(name) + 1);
            hs_memcpy((u8 *)out[n].value, (const u8 *)valbuf, (u32)hs_len(valbuf) + 1);
            n++;
            if (!dyn_insert(d, name, valbuf)) return -1;
        } else if ((b & 0xf0) == 0x00 || (b & 0xf0) == 0x10) {
            /* Literal without indexing (0000) or never indexed (0001). */
            u32 nidx; const char *name;
            char namebuf[HPACK_NAME_MAX], valbuf[HPACK_VAL_MAX];
            if (!hpack_int_dec(b, 4, block, len, &pos, &nidx)) return -1;
            if (nidx == 0) {
                if (!hpack_str_dec(block, len, &pos, namebuf, HPACK_NAME_MAX)) return -1;
                name = namebuf;
            } else {
                const char *v;
                if (!dyn_lookup(d, nidx, &name, &v)) return -1;
            }
            if (!hpack_str_dec(block, len, &pos, valbuf, HPACK_VAL_MAX)) return -1;
            if (n >= max_hdrs) return -1;
            hs_memcpy((u8 *)out[n].name, (const u8 *)name, (u32)hs_len(name) + 1);
            hs_memcpy((u8 *)out[n].value, (const u8 *)valbuf, (u32)hs_len(valbuf) + 1);
            n++;
        } else if ((b & 0xe0) == 0x20) {
            /* Dynamic table size update (5-bit prefix). */
            u32 sz;
            if (!hpack_int_dec(b, 5, block, len, &pos, &sz)) return -1;
            if (sz > HPACK_DYN_MAX_BYTES) return -1;
            d->max_size = sz;
            dyn_evict(d);
        } else {
            return -1;   /* unreachable with the masks above, defensive */
        }
    }
    return n;
}

/* ---------- Minimal client request encoder ---------- */
int hpack_encode_req(u8 *out, u32 cap, const char *method,
                     const char *scheme, const char *path,
                     const char *authority) {
    u32 n = 0;
    int w;
    if (cap < 4) return -1;
    if (hs_eq_ci(method, "GET")) out[n++] = 0x82;
    else if (hs_eq_ci(method, "POST")) out[n++] = 0x83;
    else return -1;
    if (hs_eq_ci(scheme, "http")) out[n++] = 0x86;
    else if (hs_eq_ci(scheme, "https")) out[n++] = 0x87;
    else return -1;
    if (hs_eq_ci(path, "/")) {
        out[n++] = 0x84;
    } else {
        /* Literal without indexing, name index 4 (:path). */
        w = hpack_int_enc(out + n, cap - n, 4, 0x00, 4);
        if (w < 0) return -1;
        n += (u32)w;
        if (!hpack_str_enc(out, cap, &n, path)) return -1;
    }
    /* Literal without indexing, name index 1 (:authority), plain string. */
    w = hpack_int_enc(out + n, cap - n, 4, 0x00, 1);
    if (w < 0) return -1;
    n += (u32)w;
    if (!hpack_str_enc(out, cap, &n, authority)) return -1;
    return (int)n;
}

const char *hpack_find(const hpack_hdr_t *hdrs, int n, const char *name) {
    int i;
    for (i = 0; i < n; i++) {
        if (hs_eq_ci(hdrs[i].name, name)) return hdrs[i].value;
    }
    return 0;
}
