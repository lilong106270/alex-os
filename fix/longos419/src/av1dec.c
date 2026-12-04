/* av1dec — AV1 decode glue: MSE layer (jsdom.c) <-> vendored dav1d.
 * See av1dec.h and streaming-fmp4/checkpoint.md G2 section.
 *
 * dav1d runs single-threaded (Dav1dSettings.n_threads = 1), pure C
 * (HAVE_ASM = 0). Pictures are accounted (count + FNV-1a digest over
 * the Y plane) and released; presentation is G5's job. */
#include "av1dec.h"

#include <stdlib.h>
#include <string.h>
#include <errno.h>

#include "dav1d/dav1d.h"
#include "dav1d/common.h"

struct av1dec {
    Dav1dContext *ctx;
    u32 frames;
    u64 digest;
    u32 w, h;
    int dead;
    av1dec_frame_cb cb;    /* G5: presentation callback */
    void *cb_ctx;
};

/* FNV-1a 64. The rolling digest mixes, per frame in decode order:
 * width and height as 4-byte little-endian, then the Y plane row by
 * row (width * bytes-per-sample bytes per row, honoring stride).
 * The host reference implementation (ffmpeg rawvideo + digest tool)
 * follows the exact same definition. */
#define FNV_OFFSET 1469598103934665603ULL
#define FNV_PRIME 1099511628211ULL
static u64 fnv_mix(u64 h, const u8 *p, u32 n) {
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= FNV_PRIME; }
    return h;
}
static u64 fnv_mix_u32le(u64 h, u32 v) {
    u8 b[4];
    b[0] = (u8)v; b[1] = (u8)(v >> 8); b[2] = (u8)(v >> 16); b[3] = (u8)(v >> 24);
    return fnv_mix(h, b, 4);
}

static void av1dec_hash_picture(av1dec_t *d, const Dav1dPicture *pic) {
    const u32 w = (u32)pic->p.w, hgt = (u32)pic->p.h;
    const u32 bpp = pic->p.bpc > 8 ? 2 : 1;
    const u8 *plane = (const u8 *)pic->data[0];
    const u32 stride = (u32)pic->stride[0];
    u64 dg = fnv_mix_u32le(d->digest, w);
    dg = fnv_mix_u32le(dg, hgt);
    for (u32 y = 0; y < hgt; y++)
        dg = fnv_mix(dg, plane + (u64)y * stride, w * bpp);
    d->digest = dg;
    d->frames++;
    d->w = w; d->h = hgt;
}

/* Drain every picture currently available. Returns 0 when the drain
 * ended on EAGAIN (nothing more available), or a negative fatal
 * error. dav1d_get_picture sets its internal drain flag, so at end
 * of stream this also releases the final cached frame. */
static int av1dec_drain(av1dec_t *d) {
    for (;;) {
        Dav1dPicture pic;
        memset(&pic, 0, sizeof(pic));
        int res = dav1d_get_picture(d->ctx, &pic);
        if (res == 0) {
            av1dec_hash_picture(d, &pic);
            if (d->cb) {
                av1dec_frame_t f;
                memset(&f, 0, sizeof(f));
                for (int i = 0; i < 3; i++) {
                    f.plane[i] = (const u8 *)pic.data[i];
                    /* Dav1dPicture has stride[2]: data[1] and
                       data[2] share stride[1] (picture.h:116).
                       Reading pic.stride[2] is out of bounds and
                       hands the V plane a garbage stride — the G5
                       o235 first run caught exactly that (Y digest
                       perfect, RGB wrong). */
                    f.stride[i] = (int)pic.stride[i < 2 ? i : 1];
                }
                f.w = (u32)pic.p.w; f.h = (u32)pic.p.h;
                f.bpc = pic.p.bpc;
                f.layout = (int)pic.p.layout;
                f.matrix = pic.seq_hdr ? (int)pic.seq_hdr->mtrx : 2;
                f.full_range = pic.seq_hdr ? (int)pic.seq_hdr->color_range : 0;
                f.pts = pic.m.timestamp;
                d->cb(d->cb_ctx, &f);
            }
            dav1d_picture_unref(&pic);
            continue;
        }
        if (res == DAV1D_ERR(EAGAIN)) return 0;
        return res;
    }
}

/* Send one chunk, draining pictures whenever dav1d asks for room.
 * data/len may be 0/NULL for the end-of-stream flush marker. pts
 * (G5) is stamped into the data props so output pictures carry it;
 * INT64_MIN leaves the props at their unknown default. */
