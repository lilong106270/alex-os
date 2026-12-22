/* audio.c - backend dispatch (HDA first, AC97 fallback). */
#include "audio.h"
#include "hda.h"
#include "ac97.h"
#include "usb_audio.h"
#include "serial.h"

static int backend;            /* 0 none, 1 hda, 2 ac97, 3 usb (s124) */
static int shadow_vol = 100;

bool audio_init(void) {
    if (hda_init()) backend = 1;
    else if (ac97_init()) backend = 2;
    else if (usb_audio_present()) backend = 3;
    if (backend) {
        serial_text("[AUDIO] backend ");
        serial_text(backend == 1 ? "hda\r\n" : backend == 2 ? "ac97\r\n" : "usb\r\n");
    }
    return backend != 0;
}

bool audio_present(void) { return backend != 0; }

const char *audio_name(void) {
    return backend == 1 ? "Intel HD Audio" : backend == 2 ? "AC97 Audio" :
           backend == 3 ? "USB Audio" : "";
}

void audio_set_volume(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    shadow_vol = pct;
    if (backend == 1) hda_set_volume(pct);
    else if (backend == 2) ac97_set_volume(pct);
}

int audio_volume(void) {
    if (backend == 1) return hda_volume();
    if (backend == 2) return ac97_volume();
    return shadow_vol;
}

void audio_beep(u32 freq_hz, u32 ms) {
    if (backend == 1) hda_beep(freq_hz, ms);
    else if (backend == 2) ac97_beep(freq_hz, ms);
    else if (backend == 3) usb_audio_tone(freq_hz, ms);
    else serial_text("[AUDIO] beep: no device\r\n");
}

/* o194: PCM stream dispatch. stream_backend is fixed by begin() and
   only changes on the next begin() (a beep in between stops the
   stream first, see hda_beep/ac97_beep). */
static int stream_backend;   /* 0 none, 1 hda, 2 ac97, 3 usb */

int audio_stream_begin(u32 rate, u32 ch, u32 bits) {
    /* o194: validate the format first so a non-48k file reports
       rate-unsupported even when no backend is present (testable in
       QEMU); -2 means "no device at all". */
    if (rate != 48000 || ch != 2 || bits != 16) return -1;
    if (backend == 1) {
        int rc = hda_stream_begin(rate, ch, bits);
        stream_backend = (rc == 0) ? 1 : 0;
        return rc;
    }
    if (backend == 2) {
        int rc = ac97_stream_begin(rate, ch, bits);
        stream_backend = (rc == 0) ? 2 : 0;
        return rc;
    }
    if (backend == 3) {
        int rc = usb_audio_stream_begin(rate, ch, bits);
        stream_backend = (rc == 0) ? 3 : 0;
        return rc;
    }
    stream_backend = 0;
    return -2;
}

int audio_stream_write(const u8 *data, u32 len) {
    if (stream_backend == 1) return hda_stream_write(data, len);
    if (stream_backend == 2) return ac97_stream_write(data, len);
    if (stream_backend == 3) return usb_audio_stream_write(data, len);
    return -1;
}

u32 audio_stream_played(void) {
    if (stream_backend == 1) return hda_stream_played();
    if (stream_backend == 2) return ac97_stream_played();
    if (stream_backend == 3) return usb_audio_stream_played();
    return 0;
}

void audio_stream_stop(void) {
    if (stream_backend == 1) hda_stream_stop();
    else if (stream_backend == 2) ac97_stream_stop();
    else if (stream_backend == 3) usb_audio_stream_stop();
    /* audio-pcm: do NOT clear stream_backend here. The pump stops the
       hardware stream between chunks (and on pause) and then submits
       the next chunk with audio_stream_write, which needs the backend
       still selected; begin() alone sets it. Clearing it made every
       second submit fail (o220 run2 boot1: [AUD] dac write-fail right
       after resume, then dac_dead + nominal race to ended). The
       backend selection is fixed by begin() per the comment above. */
}

bool audio_stream_active(void) {
    if (stream_backend == 1) return hda_stream_active();
    if (stream_backend == 2) return ac97_stream_active();
    if (stream_backend == 3) return usb_audio_stream_active();
    return false;
}
