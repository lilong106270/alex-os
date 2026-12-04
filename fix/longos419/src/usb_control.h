#ifndef LONGOS_USB_CONTROL_H
#define LONGOS_USB_CONTROL_H
#include "types.h"
typedef struct {u8 bmRequestType,bRequest,wValueLo,wValueHi,wIndexLo,wIndexHi,wLengthLo,wLengthHi;} usb_setup_t;
void usb_setup_get_device(usb_setup_t*,u16,u16);
void usb_setup_get_config(usb_setup_t*,u16,u16);
void usb_setup_set_config(usb_setup_t*,u8);
void usb_setup_set_protocol(usb_setup_t*,u8,u8);
#endif
