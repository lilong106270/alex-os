#ifndef LONGOS_SHELL_H
#define LONGOS_SHELL_H
#include "types.h"
void shell_init(void); void shell_key(u8 code,u8 mods); void shell_poll(void);
/* GUI hooks: the window manager launches / focuses the ring-3 shell. */
bool shell_start_user_shell(void);
bool shell_user_shell_running(void);
#endif
