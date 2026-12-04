#ifndef AACDEC_H
#define AACDEC_H
#include "types.h"
/* aacdec.c - self-developed AAC-LC (ISO/IEC 14496-3, audio object
 * type 2) decoder, streaming G3. Freestanding like fmp4.c: only
 * types.h, no libc, no libm (all transcendental helpers are local).
 * The same file compiles into the kernel (MSE audio path, later
 * milestone) and the host verification tool.
 *
 * Scope: AAC-LC only, 1 or 2 channels, frame length 1024/128.
 * Full chain: bitstream, Huffman spectral decoding (books 1-11 +
 * scalefactor book), ICS/window switching, inverse quantization,
 * PNS, MS/intensity joint stereo, pulse data, TNS, IMDCT with
 * sine/KBD windows (long, start, stop, eight-short), overlap-add,
 * 16-bit PCM out.
 *
 * Loudly rejected (negative return, never silently swallowed):
 * HE-AAC (AOT 5/29) and any non-LC object type, LTP/prediction,
 * SSR gain control, PCE/CCE/LFE elements, >2 channels, 960-sample
 * frames, reserved sampling indexes.
 *
 * Error codes: -1 unsupported configuration, -2 truncated /
 * bitstream overrun, -3 unsupported tool in stream, -4 invalid
 * bitstream (bad Huffman code, section/TNS overflow, ...). */

typedef struct {
    u32 frames;           /* raw blocks decoded ok */
    u32 errors;           /* raw blocks that failed loudly */
    u32 tns_frames;       /* blocks with TNS active in any channel */
    u32 noise_bands;      /* PNS bands synthesized */
    u32 intensity_bands;  /* intensity stereo bands applied */
    u32 ms_bands;         /* MS stereo bands applied */
    u32 escapes;          /* codebook-11 escape sequences decoded */
    u32 sbr_payloads;     /* SBR fill payloads skipped (HE-AAC sign) */
    u32 short_frames;     /* blocks with EIGHT_SHORT in any channel */
} aacdec_stats_t;

/* Per-channel frame parse + synthesis state. */
typedef struct {
    /* ics_info */
    int window_sequence;  /* 0 only-long, 1 long-start, 2 eight-short, 3 long-stop */
    int window_shape;
    int max_sfb;
    int num_windows;      /* 1 or 8 */
    int num_groups;       /* 1..8 */
    int group_len[8];
    int num_swb;
    int swb_off[64];      /* num_swb+1 entries, last = block length */
    int global_gain;
    /* section + scalefactor data, [group][sfb] */
    u8  sect_cb[8][64];
    short sf[8][64];
    /* pulse data */
    int pulse_present;
    int pulse_start_sfb;
    int pulse_n;                  /* 0..4 */
    int pulse_off[4];
    int pulse_amp[4];
    /* TNS, per window */
    int tns_present;
    struct {
        int n_filt;
        int coef_res;
        struct {
            int start_band, stop_band, order, direction, compress;
            short coef[31];
        } filt[3];
    } tns[8];
    /* synthesis */
    float spec[1024];
    float overlap[1024];
    int prev_shape;
    int present;          /* channel carried data in current block */
} aacdec_ch_t;

typedef struct {
    int sr_index;         /* 0..12, table index (12 = 7350 Hz) */
    int sample_rate;
    int channels;         /* 1 or 2 */
    int configured;       /* ASC/ADTS config accepted */
    aacdec_ch_t ch[2];
    /* CPE joint stereo of current block */
    int common_window;
    u8  ms_used[8][64];
    u32 rng;              /* PNS noise generator state */
    u32 bits_used;        /* bits consumed by last decoded block */
    /* shared scratch (decode is serial per instance) */
    int   quant[1024];
    float tbuf[2048];
    float outbuf[2][1024];
    aacdec_stats_t stats;
} aacdec_t;

/* Configure from an AudioSpecificConfig (the bytes carried in the
 * esds DecoderSpecificInfo). 0 ok, <0 error (see header). */
int aacdec_open_asc(aacdec_t *d, const u8 *asc, u32 len);
/* Configure from a whole esds box body (as reported by fmp4.c in
 * fmp4_track_t.config for mp4a tracks). */
int aacdec_open_esds(aacdec_t *d, const u8 *esds, u32 len);
/* Configure for an ADTS stream with the given sampling index
 * (0..12) and channel count (1..2). aacdec_decode_adts also
 * reconfigures on the fly when a header disagrees. */
int aacdec_init_adts(aacdec_t *d, int sample_rate_index,
                     int channels);
/* Decode one raw_data_block (one MP4 sample). Writes 1024 samples
 * per channel, interleaved s16, into pcm (caller provides
 * 1024 * channels shorts). Returns 1024 or <0. */
int aacdec_decode(aacdec_t *d, const u8 *frame, u32 len, short *pcm);
/* Decode one ADTS frame from buf; *consumed receives the ADTS
 * frame length so the caller can step to the next frame. Returns
 * total samples per channel (1024 per raw block inside) or <0. */
int aacdec_decode_adts(aacdec_t *d, const u8 *buf, u32 len,
                       short *pcm, u32 *consumed);
#endif
