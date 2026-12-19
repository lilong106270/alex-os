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
int desktop_browser_topmost(void);  /* GPU accel (B): browser is topmost (active + open + not minimized) */
void desktop_render_toasts(void);   /* GPU accel (B): redraw notification toasts over fresh content */
bool wm_capture_key(u8 code, u8 mods);
bool wm_ime_term_active(void);   /* D2: terminal owns keyboard, IME gate may intercept */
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
/* N4 (developer platform v1): extended GUI surface.
   wm_gui_event_pop: non-blocking pop for gui_event_wait (84). Also
   returns the legacy click/expose slots; returns the event type,
   0 when empty, -1 on a bad handle. The first call on a window opts
   it into extended events (ev_ext): content presses then arrive as
   type-4 queue events instead of the legacy click slot, the title
   close box queues a type-5 close-request instead of closing, and
   keys are offered to the window (wm_gui_offer_key). */
int wm_gui_event_pop(int handle, unsigned int* type, unsigned int* x, unsigned int* y, unsigned int* key);
/* Offer a key event to the active user window. Returns true when the
   window took it (extended events on, no desktop modal capturing);
   the caller must then NOT feed the shared keyboard queue. */
bool wm_gui_offer_key(unsigned int code, unsigned char mods, bool pressed);
/* Copy a user pixel rectangle into the window's canvas (clipped to
   the canvas; src rows are src_stride pixels wide). 0 ok, -1 no
   canvas/bad handle. */
int wm_gui_canvas_write(int handle, int dx, int dy, int w, int h, const unsigned int* src, int src_stride);
/* TrueType text (UTF-8, size in px, CJK included) drawn into the
   window content area with the fontm faces. 0 ok (also when the
   window is minimized: the draw is dropped), -1 on a bad handle. */
int wm_gui_text2(int handle, int x, int y, int size, unsigned int color, const char* utf8);
int wm_gui_text2_fam(int handle, int x, int y, int size, u32 color, const char* utf8, int fam);
void wm_gui_close(int tid, int handle);
void wm_gui_close_owner(int tid);
/* N8: close an app by registry name (ush `gui close <app>`).
 * 1 = closed/close-requested, 0 = known but nothing open,
 * -1 = unknown name; `out` gets a one-line human result. */
int wm_close_app_by_name(const char *name, char *out, u32 cap);
#endif
