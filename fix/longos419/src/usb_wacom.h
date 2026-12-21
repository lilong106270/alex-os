/* usb_wacom.h — s119 P7: Wacom tablet (VID 056a, QEMU
 * usb-wacom-tablet PenPartner 056a:0010) claim + interrupt-IN
 * report path. Pure report parser host-testable; real Wacom
 * hardware unverified, stated. */
#ifndef LONGOS_USB_WACOM_H
#define LONGOS_USB_WACOM_H
#include "types.h"
#include "usb_enum.h"

#define WACOM_VID 0x056a
/* Graphire/PenPartner report (8B): [0] flags (0x80 in-range,
 * 0x40 tip-side/eraser select, low bits buttons), X big-endian
 * [1..2], Y big-endian [3..4], pressure [5] high 7 bits.
 * Parser only extracts; guest prints raw bytes of first report
 * so the rig evidence shows the model's actual format. */
static inline bool usb_wacom_parse_report(const u8 *p, u32 n, u16 *x,
                                          u16 *y, u16 *pressure,
                                          u8 *flags) {
    if (!p || n < 6 || !x || !y || !pressure || !flags) return false;
    *flags = p[0];
    *x = (u16)(((u16)p[1] << 8) | p[2]);
    *y = (u16)(((u16)p[3] << 8) | p[4]);
    *pressure = (u16)((p[5] & 0x7fu) << 1);
    return true;
}
bool usb_wacom_attach(usb_enum_device_t *d);
bool usb_wacom_poll(void);
#endif
