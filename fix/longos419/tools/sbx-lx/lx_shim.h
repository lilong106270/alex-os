/* lx_shim.h -- LX-renderer side helpers (Stage 4).
 * Implemented in lx_shim.c; used by main_full.c and by the SBX_LX
 * branch of sbx_encode_content (browser_rend.c). */
#ifndef SBX_LX_SHIM_H
#define SBX_LX_SHIM_H
#include "types.h"

/* Pixel memfds (800x400 u32, MAP_SHARED), registered by main.c after
 * mmap. next_buffer() toggles A/B and makes it the console target;
 * which() returns the index just selected (0/1, sent in PRESENT). */
void lx_console_set_buffers(u32 *a, u32 *b);
void lx_console_next_buffer(void);
u32 lx_console_which(void);
/* Fill the current buffer with a colour (frame start: clears stale
 * pixels and the 2px edge columns outside the page-bg rect). */
void lx_console_clear(u32 color);
/* Pixel at memfd coords (0 if out of range); simple content checksum
 * for the serial acceptance log. */
u32 lx_console_px_at(u32 mx, u32 my);
u32 lx_console_checksum(void);
/* Pixels differing from memfd(0,0) (the page background). */
u32 lx_console_nonbg_count(void);

#endif /* SBX_LX_SHIM_H */
