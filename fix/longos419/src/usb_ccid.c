/* usb_ccid.c — s118 P7: CCID smart-card reader claim + first
 * transaction (PC_to_RDR_GetSlotStatus). QEMU usb-ccid verified
 * in rig; real readers unverified, stated. */
#include "types.h"
#include "usb_ccid.h"
#include "usb_enum.h"
#include "xhci_hid3.h"
#include "serial.h"

static bool ready;
static u8 rx_buf[512] __attribute__((aligned(64)));

bool usb_ccid_ready(void) { return ready; }

bool usb_ccid_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || ready) return false;
    u8 iface = 0, in_addr = 0, out_addr = 0;
    u16 in_mps = 64, out_mps = 64;
    if (!ccid_scan_config(d->config_raw, d->config_len, &iface,
                          &in_addr, &out_addr, &in_mps, &out_mps))
        return false;
    serial_text("[CCID] claim iface="); serial_hex32(iface);
    serial_text(" in="); serial_hex32(in_addr);
    serial_text(" out="); serial_hex32(out_addr); serial_text("\r\n");
    int bi = xhci_hid3_add_bulk(d->slot, in_addr, in_mps, true);
    int bo = xhci_hid3_add_bulk(d->slot, out_addr, out_mps, false);
    if (bi < 0 || bo < 0) {
        serial_text("[CCID] FAIL bulk setup\r\n"); return false;
    }
    ready = true;
    if (!xhci_hid3_bulk_arm(bi, rx_buf, sizeof rx_buf)) {
        serial_text("[CCID] FAIL rx arm\r\n"); return false;
    }
    static u8 cmd[CCID_HDR_LEN] __attribute__((aligned(64)));
    ccid_build_header(cmd, CCID_PC_TO_RDR_GET_SLOT_STATUS, 0, 0, 1);
    u32 actual = 0;
    if (!xhci_hid3_bulk_xfer(bo, cmd, CCID_HDR_LEN, &actual)) {
        serial_text("[CCID] FAIL tx\r\n"); return false;
    }
    for (u32 spin = 0; spin < 60000000; spin++) {
        xhci_hid3_poll();
        u32 resid = 0;
        int cc = xhci_hid3_bulk_status(bi, &resid);
        if (cc >= 0) {
            u32 got = resid <= sizeof rx_buf ? sizeof rx_buf - resid : 0;
            u8 type = 0; u32 plen = 0; u8 slot = 0, seq = 0;
            bool ok = ccid_parse_header(rx_buf, got, &type, &plen,
                                        &slot, &seq);
            serial_text("[CCID] rx cc="); serial_hex32((u32)cc);
            serial_text(" bytes="); serial_hex32(got);
            serial_text(" type="); serial_hex32(type);
            serial_text(" status="); serial_hex32(got > 7 ? rx_buf[7] : 0xFF);
            serial_text("\r\n");
            if (ok && type == CCID_RDR_TO_PC_SLOT_STATUS) {
                serial_text("[CCID] PASS slot-status\r\n");
                return true;
            }
            break;
        }
        __asm__ volatile("pause");
    }
    serial_text("[CCID] claimed, no slot-status within bound\r\n");
    return true;
}
