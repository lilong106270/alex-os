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
#endif
