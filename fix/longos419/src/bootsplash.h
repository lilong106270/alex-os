#ifndef BOOTSPLASH_H
#define BOOTSPLASH_H
#include "types.h"
/* s109 P7: Linux-style boot splash. Logo centred, progress bar
 * driven by real boot stages (kernel_main calls splash_stage at
 * each milestone), Esc toggles the boot-log view, desktop fades
 * in at the end. Serial log is untouched. The splash is an
 * overlay: splash_done() erases it back to the console bg before
 * the desktop first renders (overlay-close rule). */
void splash_init(u64 w, u64 h);
void splash_stage(u32 stage, const char *label); /* stage 0..SPLASH_STAGES */
void splash_poll_esc(void);                      /* PS/2 Esc toggle */
void splash_done(void);                          /* fade + erase overlay */
bool splash_log_view(void);
#define SPLASH_STAGES 10
/* pure mapping (host-testable): stage -> permille complete */
u32 splash_permille(u32 stage);
#endif
