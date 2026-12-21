#ifndef HDA_H
#define HDA_H
#include "types.h"
/* O28: Intel HD Audio (ICH9, QEMU ich9-intel-hda + hda-output):
   controller + codec bring-up over MMIO, verbs via the Immediate
   Command interface, one output stream fed from a static DMA buffer.
   Playback = PCM 48 kHz / 16-bit / stereo generated on the fly. */
bool hda_init(void);            /* PCI scan + controller/codec init */
/* s116: pin widget caps (param 0x0C) bit7=HDMI bit8=DisplayPort;
 * pure decode, host-tested. True HDMI codec unverified (no model). */
static inline int hda_pin_is_hdmi(u32 caps) { return (caps >> 7) & 1; }
static inline int hda_pin_is_dp(u32 caps) { return (caps >> 8) & 1; }
bool hda_present(void);
/* AMP gain 0..100 (persists via cfg vol=); 0 also mutes. */
void hda_set_volume(int pct);
int  hda_volume(void);
/* Generate and play a sine tone (blocking, ~duration via tick count). */
void hda_beep(u32 freq_hz, u32 ms);
/* o194: PCM stream (48 kHz / 16-bit / stereo only; the controller's
   converter format is fixed at 0x0011). begin() re-asserts the
   format/stream verbs and resets the descriptor; write() copies one
   chunk into the static DMA buffer, programs the 2-entry BDL and
   RUNs the stream (non-blocking); played() reads LPIB (diagnostic);
   stop() clears RUN. */
int  hda_stream_begin(u32 rate, u32 ch, u32 bits);
int  hda_stream_write(const u8 *data, u32 len);
u32  hda_stream_played(void);
void hda_stream_stop(void);
bool hda_stream_active(void);
#endif
