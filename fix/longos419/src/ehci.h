#ifndef LONGOS_EHCI_H
#define LONGOS_EHCI_H
#include "types.h"
#include "device.h"

/* EHCI (USB 2.0) host controller driver, O29. Brings up the controller,
 * takes the ports, and enumerates high-speed devices with control
 * transfers on the asynchronous schedule. HID stays on xHCI; this stack
 * exists so USB 2.0-only hosts work and device presence/speed is real. */
extern driver_t ehci_driver;

void ehci_intr_poll(void);       /* o139: harvest completed interrupt qTDs */
bool ehci_present(void);          /* a controller completed start() */
u32  ehci_port_count(void);       /* HCSPARAMS N_PORTS of the first ctl */
bool ehci_port_connected(u32 port); /* 1-based */
bool ehci_device_info(u32 port, u16 *vid, u16 *pid); /* enumerated dev */
bool ehci_summary(char *buf, u32 cap);   /* O29: System Monitor line */

/* s120: QH endpoint capabilities dword (EHCI spec 3.6.2): MULT=1
 * [31:30], Port Number [29:23], Hub Address [22:16], C-mask [15:8],
 * S-mask [7:0]. HS (eps=2): S-mask 0x01, C-mask 0. FS/LS behind a HS
 * hub (split transactions): start-split microframe 0, complete-split
 * microframes 2-4 (C-mask 0x1c), hub/port name the TT. No HS hub
 * model in QEMU, so split encoding is host-tested only. */
static inline u32 ehci_qh_epcap(u32 port, u32 hub, u8 eps){
    u32 smask = 0x01u, cmask = (eps == 2) ? 0u : 0x1cu;
    return (1u << 30) | ((port & 0x7fu) << 23) | ((hub & 0x7fu) << 16)
         | (cmask << 8) | smask;
}

#endif
