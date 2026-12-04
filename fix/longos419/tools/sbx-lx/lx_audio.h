/* lx_audio.h -- LX renderer audio proxy adapter (audio-pcm step).
 * Implements the audio_stream_* / audio_set_volume / audio_name APIs
 * (src/audio.h) that browser_rend.c calls, as protocol calls to the
 * host (SBX_AUD_CMD / SBX_AUD_DATA / SBX_AUD_STATE). The host owns the
 * real DAC (audio.c facade over HDA/AC97); this file only translates
 * between the renderer's singleton stream API and the socketpair
 * protocol. Design: ~/workspace/.scratch-o61/audio-pcm/design.md. */
#ifndef SBX_LX_AUDIO_H
#define SBX_LX_AUDIO_H
#include "types.h"

/* SBX_AUD_STATE (H->R) handler: cache the begin result / played
 * position / active+dead flags. Called from main_full.c's dispatch
 * and from lx_audio's nested begin-wait reader. */
void lx_audio_on_state(const u8 *payload, u32 plen);

#endif /* SBX_LX_AUDIO_H */
