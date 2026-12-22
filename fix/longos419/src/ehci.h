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

/* s121: QH endpoint characteristics dword (EHCI spec 3.6.2):
 * DEVADDR[6:0], EP[11:8], EPS[13:12], DTC bit14 (data toggle from
 * qTD), H bit15 (head of reclamation), MPLEN[26:16], C bit27
 * (control endpoint, FS/LS only), RL[31:28] NAK reload. */
static inline u32 ehci_qh_epchar(u8 addr, u8 ep, u8 eps, u16 mps,
                                 bool dtc, bool head){
    return (u32)(addr & 0x7fu) | ((u32)(ep & 0xfu) << 8)
         | ((u32)(eps & 3u) << 12) | (dtc ? (1u << 14) : 0)
         | (head ? (1u << 15) : 0) | ((u32)(mps & 0x7ffu) << 16);
}
/* s121: qTD token dword (EHCI spec 3.5.2): Active bit7, Halted bit6,
 * PID[9:8] (0 OUT, 1 IN, 2 SETUP), CERR[11:10], IOC bit15,
 * total bytes[30:16], data toggle bit31. */
static inline u32 ehci_qtd_token(u32 pid, u32 toggle, u32 len, bool ioc){
    return (1u << 7) | ((pid & 3u) << 8) | (3u << 10)
         | (ioc ? (1u << 15) : 0) | ((len & 0x7fffu) << 16)
         | ((toggle & 1u) << 31);
}
static inline bool ehci_qtd_active(u32 tok){ return (tok & (1u << 7)) != 0; }
static inline bool ehci_qtd_halted(u32 tok){ return (tok & (1u << 6)) != 0; }
static inline u32 ehci_qtd_residual(u32 tok){ return (tok >> 16) & 0x7fffu; }

#endif
