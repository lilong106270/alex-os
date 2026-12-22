#ifndef LONGOS_UHCI_H
#define LONGOS_UHCI_H
#include "types.h"
#include "device.h"

/* UHCI (USB 1.1) host controller driver, o140. I/O-space register
 * interface, frame-list schedule with QH/TD descriptors, control
 * transfers for enumeration and interrupt transfers for HID — the
 * FS/LS counterpart of the EHCI stack (o139), for hosts whose only
 * USB is a UHCI function (and EHCI companions' low-speed side). */
extern driver_t uhci_driver;

void uhci_intr_poll(void);       /* o140: harvest completed interrupt TDs */
void uhci_bulk_poll(void);       /* o141: harvest the FTDI bulk IN TD */
bool uhci_present(void);         /* the claimed controller completed start() */

/* s122: hub wPortStatus bits (USB 2.0 spec 11.24.2.7.1), pure. */
static inline bool uhci_hub_port_connected(u16 st){ return (st & 1u) != 0; }
static inline bool uhci_hub_port_enabled(u16 st){ return (st & 2u) != 0; }
static inline bool uhci_hub_port_low_speed(u16 st){ return (st & (1u<<9)) != 0; }

#endif
