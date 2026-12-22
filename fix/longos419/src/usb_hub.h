/* usb_hub.h — s119 P7: USB hub (class 09) downstream enumeration.
 * Pure helpers (route string, port-status speed, hub descriptor
 * parse) are host-testable; claim path in usb_hub.c. QEMU usb-hub
 * model verified in rig; real hubs unverified, stated. */
#ifndef LONGOS_USB_HUB_H
#define LONGOS_USB_HUB_H
#include "types.h"
#include "usb_enum.h"

/* xHCI Route String: one nibble per tier, tier 0 (first hub below
 * the root hub) in bits 3:0. `tier` is the hub's own tier (0 for a
 * hub on a root port); the downstream device's route adds the hub
 * port number at that tier's nibble. Port 0 / tier >4 invalid. */
static inline u32 usb_hub_route(u32 parent_route, u8 tier, u8 port) {
    if (!port || port > 15 || tier > 4) return 0xFFFFFFFFu;
    return parent_route | ((u32)port << (4u * tier));
}
/* Hub wPortStatus speed bits (USB 2.0 hub class): bit9 = LS,
 * bit10 = HS, neither = FS. Returns the xHCI speed code
 * (1=FS, 2=LS, 3=HS) for the Slot Context. */
static inline u8 usb_hub_port_speed_code(u16 status) {
    if (status & (1u << 10)) return 3; /* HS */
    if (status & (1u << 9)) return 2;  /* LS */
    return 1;                          /* FS */
}
/* Parse hub class descriptor (type 0x29): bNbrPorts at [2],
 * wHubCharacteristics LE at [3..4] (TT think time bits 6:5).
 * pwr_ms = bPwrOn2PwrGood [5] * 2ms. False on short/wrong type. */
static inline bool usb_hub_parse_desc(const u8 *p, u32 n, u8 *nports,
                                      u8 *ttt, u16 *pwr_ms) {
    if (!p || n < 7 || p[1] != 0x29 || !nports || !ttt || !pwr_ms)
        return false;
    *nports = p[2];
    u16 chars = (u16)p[3] | ((u16)p[4] << 8);
    *ttt = (u8)((chars >> 5) & 3u);
    *pwr_ms = (u16)p[5] * 2u;
    return *nports > 0;
}
/* s120: HS hub TT. A FS/LS device (speed code 1/2) behind a HS hub
 * (speed code 3) needs the hub's Transaction Translator: Slot
 * Context DW2 carries TT Slot ID [7:0] + TT Port Number [15:8]
 * (xHCI spec 6.2.2). QEMU usb-hub is FS, so no HS hub model exists
 * to verify split traffic on the wire; encoding is host-tested and
 * the guest path is exercised only when a real HS hub appears. */
static inline bool usb_hub_needs_tt(u8 hub_speed, u8 dev_speed) {
    return hub_speed == 3 && dev_speed <= 2;
}
static inline u32 usb_hub_tt_dw2(u8 tt_slot, u8 tt_port) {
    return (u32)tt_slot | ((u32)tt_port << 8);
}
/* Device is a hub if device class or interface class is 09. */
static inline bool usb_hub_is_hub(const usb_enum_device_t *d) {
    return d && (d->device_raw[4] == 9 || d->iface_info.class_code == 9);
}

/* Claim callback supplied by xhci_hid3 (the per-device claim chain);
 * hub downstream devices recurse through it with their route/tier. */
typedef bool (*usb_claim_fn)(usb_enum_device_t *d, u8 root_port,
                             u32 route, u8 tier);
/* If `d` is a hub: mark slot context, power/reset each connected
 * downstream port, enumerate and claim downstream devices.
 * Returns true when d was a hub (even if no downstream claimed). */
bool usb_hub_attach(usb_enum_device_t *d, u8 root_port, u32 route,
                    u8 tier, usb_claim_fn claim);
#endif
