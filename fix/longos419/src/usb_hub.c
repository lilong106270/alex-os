/* usb_hub.c — s119 P7: hub downstream enumeration.
 * Before this, devices behind a hub (incl. QEMU's auto-hub when
 * root ports spill) were never enumerated: slot-context route
 * string was always 0 and class 09 had no handler. */
#include "usb_hub.h"
#include "xhci_hid3.h"
#include "serial.h"

#define HUB_MAX_TIER 3
#define PORT_CONNECTION 0x0001u
#define PORT_ENABLE     0x0002u
#define PORT_RESET      0x0010u
#define PORT_POWER      0x0100u
#define FEAT_PORT_RESET       4
#define FEAT_PORT_POWER       8
#define FEAT_C_PORT_CONNECTION 16
#define FEAT_C_PORT_ENABLE     17
#define FEAT_C_PORT_RESET      20

static void spin(u32 n) {
    for (volatile u32 i = 0; i < n; i++) __asm__ volatile("pause");
}
static bool port_status(u8 slot, u8 port, u16 *status, u16 *change) {
    u8 buf[4] = {0, 0, 0, 0};
    if (!xhci_hid3_control(slot, 0xA3, 0, 0, port, buf, 4, true))
        return false;
    *status = (u16)buf[0] | ((u16)buf[1] << 8);
    *change = (u16)buf[2] | ((u16)buf[3] << 8);
    return true;
}
static bool port_feature(u8 slot, u8 port, u16 feat, bool set) {
    return xhci_hid3_control(slot, 0x23, set ? 3 : 1, feat, port, 0, 0,
                             false);
}

bool usb_hub_attach(usb_enum_device_t *d, u8 root_port, u32 route,
                    u8 tier, usb_claim_fn claim) {
    if (!usb_hub_is_hub(d) || !claim) return false;
    if (tier > HUB_MAX_TIER) {
        serial_text("[HUB] tier limit\r\n");
        return true;
    }
    u8 desc[16] = {0};
    if (!xhci_hid3_control(d->slot, 0xA0, 6, 0x2900, 0, desc,
                           (u16)sizeof desc, true)) {
        serial_text("[HUB] desc FAIL\r\n");
        return true;
    }
    u8 nports = 0, ttt = 0;
    u16 pwr_ms = 0;
    if (!usb_hub_parse_desc(desc, sizeof desc, &nports, &ttt, &pwr_ms)) {
        serial_text("[HUB] desc parse FAIL\r\n");
        return true;
    }
    /* bDeviceProtocol: 1 = HS single-TT, 2 = HS multi-TT. */
    bool mtt = d->device_raw[6] == 2;
    bool eval = xhci_hid3_evaluate_hub(d->slot, nports, ttt, mtt);
    serial_text("[HUB] claim slot="); serial_hex32(d->slot);
    serial_text(" ports="); serial_hex32(nports);
    serial_text(" tier="); serial_hex32(tier);
    serial_text(" eval="); serial_hex32(eval ? 1 : 0);
    serial_text("\r\n");
    u32 downstream = 0;
    for (u8 port = 1; port <= nports; port++) {
        u16 status = 0, change = 0;
        if (!port_status(d->slot, port, &status, &change)) continue;
        if (!(status & PORT_CONNECTION)) continue;
        if (!(status & PORT_POWER)) {
            port_feature(d->slot, port, FEAT_PORT_POWER, true);
            for (u32 i = 0; i < 50; i++) {
                spin(200000);
                if (port_status(d->slot, port, &status, &change) &&
                    (status & PORT_POWER))
                    break;
            }
        }
        if (!port_feature(d->slot, port, FEAT_PORT_RESET, true)) {
            serial_text("[HUB] port reset FAIL port=");
            serial_hex32(port); serial_text("\r\n");
            continue;
        }
        bool ready = false;
        for (u32 i = 0; i < 200; i++) {
            spin(100000);
            if (!port_status(d->slot, port, &status, &change)) break;
            if ((status & PORT_CONNECTION) &&
                (status & PORT_ENABLE) && !(status & PORT_RESET)) {
                ready = true;
                break;
            }
        }
        /* Clear change bits so the hub stops re-reporting them. */
        port_feature(d->slot, port, FEAT_C_PORT_RESET, false);
        port_feature(d->slot, port, FEAT_C_PORT_CONNECTION, false);
        port_feature(d->slot, port, FEAT_C_PORT_ENABLE, false);
        if (!ready) {
            serial_text("[HUB] port not ready port=");
            serial_hex32(port);
            serial_text(" status="); serial_hex32(status);
            serial_text("\r\n");
            continue;
        }
        u8 speed = usb_hub_port_speed_code(status);
        u32 child_route = usb_hub_route(route, tier, port);
        /* FS/LS behind a HS hub: split transactions via the hub's
         * TT; the HC needs TT hub slot + port in the slot context. */
        u8 tt_slot = 0, tt_port = 0;
        if (usb_hub_needs_tt(d->speed, speed)) { /* s120 */
            tt_slot = d->slot;
            tt_port = port;
        }
        serial_text("[HUB] downstream port="); serial_hex32(port);
        serial_text(" speed="); serial_hex32(speed);
        serial_text(" route="); serial_hex32(child_route);
        serial_text(" tt="); serial_hex32(tt_slot);
        serial_text("\r\n");
        usb_enum_device_t child = {0};
        if (!usb_enum_run_downstream(root_port, child_route, speed,
                                     tt_slot, tt_port, &child)) {
            serial_text("[HUB] downstream enum FAIL port=");
            serial_hex32(port); serial_text("\r\n");
            continue;
        }
        serial_text("[HUB] downstream vid="); serial_hex32(child.vid);
        serial_text(" pid="); serial_hex32(child.pid);
        serial_text(" class="); serial_hex32(child.iface_info.class_code);
        serial_text("\r\n");
        downstream++;
        claim(&child, root_port, child_route, (u8)(tier + 1));
    }
    serial_text("[HUB] PASS downstream="); serial_hex32(downstream);
    serial_text("\r\n");
    return true;
}
