#ifndef LONGOS_USB_INPUT_H
#define LONGOS_USB_INPUT_H
#include "types.h"
typedef enum { INPUT_KEY=1, INPUT_MOUSE=2 } input_type_t;
typedef struct {
    input_type_t type;
    u8 modifiers;
    u8 keycodes[6];
    u8 buttons;
    int dx, dy, wheel;
} input_event_t;
void input_init(void);
void input_keyboard(const u8 *report, u32 len);
void input_mouse(const u8 *report, u32 len);
u32 input_pending(void);
bool input_pop(input_event_t *e);
#endif
