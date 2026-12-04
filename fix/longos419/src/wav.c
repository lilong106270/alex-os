/* wav.c - o194: minimal WAV/PCM parser. Freestanding: no libc, only
   types.h. The same file compiles on the host for the reference tool
   (wavfnv), which must produce byte-identical canonical PCM. */
#include "wav.h"

static u16 rd16(const u8 *p) { return (u16)((u16)p[0] | ((u16)p[1] << 8)); }
static u32 rd32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static bool tag_eq4(const u8 *p, const char *t) {
    return p[0] == (u8)t[0] && p[1] == (u8)t[1] && p[2] == (u8)t[2] && p[3] == (u8)t[3];
}

int wav_parse(const u8 *d, u32 n, wav_info_t *info) {
    if (!d || !info) return -2;
    info->rate = 0; info->ch = 0; info->bits = 0;
    info->data_off = 0; info->data_len = 0; info->total_frames = 0;
    if (n < 12) return -2;
    if (!tag_eq4(d, "RIFF") || !tag_eq4(d + 8, "WAVE")) return -1;
    bool have_fmt = false, have_data = false;
    u16 fmt = 0; u16 ch = 0; u16 bits = 0; u32 rate = 0; u32 block_align = 0;
    u32 off = 12;
    while (off + 8 <= n) {
        u32 sz = rd32(d + off + 4);
        u32 body = off + 8;
        if (body > n) return -2;
        if (tag_eq4(d + off, "fmt ")) {
            if (sz < 16 || body + 16 > n) return -2;
            fmt = rd16(d + body);
            ch = rd16(d + body + 2);
            rate = rd32(d + body + 4);
            block_align = rd16(d + body + 12);
            bits = rd16(d + body + 14);
            have_fmt = true;
        } else if (tag_eq4(d + off, "data")) {
            if (body + sz > n) return -2;
            info->data_off = body;
            info->data_len = sz;
            have_data = true;
        }
        off = body + sz + (sz & 1);   /* chunks are word-aligned */
    }
    if (!have_fmt) return -3;
    if (fmt != 1) return -4;
    if (ch != 1 && ch != 2) return -5;
    if (bits != 8 && bits != 16) return -6;
    if (rate == 0 || rate > 96000) return -7;
    if (!have_data || info->data_len == 0) return -8;
    u32 ba = (u32)ch * (bits / 8);
    if (ba == 0 || block_align != ba) return -9;
    if (info->data_len % ba != 0) return -9;
    info->rate = rate; info->ch = ch; info->bits = bits;
    info->total_frames = info->data_len / ba;
    return 0;
}

u32 wav_expand(const u8 *d, const wav_info_t *info, u8 *out, u32 cap) {
    if (!d || !info || !out) return 0;
    u32 need = info->total_frames * 4;
    if (need > cap) return 0;
    u32 frames = info->total_frames;
    u32 bytes_per = (u32)info->ch * (info->bits / 8);
    for (u32 f = 0; f < frames; f++) {
        const u8 *s = d + info->data_off + f * bytes_per;
        short l, r;
        if (info->bits == 8) {
            l = (short)(((int)s[0] - 128) << 8);
            r = (info->ch == 2) ? (short)(((int)s[1] - 128) << 8) : l;
        } else {
            l = (short)rd16(s);
            r = (info->ch == 2) ? (short)rd16(s + 2) : l;
        }
        u32 o = f * 4;
        out[o + 0] = (u8)(l & 0xFF); out[o + 1] = (u8)((l >> 8) & 0xFF);
        out[o + 2] = (u8)(r & 0xFF); out[o + 3] = (u8)((r >> 8) & 0xFF);
    }
    return need;
}

u32 wav_fnv1a(const u8 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}