static int av1dec_send(av1dec_t *d, const u8 *data, u32 len, long long pts) {
    Dav1dData dd;
    memset(&dd, 0, sizeof(dd));
    if (len) {
        u8 *buf = dav1d_data_create(&dd, len);
        if (!buf) return DAV1D_ERR(ENOMEM);
        memcpy(buf, data, len);
        dd.m.timestamp = pts;
    }
    for (;;) {
        int res = dav1d_send_data(d->ctx, &dd);
        if (res == 0) return av1dec_drain(d);
        if (res == DAV1D_ERR(EAGAIN)) {
            /* Not consumed: drain what is available, then resend the
             * same Dav1dData (dav1d leaves it untouched on EAGAIN). */
            int dr = av1dec_drain(d);
            if (dr < 0) { dav1d_data_unref(&dd); return dr; }
            continue;
        }
        dav1d_data_unref(&dd);
        return res;
    }
}

av1dec_t *av1dec_open(const u8 *av1c, u32 av1c_len) {
    /* AV1CodecConfigurationRecord: 4 bytes of profile/level/chroma
     * fields, then the config OBUs (normally the Sequence Header OBU
     * plus optional metadata). The spec text puts a 16-bit big-endian
     * configOBUs_length in front of the OBUs, but the muxers behind
     * every real file measured so far (ffmpeg libsvtav1 and the
     * Bilibili encoder chain) omit it — the OBUs then start at
     * offset 4 and tile exactly to the end of the box (verified on
     * both samples). Accept either layout, validated by the first
     * OBU being a Sequence Header OBU with a size field. */
    if (!av1c || av1c_len < 5) return NULL;
    u32 obu_off = 0, obu_len = 0;
    if (av1c_len >= 7) {
        const u32 L = ((u32)av1c[4] << 8) | (u32)av1c[5];
        if (L > 0 && 6 + L <= av1c_len &&
            ((av1c[6] >> 3) & 0xF) == 1 && ((av1c[6] >> 1) & 1)) {
            obu_off = 6; obu_len = L;
        }
    }
    if (!obu_len && ((av1c[4] >> 3) & 0xF) == 1 && ((av1c[4] >> 1) & 1)) {
        obu_off = 4; obu_len = av1c_len - 4;
    }
    if (!obu_len) return NULL;

    av1dec_t *d = (av1dec_t *)malloc(sizeof(av1dec_t));
    if (!d) return NULL;
    memset(d, 0, sizeof(*d));
    d->digest = FNV_OFFSET;

    Dav1dSettings s;
    dav1d_default_settings(&s);
    s.n_threads = 1;        /* port contract: no pthread_create */
    s.max_frame_delay = 1;
    s.logger.callback = NULL; /* no logging in the kernel */
    if (dav1d_open(&d->ctx, &s) < 0) { free(d); return NULL; }

    if (av1dec_send(d, av1c + obu_off, obu_len, INT64_MIN) < 0) {
        dav1d_close(&d->ctx);
        free(d);
        return NULL;
    }
    return d;
}

int av1dec_feed(av1dec_t *d, const u8 *data, u32 len) {
    return av1dec_feed_pts(d, data, len, INT64_MIN);
}

int av1dec_feed_pts(av1dec_t *d, const u8 *data, u32 len, long long pts) {
    if (!d || d->dead) return DAV1D_ERR(EINVAL);
    if (!len) return 0;
    int res = av1dec_send(d, data, len, pts);
    if (res < 0) d->dead = 1;
    return res;
}

void av1dec_set_frame_cb(av1dec_t *d, av1dec_frame_cb cb, void *ctx) {
    if (!d) return;
    d->cb = cb;
    d->cb_ctx = ctx;
}

int av1dec_flush(av1dec_t *d) {
    if (!d || d->dead) return DAV1D_ERR(EINVAL);
    /* All input was consumed by feed(); the drain releases every
     * remaining picture including the final cached frame. */
    int dr = av1dec_drain(d);
    if (dr < 0) { d->dead = 1; return dr; }
    return 0;
}

void av1dec_stats(const av1dec_t *d, u32 *frames, u64 *digest, u32 *w, u32 *h) {
    if (!d) return;
    if (frames) *frames = d->frames;
    if (digest) *digest = d->digest;
    if (w) *w = d->w;
    if (h) *h = d->h;
}

void av1dec_close(av1dec_t *d) {
    if (!d) return;
    if (d->ctx) dav1d_close(&d->ctx);
    free(d);
}
