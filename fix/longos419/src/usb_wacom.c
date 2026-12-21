/* usb_wacom.c — s119 P7: Wacom tablet claim. Interrupt-IN ep
 * configured and armed; first report (if the host injects pen
 * motion) is printed raw + parsed. Claim/configure is the PASS
 * criterion; report receipt is recorded, not assumed. */
#include "usb_wacom.h"
#include "xhci_hid3.h"
#include "serial.h"

static u8 wacom_buf[64] __attribute__((aligned(64)));
static int wacom_idx = -1;

bool usb_wacom_attach(usb_enum_device_t *d) {
    if (!d || d->vid != WACOM_VID) return false;
    if (!d->endpoint.address || !(d->endpoint.address & 0x80)) {
        serial_text("[WACOM] no intr IN ep\r\n");
        return true;
    }
    u16 mps = d->endpoint.max_packet ? d->endpoint.max_packet : 8;
    if (mps > sizeof wacom_buf) mps = sizeof wacom_buf;
    wacom_idx = xhci_hid3_add_interrupt(d->slot, d->endpoint.address,
                                        mps, d->endpoint.interval,
                                        wacom_buf, mps);
    if (wacom_idx < 0) {
        serial_text("[WACOM] configure FAIL\r\n");
        return true;
    }
    bool armed = xhci_hid3_intr_arm(wacom_idx);
    serial_text("[WACOM] claim vid="); serial_hex32(d->vid);
    serial_text(" pid="); serial_hex32(d->pid);
    serial_text(" ep="); serial_hex32(d->endpoint.address);
    serial_text(" armed="); serial_hex32(armed ? 1 : 0);
    serial_text("\r\n");
    if (armed) serial_text("[WACOM] PASS configured\r\n");
    return true;
}

/* Polled from the HID event path owner if desired; also callable
 * opportunistically. Prints and re-arms on each report. */
bool usb_wacom_poll(void) {
    if (wacom_idx < 0) return false;
    u32 resid = 0;
    int cc = xhci_hid3_intr_status(wacom_idx, &resid);
    if (cc < 0) return false;
    u16 x = 0, y = 0, pr = 0;
    u8 flags = 0;
    usb_wacom_parse_report(wacom_buf, sizeof wacom_buf, &x, &y, &pr,
                           &flags);
    serial_text("[WACOM] rpt flags="); serial_hex32(flags);
    serial_text(" x="); serial_hex32(x);
    serial_text(" y="); serial_hex32(y);
    serial_text(" raw=");
    for (u32 i = 0; i < 8; i++) serial_hex32(wacom_buf[i]);
    serial_text("\r\n");
    xhci_hid3_intr_arm(wacom_idx);
    return true;
}
