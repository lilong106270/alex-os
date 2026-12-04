/* av1dec — AV1 decode glue between the MSE layer (jsdom.c) and the
 * vendored dav1d (src/dav1d). Streaming G2.
 *
 * One instance per SourceBuffer video track. Open parses the track's
 * av1C (AV1CodecConfigurationRecord) and queues its config OBUs;
 * feed() takes one fMP4 sample (an OBU sequence with size fields, as
 * stored in the file) per call, in decode order, and drains every
 * picture dav1d produces. Pictures are not presented in this step
 * (G5); they are accounted: frame count + a rolling FNV-1a digest
 * over the Y plane, defined identically in the host harness so the
 * guest result can be cross-checked against ffmpeg.
 *
 * The same .c compiles into the kernel and the host test harness. */
#ifndef AV1DEC_H
#define AV1DEC_H

#include "types.h"

typedef struct av1dec av1dec_t;

/* av1c/av1c_len: the track's config record body (fmp4_track_t.config).
 * Returns NULL on bad input or decoder init failure. */
av1dec_t *av1dec_open(const u8 *av1c, u32 av1c_len);

/* Feed one sample. Returns 0 on success, a negative dav1d error
 * (DAV1D_ERR) on failure; after an error the instance is dead. */
int av1dec_feed(av1dec_t *d, const u8 *data, u32 len);

/* G5: presentation. feed_pts stamps the sample's container pts
 * (track timescale units) into the Dav1dData props; dav1d carries
 * the props to the output picture, so drained pictures come back
 * with their own pts even under decode reordering. The frame
 * callback (if set) runs for every drained picture, in display
 * order, before the picture is released; the plane pointers are
 * valid only for the duration of the call. layout uses the
 * Dav1dPixelLayout numbering (0=I400, 1=I420, 2=I422, 3=I444);
 * matrix the Dav1dMatrixCoefficients numbering (1=BT709, 6=BT601,
 * 2=unknown). pts is INT64_MIN when the picture carries none. */
typedef struct {
    const u8 *plane[3];
    int stride[3];         /* bytes per row; negative = flipped
                              (unsupported by the presentation path) */
    u32 w, h;
    int bpc;
    int layout;
    int matrix;
    int full_range;
    long long pts;
} av1dec_frame_t;
typedef void (*av1dec_frame_cb)(void *ctx, const av1dec_frame_t *f);
void av1dec_set_frame_cb(av1dec_t *d, av1dec_frame_cb cb, void *ctx);
int av1dec_feed_pts(av1dec_t *d, const u8 *data, u32 len, long long pts);

/* Signal end of stream and drain the remaining frames. */
int av1dec_flush(av1dec_t *d);

void av1dec_stats(const av1dec_t *d, u32 *frames, u64 *digest, u32 *w, u32 *h);
void av1dec_close(av1dec_t *d);

#endif /* AV1DEC_H */
