#ifndef FMP4_H
#define FMP4_H
#include "types.h"
/* fMP4 (ISO BMFF fragmented MP4) parser - streaming G1.
 * Freestanding like wav.c: only types.h, no libc. The same file
 * compiles into the kernel (browser media pump / future MSE layer),
 * the host reference tool (tools/fmp4dump.c) and guest probes.
 *
 * Model: the caller owns the byte buffers. The parser never copies
 * sample data - samples are reported as (absolute offset, size)
 * spans into the caller's buffer, and config records (avcC/hvcC/
 * av1C/esds) as pointer+length into the init buffer. All bounds
 * are checked; any truncation or illegal box size fails loudly
 * with a negative error code instead of reading out of bounds.
 *
 * Two feed shapes are supported:
 *  - single file (Bilibili SegmentBase .m4s): fmp4_parse_init over
 *    the whole buffer (init_len says where the init segment ends),
 *    then fmp4_parse_segment repeatedly from there.
 *  - split feed (MSE appendBuffer style): init bytes alone into
 *    fmp4_parse_init, each media segment into fmp4_parse_segment.
 * `base` is always the absolute file offset of d[0].
 *
 * Error codes: -1 bad structure (init without ftyp/moov),
 * -2 truncated / sample range outside the buffer, -3 required box
 * missing, -4 unsupported box version, -5 track/sample/ref count
 * over the cap, -6 illegal box size, -7 moof without any trun. */

#define FMP4_MAX_TRACKS  4
#define FMP4_MAX_TRAFS   4
#define FMP4_MAX_SAMPLES 2048   /* per fmp4_parse_segment call */
#define FMP4_MAX_SIDX_REFS 64

enum {
    FMP4_CODEC_UNKNOWN = 0,
    FMP4_CODEC_AVC1,    /* avc1/avc2 */
    FMP4_CODEC_HEVC,    /* hvc1/hev1 */
    FMP4_CODEC_AV1,     /* av01 */
    FMP4_CODEC_MP4A,    /* mp4a */
    FMP4_CODEC_OPUS,    /* Opus */
    FMP4_CODEC_OTHER
};
enum { FMP4_KIND_OTHER = 0, FMP4_KIND_VIDEO = 1, FMP4_KIND_AUDIO = 2 };

typedef struct {
    u32 track_id;
    u8  kind;                    /* FMP4_KIND_* from hdlr */
    u32 timescale;               /* mdhd */
    u64 duration;                /* mdhd, in timescale units */
    u32 codec;                   /* FMP4_CODEC_* */
    char codec_tag[5];           /* raw stsd fourcc, NUL-terminated */
    u32 width, height;           /* video sample entry */
    u32 channels, sample_rate;   /* audio sample entry */
    const u8 *config;            /* avcC/hvcC/av1C/esds body, into init buf */
    u32 config_len;
    char config_tag[5];          /* which config box it was */
    u32 trex_duration, trex_size, trex_flags;  /* mvex/trex defaults */
} fmp4_track_t;

typedef struct {
    u32 major_brand;
    u32 movie_timescale;         /* mvhd */
    u64 movie_duration;
    u32 n_tracks;
    fmp4_track_t tracks[FMP4_MAX_TRACKS];
    u64 init_len;                /* bytes from buffer start to moov end */
} fmp4_init_t;

/* 0 ok, <0 error (see header). Buffer may be exactly the init
 * segment or a whole file; parsing stops at the end of moov. */
int fmp4_parse_init(const u8 *d, u32 n, fmp4_init_t *out);

typedef struct {
    u32 size;                    /* referenced_size (31-bit field) */
    u32 duration;                /* subsegment duration, sidx timescale */
    u32 sap;                     /* raw SAP word */
    u8  ref_type;                /* 0 = media, 1 = sidx */
} fmp4_sidx_ref_t;

typedef struct {
    u32 reference_id;
    u32 timescale;
    u64 earliest_pts;
    u32 first_offset;            /* from sidx end to first ref start */
    u32 n_refs;
    fmp4_sidx_ref_t refs[FMP4_MAX_SIDX_REFS];
} fmp4_sidx_t;

/* Parse a standalone sidx box at d[0]. Returns bytes consumed (>0)
 * or <0 error. */
int fmp4_parse_sidx(const u8 *d, u32 n, fmp4_sidx_t *out);

typedef struct {
    u8  track_idx;               /* index into init tracks, 0xFF unknown */
    u64 offset;                  /* absolute file offset of sample data */
    u32 size;
    u32 duration;                /* track timescale units */
    u32 flags;                   /* resolved sample flags */
    int cto;                     /* composition (presentation) offset */
    u64 dts;                     /* tfdt + accumulated durations */
    u64 pts;                     /* dts + cto */
    u8  is_sync;                 /* !sample_is_non_sync_sample */
} fmp4_sample_t;

typedef struct {
    u32 sequence_number;         /* mfhd */
    u8  has_sidx;
    fmp4_sidx_t sidx;            /* valid when has_sidx (same chunk) */
    u64 mdat_off;                /* absolute offset of mdat payload */
    u64 mdat_len;                /* mdat payload bytes (0 = no mdat seen) */
    u32 n_samples;
    fmp4_sample_t samples[FMP4_MAX_SAMPLES];
} fmp4_seg_t;

/* Parse one chunk starting at a top-level box boundary: an optional
 * sidx, one moof (+ its trafs) and the following mdat. Returns the
 * number of bytes consumed (>0) so the caller can advance through a
 * single file, 0 when the chunk starts with mfra (trailing index,
 * no more segments), or <0 on error. Sample byte ranges are validated
 * against the buffer; a segment whose mdat is not in the buffer
 * fails with -2. */
int fmp4_parse_segment(const fmp4_init_t *init, const u8 *d, u32 n,
                       u64 base, fmp4_seg_t *seg);
#endif
