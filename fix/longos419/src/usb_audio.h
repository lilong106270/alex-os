#ifndef LONGOS_USB_AUDIO_H
#define LONGOS_USB_AUDIO_H
#include "types.h"
#include "usb_enum.h"
/* s110 P7: USB Audio Class 1.0 playback (clean-room from the UAC1
 * spec): AudioControl + AudioStreaming altsetting with an
 * isochronous OUT endpoint, format type I PCM. Guest-verified on
 * QEMU usb-audio. Capture (isoc IN) recognised, not claimed. */
typedef struct {
    bool found;
    u8 ctrl_iface, stream_iface, alt;
    u8 out_addr; u16 out_mps; u8 interval;
    u8 channels, subframe, bits;
    u32 rate;            /* first discrete rate, 0 = continuous */
} usb_audio_info_t;
bool usb_audio_scan_config(const u8 *p, u32 n, usb_audio_info_t *out);
bool usb_audio_attach(usb_enum_device_t *d);
bool usb_audio_present(void);
u32 usb_audio_tone(u32 freq_hz, u32 ms);  /* returns isoc completions */
#endif
