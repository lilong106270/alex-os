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
#endif
