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

#endif
