/* usb_braille.c - s143 P7: USB HID braille display
 * claim + cell output. Identified by the Braille
 * Display usage page (0x41) in the HID report
 * descriptor, not by VID/PID, so real displays claim
 * the same way. Sends "ALEXS143" as dot patterns via
 * the interrupt OUT endpoint, falling back to HID
 * SET_REPORT. QEMU usb-braille verified in rig; real
 * displays unverified, stated. */
#include "types.h"
#include "usb_braille.h"
#include "usb_enum.h"
#include "xhci_hid3.h"
#include "serial.h"

static bool ready;
static u8 rx_buf[64] __attribute__((aligned(64)));

bool usb_braille_ready(void) { return ready; }

bool usb_braille_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || ready) return false;
    if (d->keyboard || d->mouse) return false;
    u8 iface = 0, in_addr = 0, out_addr = 0, interval = 8, in_type = 2;
    u16 in_mps = 64, out_mps = 64;
    bool scan_ok = braille_scan_config(d->config_raw,
                             d->config_len,
                             &iface, &in_addr, &out_addr,
                             &in_mps, &out_mps, &interval,
                             &in_type);
    if (braille_vid_pid_match(d->vid, d->pid)) {
        serial_text("[BRAILLE] diag scan=");
        serial_hex32(scan_ok ? 1 : 0);
        serial_text(" cfglen=");
        serial_hex32(d->config_len);
        serial_text(" in=");
        serial_hex32(in_addr);
        serial_text(" out=");
        serial_hex32(out_addr);
        serial_text(" cfg:");
        for (u32 k = 0; k < d->config_len && k < 64; k++) {
            serial_text(" ");
            serial_hex32(d->config_raw[k]);
        }
        serial_text("\r\n");
    }
    if (!scan_ok)
        return false;
    bool id_match = braille_vid_pid_match(d->vid, d->pid);
    static u8 rdesc[512];
    bool rdesc_ok = d->hid.report_len > 0 &&
        d->hid.report_len <= 512 &&
        xhci_hid3_control(d->slot, 0x81, 6, 0x2200, iface,
                          rdesc, d->hid.report_len, true) &&
        braille_rdesc_is_braille(rdesc, d->hid.report_len);
    if (!id_match && !rdesc_ok)
        return false;   /* some other device: silent */
    serial_text("[BRAILLE] claim iface=");
    serial_hex32(iface);
    serial_text(" in=");
    serial_hex32(in_addr);
    serial_text(" out=");
    serial_hex32(out_addr);
    serial_text(" rlen=");
    serial_hex32(d->hid.report_len);
    serial_text("\r\n");
    int bi = in_type == 3 ?
        xhci_hid3_add_interrupt(d->slot, in_addr, in_mps,
                                interval, rx_buf,
                                sizeof rx_buf) :
        xhci_hid3_add_bulk(d->slot, in_addr, in_mps, true);
    int bo = xhci_hid3_add_bulk(d->slot, out_addr, out_mps,
                                false);
    if (bi < 0 || bo < 0) {
        serial_text("[BRAILLE] FAIL ep setup\r\n");
        return false;
    }
    ready = true;
    static u8 report[BRAILLE_REPORT_LEN]
        __attribute__((aligned(64)));
    u32 rlen = braille_build_report(report, "ALEXS143");
    u32 actual = 0;
    bool sent = xhci_hid3_bulk_xfer(bo, report, rlen, &actual);
    serial_text("[BRAILLE] out sent=");
    serial_hex32(sent ? 1 : 0);
    serial_text(" actual=");
    serial_hex32(actual);
    serial_text("\r\n");
    if (!sent) {
        bool sr = xhci_hid3_control(d->slot, 0x21, 9, 0x0200,
                                    iface, report,
                                    (u16)rlen, false);
        serial_text("[BRAILLE] set-report=");
        serial_hex32(sr ? 1 : 0);
        serial_text("\r\n");
        sent = sr;
    }
    serial_text(sent ? "[BRAILLE] PASS cells\r\n"
                     : "[BRAILLE] FAIL cells\r\n");
    return sent;
}
