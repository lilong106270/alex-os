/* usb_printer.c — O36-7 backend 4: USB printer class (USB class 7).
 * Attach pattern mirrors usb_msc.c: walk the raw configuration
 * descriptor for a class-7/subclass-1 interface (protocol 1 = OUT-only,
 * 2 = bidirectional) and set up its bulk endpoints through the xhci
 * bulk path. No control-transfer device-ID query yet: the class
 * GET_DEVICE_ID request needs a control endpoint helper that the
 * current stack does not expose for enumerated devices.
 *
 * s121: attach also issues GET_DEVICE_ID (IEEE1284 string parsed
 * for MFG/MDL) and GET_PORT_STATUS via xhci_hid3_control.
 * Honest boundary: QEMU ships no USB printer model (verified
 * -device help, 2026-12-22), so attach/send have never run against
 * real silicon in this tree; encodings/parse are host-tested and
 * the shell reports "no USB printer" until one enumerates.
 */
#include "types.h"
#include "usb_printer.h"
#include "usb_enum.h"
#include "xhci_hid3.h"
#include "serial.h"

static struct {
    bool ready;
    int out_idx;
    int in_idx;
    u8 out_addr;
    u16 out_mps;
} prn;

static bool scan_config(usb_enum_device_t *d, u8 *iface, u8 *out_addr, u16 *out_mps, u8 *in_addr, u16 *in_mps) {
    const u8 *p = d->config_raw;
    u32 n = d->config_len;
    bool in_prn = false;
    bool have_out = false, have_in = false;
    for (u32 pos = 0; pos + 2 <= n;) {
        u8 l = p[pos], t = p[pos + 1];
        if (l < 2 || pos + l > n) break;
        if (t == 4 && l >= 9) {
            if (p[pos + 5] == 0x07 && p[pos + 6] == 0x01 &&
                (p[pos + 7] == 0x01 || p[pos + 7] == 0x02)) {
                in_prn = true; *iface = p[pos + 2];
            } else if (in_prn) {
                break; /* next interface: stop */
            }
        } else if (t == 5 && l >= 7 && in_prn) {
            u8 addr = p[pos + 2];
            u8 attr = p[pos + 3] & 0x03;
            u16 mps = (u16)(p[pos + 4] | ((p[pos + 5] & 0x07) << 8));
            if (attr == 2) {
                if (addr & 0x80) { *in_addr = addr; *in_mps = mps; have_in = true; }
                else { *out_addr = addr; *out_mps = mps; have_out = true; }
            }
        }
        pos += l;
    }
    (void)have_in;
    return in_prn && have_out;
}

bool usb_printer_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || prn.ready) return false;
    u8 iface = 0, out_addr = 0, in_addr = 0;
    u16 out_mps = 0, in_mps = 0;
    if (!scan_config(d, &iface, &out_addr, &out_mps, &in_addr, &in_mps)) return false;
    serial_text("[USB PRINTER] iface="); serial_hex32(iface);
    serial_text(" out="); serial_hex32(out_addr); serial_text("/"); serial_hex32(out_mps);
    serial_text(" in="); serial_hex32(in_addr); serial_text("/"); serial_hex32(in_mps); serial_text("\r\n");
    prn.out_idx = xhci_hid3_add_bulk(d->slot, out_addr, out_mps, false);
    if (prn.out_idx < 0) { serial_text("[USB PRINTER] FAIL bulk OUT setup\r\n"); return false; }
    prn.in_idx = -1;
    if (in_addr) prn.in_idx = xhci_hid3_add_bulk(d->slot, in_addr, in_mps, true);
    prn.out_addr = out_addr; prn.out_mps = out_mps; prn.ready = true;
    /* s121: class requests. GET_DEVICE_ID wValue = config<<8,
     * wIndex = interface; GET_PORT_STATUS wIndex = interface. */
    static u8 id_buf[256] __attribute__((aligned(32)));
    for(u32 i = 0; i < sizeof id_buf; i++) id_buf[i] = 0;
    if(xhci_hid3_control(d->slot, 0xA1, USB_PRINTER_REQ_GET_DEVICE_ID,
                         (u16)((u16)d->configuration << 8), iface,
                         id_buf, sizeof id_buf, true)){
        char mdl[32], mfg[32];
        u32 n1 = usb_printer_device_id_field(id_buf, sizeof id_buf,
                                             "MFG", mfg, sizeof mfg);
        u32 n2 = usb_printer_device_id_field(id_buf, sizeof id_buf,
                                             "MDL", mdl, sizeof mdl);
        serial_text("[USB PRINTER] id mfg=");
        serial_text(n1 ? mfg : "?");
        serial_text(" mdl="); serial_text(n2 ? mdl : "?");
        serial_text("\r\n");
    } else serial_text("[USB PRINTER] GET_DEVICE_ID FAIL\r\n");
    u8 pst = 0;
    if(xhci_hid3_control(d->slot, 0xA1, USB_PRINTER_REQ_GET_PORT_STATUS,
                         0, iface, &pst, 1, true)){
        serial_text("[USB PRINTER] status="); serial_hex32(pst);
        serial_text(usb_printer_status_paper_empty(pst) ? " paper-empty" : "");
        serial_text(usb_printer_status_selected(pst) ? " selected" : "");
        serial_text(usb_printer_status_no_error(pst) ? " ok" : " error");
        serial_text("\r\n");
    } else serial_text("[USB PRINTER] GET_PORT_STATUS FAIL\r\n");
    return true;
}

bool usb_printer_ready(void) { return prn.ready; }

u32 usb_printer_send(const u8 *data, u32 len) {
    if (!prn.ready) return 0;
    u32 act = 0;
    if (!xhci_hid3_bulk_xfer(prn.out_idx, (void *)data, len, &act)) return 0;
    return act;
}
