#ifndef HDA_H
#define HDA_H
#include "types.h"
/* O28: Intel HD Audio (ICH9, QEMU ich9-intel-hda + hda-output):
   controller + codec bring-up over MMIO, verbs via the Immediate
   Command interface, one output stream fed from a static DMA buffer.
   Playback = PCM 48 kHz / 16-bit / stereo generated on the fly. */
bool hda_init(void);            /* PCI scan + controller/codec init */
bool hda_present(void);
/* AMP gain 0..100 (persists via cfg vol=); 0 also mutes. */
void hda_set_volume(int pct);
int  hda_volume(void);
/* Generate and play a sine tone (blocking, ~duration via tick count). */
void hda_beep(u32 freq_hz, u32 ms);
#endif
