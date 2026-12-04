/* usb_printer.h — O36-7 backend 4: USB printer class (class 7).
 * QEMU has no printer device model, so this backend is framework-only
 * until real hardware is attached: attach scans the configuration
 * descriptor for a class-7 interface and wires its bulk endpoints.
 * Printing itself reuses the PCL generator (print.c). */
#ifndef LONGOS_USB_PRINTER_H
#define LONGOS_USB_PRINTER_H
#include "types.h"
#include "usb_enum.h"

bool usb_printer_attach(usb_enum_device_t *d);
bool usb_printer_ready(void);
/* Send len bytes over bulk OUT; returns bytes actually sent. */
u32 usb_printer_send(const u8 *data, u32 len);

#endif
