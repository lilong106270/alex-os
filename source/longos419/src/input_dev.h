#ifndef LONGOS_INPUT_DEV_H
#define LONGOS_INPUT_DEV_H
#include "types.h"
#include "keycode.h"
typedef enum {INPUT_DEV_KEYBOARD=1,INPUT_DEV_MOUSE=2} input_dev_type_t;
typedef struct {input_dev_type_t type;key_event_t key;u8 buttons;int dx,dy,wheel;} longos_input_event_t;
void input_dev_init(void);
bool input_dev_keyboard_pop(longos_input_event_t*);
bool input_dev_mouse_pop(longos_input_event_t*);
void input_dev_shell_poll(void);
u32 input_dev_keyboard_pending(void);
u32 input_dev_mouse_pending(void);
#endif
