#ifndef DESKTOP_H
#define DESKTOP_H
#include "types.h"
/* Graphical session layer for Alex OS: top bar with live status, a
   window manager (z-order, focus, drag, minimize, close) for the
   overlay apps, desktop icons and a taskbar, drawn over the legacy
   kernel-shell and user-tty surfaces. wm_poll() runs in the shell
   thread and consumes PS/2 mouse button edges. */
void desktop_draw(void);
void desktop_tick(void);
void wm_poll(void);
void wm_redraw(void);
bool wm_capture_key(u8 code, u8 mods);
void wm_open_app(int app);   /* 0=Files 1=System 2=Help 3=Browser 4=Store 5=Editor 6=Settings 7=Terminal */
void editor_set_path(const char *p);
/* User-process windows: owned by a tid, drawn by the process itself
   through the gui_* syscalls; the WM provides frame, drag, z-order
   and click/expose events. Handles are window slot indices. */
int wm_gui_open(int tid, const char* title, int x, int y, int w, int h);
int wm_gui_canvas_set(int handle, int w, int h);
u32* wm_gui_canvas(int handle, int* w, int* h);
void wm_gui_canvas_show(int handle);
bool wm_gui_owned(int tid, int handle);
int wm_active_user_owner(void);   /* P6b step 4: owner tid of the active user window, or -1 */
bool wm_gui_geom(int handle, int* x, int* y, int* w, int* h, bool* vis);
int wm_gui_event(int handle, unsigned int* type, unsigned int* x, unsigned int* y);
void wm_gui_close(int tid, int handle);
void wm_gui_close_owner(int tid);
#endif
