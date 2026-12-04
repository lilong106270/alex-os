/* audio.c - backend dispatch (HDA first, AC97 fallback). */
#include "audio.h"
#include "hda.h"
#include "ac97.h"
#include "serial.h"

static int backend;            /* 0 none, 1 hda, 2 ac97 */
static int shadow_vol = 100;

bool audio_init(void) {
    if (hda_init()) backend = 1;
    else if (ac97_init()) backend = 2;
    if (backend) {
        serial_text("[AUDIO] backend ");
        serial_text(backend == 1 ? "hda\r\n" : "ac97\r\n");
    }
    return backend != 0;
}

bool audio_present(void) { return backend != 0; }

const char *audio_name(void) {
    return backend == 1 ? "Intel HD Audio" : backend == 2 ? "AC97 Audio" : "";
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
    else serial_text("[AUDIO] beep: no device\r\n");
}

