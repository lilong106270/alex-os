#ifndef LONGOS_USB_HID_H
#define LONGOS_USB_HID_H
#include "types.h"
typedef struct {bool present,keyboard,mouse;u8 modifiers,buttons; u8 dx,dy,wheel;u8 keycodes[6];} hid_state_t;
void usb_hid_init(void);void usb_hid_keyboard_report(const u8*);void usb_hid_mouse_report(const u8*);const hid_state_t*usb_hid_state(void);
#endif
