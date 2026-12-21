/* usb_mtp.c — s118 P7: MTP/PTP claim + first transaction
 * (GetDeviceInfo: command container, data container, response
 * container). QEMU usb-mtp verified in rig; real devices
 * unverified, stated. */
#include "types.h"
#include "usb_mtp.h"
#include "usb_enum.h"
#include "xhci_hid3.h"
#include "serial.h"

static bool ready;
static u8 rx_buf[1024] __attribute__((aligned(64)));

bool usb_mtp_ready(void) { return ready; }

/* One armed bulk-IN read; returns bytes got (0 on timeout). */
static u32 mtp_read(int bi) {
    if (!xhci_hid3_bulk_arm(bi, rx_buf, sizeof rx_buf)) return 0;
    for (u32 spin = 0; spin < 60000000; spin++) {
        xhci_hid3_poll();
        u32 resid = 0;
        int cc = xhci_hid3_bulk_status(bi, &resid);
        if (cc >= 0)
            return resid <= sizeof rx_buf ? sizeof rx_buf - resid : 0;
        __asm__ volatile("pause");
    }
    return 0;
}

bool usb_mtp_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || ready) return false;
    u8 iface = 0, in_addr = 0, out_addr = 0;
    u16 in_mps = 64, out_mps = 64;
    if (!mtp_scan_config(d->config_raw, d->config_len, &iface,
                         &in_addr, &out_addr, &in_mps, &out_mps))
        return false;
    serial_text("[MTP] claim iface="); serial_hex32(iface);
    serial_text(" in="); serial_hex32(in_addr);
    serial_text(" out="); serial_hex32(out_addr); serial_text("\r\n");
    int bi = xhci_hid3_add_bulk(d->slot, in_addr, in_mps, true);
    int bo = xhci_hid3_add_bulk(d->slot, out_addr, out_mps, false);
    if (bi < 0 || bo < 0) {
        serial_text("[MTP] FAIL bulk setup\r\n"); return false;
    }
    ready = true;
    static u8 cmd[MTP_HDR_LEN] __attribute__((aligned(64)));
    mtp_build_header(cmd, MTP_CONTAINER_COMMAND, MTP_OP_GET_DEVICE_INFO,
                     1, 0);
    u32 actual = 0;
    if (!xhci_hid3_bulk_xfer(bo, cmd, MTP_HDR_LEN, &actual)) {
        serial_text("[MTP] FAIL tx\r\n"); return false;
    }
    /* Data container first, then response container; some devices
     * coalesce or skip data on error -- accept either order shape
     * but PASS only on a real OK response for tid 1. */
    for (int phase = 0; phase < 2; phase++) {
        u32 got = mtp_read(bi);
        u32 total = 0; u16 type = 0, code = 0; u32 tid = 0;
        bool ok = mtp_parse_header(rx_buf, got, &total, &type, &code, &tid);
        serial_text("[MTP] rx bytes="); serial_hex32(got);
        serial_text(" type="); serial_hex32(type);
        serial_text(" code="); serial_hex32(code);
        serial_text(" total="); serial_hex32(total);
        serial_text("\r\n");
        if (!ok) break;
        if (type == MTP_CONTAINER_RESPONSE) {
            if (code == MTP_RESP_OK && tid == 1) {
                serial_text("[MTP] PASS device-info\r\n");
                return true;
            }
            break;
        }
    }
    serial_text("[MTP] claimed, no OK response within bound\r\n");
    return true;
}
