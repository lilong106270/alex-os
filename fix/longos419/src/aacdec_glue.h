/* aacdec_glue — AAC decode glue between the MSE layer (jsdom.c)
 * and the self-developed AAC-LC decoder (src/aacdec.c). Streaming
 * G3 second leg, mirroring the av1dec glue shape (G2).
 *
 * One instance per SourceBuffer audio track. Open configures the
 * decoder from the track's esds body (fmp4_track_t.config for mp4a
 * tracks); non-LC object types are rejected loudly by the decoder
 * and surface here as a NULL open. feed() takes one fMP4 sample
 * (one raw_data_block) per call, in decode order. Decoded PCM is
 * not presented in this step (G5); it is accounted: frame count,
 * samples per channel, and a rolling FNV-1a digest over the PCM,
 * defined identically in the host harness (tools/aacdigest.c) so
 * the guest result can be cross-checked three ways (guest vs host
 * glue exact; host PCM vs ffmpeg statistical).
 *
 * Digest definition: FNV-1a 64 (offset 1469598103934665603, prime
 * 1099511628211), rolling over the whole stream in decode order.
 * Per decoded frame: first mix the channel count as u32 little
 * endian (4 bytes), then the frame's interleaved s16 PCM —
 * 1024 * channels samples, 2 bytes little endian each, in
 * interleaved order.
 *
 * The same .c compiles into the kernel and the host test harness. */
#ifndef AACDEC_GLUE_H
#define AACDEC_GLUE_H

#include "types.h"

typedef struct aacdec_glue aacdec_glue_t;

/* esds/esds_len: the track's config (esds box body). Returns NULL
 * when the decoder rejects the configuration (non-LC AOT, >2
 * channels, bad ASC, ...). */
aacdec_glue_t *aacdec_glue_open_esds(const u8 *esds, u32 esds_len);

/* Feed one sample (one raw_data_block). Returns 0 on success or
 * the decoder's negative error code; after an error the instance
 * is dead and later feeds fail with -4. */
int aacdec_glue_feed(aacdec_glue_t *g, const u8 *data, u32 len);

/* G5: presentation. The PCM callback (if set) runs after every
 * successfully decoded frame with the frame's interleaved s16 PCM
 * (valid only for the duration of the call). */
typedef void (*aacdec_pcm_cb)(void *ctx, const short *pcm,
                              u32 samples_per_ch, u32 channels,
                              u32 sample_rate);
void aacdec_glue_set_pcm_cb(aacdec_glue_t *g, aacdec_pcm_cb cb, void *ctx);

void aacdec_glue_stats(const aacdec_glue_t *g, u32 *frames,
                       u64 *samples_per_ch, u64 *digest,
                       u32 *sample_rate, u32 *channels, u32 *errors);
void aacdec_glue_close(aacdec_glue_t *g);

#endif /* AACDEC_GLUE_H */
