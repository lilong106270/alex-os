#ifndef WAV_H
#define WAV_H
#include "types.h"
/* o194: minimal WAV/PCM parser + canonical expansion.
 * Canonical output is 16-bit stereo at the file's native rate:
 * 8-bit unsigned samples -> 16-bit signed, mono -> duplicated to
 * both channels. No resampling: the audio backends only accept
 * 48 kHz (o191 §6), so a non-48k file still decodes exactly and
 * plays on the nominal clock, but the DAC is not fed (rate_ok=false
 * in the browser layer). Only PCM (format 1) is accepted; ADPCM /
 * mu-law / anything else is refused with a negative error code. */
typedef struct {
    u32 rate; u16 ch; u16 bits;
    u32 data_off; u32 data_len;   /* PCM bytes in the source file */
    u32 total_frames;             /* samples per channel */
} wav_info_t;
/* 0 = ok; <0: -1 not RIFF/WAVE, -2 truncated, -3 no fmt chunk,
   -4 non-PCM format, -5 bad channel count, -6 bad bits/sample,
   -7 bad sample rate, -8 no data chunk, -9 data misaligned. */
int wav_parse(const u8 *d, u32 n, wav_info_t *info);
/* Expand to canonical s16 stereo; returns bytes written (frames*4),
   or 0 when the output does not fit in cap. */
u32 wav_expand(const u8 *d, const wav_info_t *info, u8 *out, u32 cap);
u32 wav_fnv1a(const u8 *p, u32 n);
#endif
