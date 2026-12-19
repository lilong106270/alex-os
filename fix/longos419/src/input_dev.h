#ifndef LONGOS_INPUT_DEV_H
#define LONGOS_INPUT_DEV_H
#include "types.h"
#include "keycode.h"
typedef enum {INPUT_DEV_KEYBOARD=1,INPUT_DEV_MOUSE=2} input_dev_type_t;
typedef struct {input_dev_type_t type;key_event_t key;u8 buttons;int dx,dy,wheel;} longos_input_event_t;
void input_dev_init(void);
bool input_dev_push_key(longos_keycode_t code,u8 modifiers);
/* N4: full press/release emit. Releases are new (the input layer was
   press-only): every existing shared-queue reader skips !pressed
   events, and the seat queue stays press-only; releases exist for
   the desktop's extended GUI event queue (gui_event_wait type 3). */
bool input_dev_push_key2(longos_keycode_t code,u8 modifiers,bool pressed);
bool input_dev_keyboard_pop(longos_input_event_t*);
bool input_dev_mouse_pop(longos_input_event_t*);
void input_dev_shell_poll(void);
/* N4: input pump for GUI event waits (native syscalls 84/43). The
   shell thread parks for the whole lifetime of a program launched
   through the kernel shell's synchronous run/lxrun wait, so a GUI
   program waiting for events pumps the input pipeline itself (the
   SEAT_POLL rule). Same as the shell loop's drains + shell_poll,
   minus shell_poll itself. */
void input_dev_gui_pump(void);
/* P6b step 4: per-tid seat key queue. Keys are fanned out here (in
   addition to the shared queue) only while a user window owned by tid
   is the active window; the compositor drains them via SEAT_POLL.
   Press-only: this kernel's input layer carries no release events. */
typedef struct { u16 code; u8 mods; u8 pressed; } seat_key_t;
void input_dev_seat_register(int tid);
int input_dev_seat_drain(int tid, seat_key_t* out, int maxn);
u32 input_dev_keyboard_pending(void);
u32 input_dev_keyboard_press_pending(void);
/* Keyboard focus: while a user shell owns the console, the kernel
   shell leaves key events in the queue for the process to read. */
void kbd_set_user_focus(bool on);
bool kbd_user_focus(void);
u32 input_dev_mouse_pending(void);
/* D2: IME commit bytes queued for tty readers (terminal composition). */
int input_dev_ime_inject_pop(void);      /* byte 0..255, -1 empty */
bool input_dev_ime_inject_pending(void);
void input_dev_ime_inject_push(const char *b, int n);   /* s93 click commit */
#endif
