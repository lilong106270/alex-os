#ifndef AC97_H
#define AC97_H
#include "types.h"
/* O36: AC97 audio (Intel ICH family, QEMU 82801AA 8086:2415):
   NAMBAR mixer + NABMBAR bus-master PCM output over I/O ports.
   Backend for audio.c when no HDA controller is present. */
bool ac97_init(void);
bool ac97_present(void);
void ac97_set_volume(int pct);
int  ac97_volume(void);
void ac97_beep(u32 freq_hz, u32 ms);
/* o194: PCM stream (48 kHz / 16-bit / stereo only, like the beep
   path). begin() validates the format; write() copies one chunk
   into pcm_buf, programs the BDL and RUNs PCM-out (non-blocking);
   played() estimates consumed bytes from CIV+PICB (diagnostic);
   stop() clears RUN. */
int  ac97_stream_begin(u32 rate, u32 ch, u32 bits);
int  ac97_stream_write(const u8 *data, u32 len);
u32  ac97_stream_played(void);
void ac97_stream_stop(void);
bool ac97_stream_active(void);
#endif
