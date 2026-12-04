#ifndef AUDIO_H
#define AUDIO_H
#include "types.h"
/* O36: audio facade over the two output backends. HDA (O28) wins
   when present; AC97 (ICH) serves machines without an HDA
   controller. Call sites use audio_* only. */
bool audio_init(void);
bool audio_present(void);
const char *audio_name(void);          /* "Intel HD Audio" / "AC97 Audio" / "" */
void audio_set_volume(int pct);
int  audio_volume(void);
void audio_beep(u32 freq_hz, u32 ms);
/* o194: PCM stream. Canonical format is 16-bit stereo at the native
   rate; the backends accept only 48 kHz (no resampler in this build).
   begin() returns 0 ok, -1 unsupported format (checked before the
   backend, so a non-48k file reports rate-unsupported even with no
   device), -2 no device.
   write() submits one chunk (<= AUD_STREAM_CHUNK bytes) and starts
   the DAC; played() reports bytes the backend has consumed from the
   current chunk (diagnostic only -- the browser's nominal clock
   drives currentTime/ended, never the DAC position). stop() halts
   the stream. With no backend, begin() returns -2 and the rest are
   silent no-ops. */
#define AUD_STREAM_CHUNK (128u * 1024u)
int  audio_stream_begin(u32 rate, u32 ch, u32 bits);
int  audio_stream_write(const u8 *data, u32 len);
u32  audio_stream_played(void);
void audio_stream_stop(void);
bool audio_stream_active(void);
#endif
