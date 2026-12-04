/* aacdec_glue — AAC decode glue: MSE layer (jsdom.c) <-> the
 * self-developed AAC-LC decoder (src/aacdec.c). See aacdec_glue.h
 * and streaming-fmp4/checkpoint.md G3 sections.
 *
 * AAC-LC has no decoder delay in this implementation: one
 * raw_data_block in, 1024 samples per channel out, so there is no
 * drain/flush step — endOfStream only reports the final stats. */
#include "aacdec_glue.h"

#include <stdlib.h>
#include <string.h>

#include "aacdec.h"

struct aacdec_glue {
    aacdec_t *dec;
    short pcm[1024 * 2];     /* one frame, interleaved, <= 2 ch */
    u32 frames;
    u64 samples_per_ch;
    u64 digest;
    u32 errors;
    int dead;
    aacdec_pcm_cb cb;        /* G5: presentation callback */
    void *cb_ctx;
};

/* FNV-1a 64, same constants and per-frame layout as the host
 * harness (tools/aacdigest.c); see the header for the definition. */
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
static u64 fnv_mix_s16le(u64 h, const short *p, u32 n) {
    for (u32 i = 0; i < n; i++) {
        u16 v = (u16)p[i];
        u8 b[2];
        b[0] = (u8)v; b[1] = (u8)(v >> 8);
        h = fnv_mix(h, b, 2);
    }
    return h;
}

aacdec_glue_t *aacdec_glue_open_esds(const u8 *esds, u32 esds_len) {
    if (!esds || !esds_len) return NULL;
    aacdec_glue_t *g = (aacdec_glue_t *)malloc(sizeof(aacdec_glue_t));
    if (!g) return NULL;
    memset(g, 0, sizeof(*g));
    g->dec = (aacdec_t *)malloc(sizeof(aacdec_t));
    if (!g->dec) { free(g); return NULL; }
    memset(g->dec, 0, sizeof(aacdec_t));
    g->digest = FNV_OFFSET;
    if (aacdec_open_esds(g->dec, esds, esds_len) < 0) {
        free(g->dec);
        free(g);
        return NULL;
    }
    return g;
}

int aacdec_glue_feed(aacdec_glue_t *g, const u8 *data, u32 len) {
    if (!g || g->dead) return -4;
    if (!data || !len) return -4;
    int rc = aacdec_decode(g->dec, data, len, g->pcm);
    if (rc < 0) {
        g->errors++;
        g->dead = 1;
        return rc;
    }
    u32 ch = (u32)g->dec->channels;
    u64 dg = fnv_mix_u32le(g->digest, ch);
    dg = fnv_mix_s16le(dg, g->pcm, (u32)rc * ch);
    g->digest = dg;
    g->frames++;
    g->samples_per_ch += (u64)rc;
    if (g->cb) g->cb(g->cb_ctx, g->pcm, (u32)rc, ch,
                     (u32)g->dec->sample_rate);
    return 0;
}

void aacdec_glue_set_pcm_cb(aacdec_glue_t *g, aacdec_pcm_cb cb, void *ctx) {
    if (!g) return;
    g->cb = cb;
    g->cb_ctx = ctx;
}

void aacdec_glue_stats(const aacdec_glue_t *g, u32 *frames,
                       u64 *samples_per_ch, u64 *digest,
                       u32 *sample_rate, u32 *channels, u32 *errors) {
    if (!g) return;
    if (frames) *frames = g->frames;
    if (samples_per_ch) *samples_per_ch = g->samples_per_ch;
    if (digest) *digest = g->digest;
    if (sample_rate) *sample_rate = (u32)g->dec->sample_rate;
    if (channels) *channels = (u32)g->dec->channels;
    if (errors) *errors = g->errors;
}

void aacdec_glue_close(aacdec_glue_t *g) {
    if (!g) return;
    free(g->dec);
    free(g);
}
