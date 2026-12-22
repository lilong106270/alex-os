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
/* s124: PCM stream backend for the audio facade. begin: 0 ok,
 * -1 format mismatch with the device, -2 no device. write submits
 * via isoc OUT and returns bytes accepted; played = bytes the
 * device has completed in the current stream. */
int usb_audio_stream_begin(u32 rate, u32 ch, u32 bits);
int usb_audio_stream_write(const u8 *data, u32 len);
u32 usb_audio_stream_played(void);
void usb_audio_stream_stop(void);
bool usb_audio_stream_active(void);
#endif
