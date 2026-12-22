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
/* s122: hub port status (USB 2.0 spec 11.24.2.7.1) + setup builder
 * for the EHCI downstream path. wPortStatus: CONNECTION 0, ENABLE 1,
 * RESET 4, POWER 8, LOW_SPEED 9, HIGH_SPEED 10. */
#define EHCI_HUB_FEAT_PORT_RESET       4u
#define EHCI_HUB_FEAT_PORT_POWER       8u
#define EHCI_HUB_FEAT_C_PORT_CONNECTION 16u
#define EHCI_HUB_FEAT_C_PORT_RESET     20u
static inline bool ehci_hub_port_connected(u16 st){ return (st & 1u) != 0; }
static inline bool ehci_hub_port_enabled(u16 st){ return (st & 2u) != 0; }
/* EPS encoding for a downstream device: 2 HS, 1 LS, 0 FS. */
static inline u8 ehci_hub_port_eps(u16 st){
    if(st & (1u << 10)) return 2;
    if(st & (1u << 9)) return 1;
    return 0;
}
static inline void ehci_setup(u8 *s, u8 bm, u8 req, u16 value,
                              u16 index, u16 len){
    s[0]=bm; s[1]=req;
    s[2]=(u8)value; s[3]=(u8)(value>>8);
    s[4]=(u8)index; s[5]=(u8)(index>>8);
    s[6]=(u8)len; s[7]=(u8)(len>>8);
}
/* s123: root PORTSC (EHCI spec 2.3.9): CCS bit0, PE bit2, line
 * status bits 11:10 ({D-,D+}: 01 FS, 10 LS), PP bit12, PO (port
 * owner) bit13. A FS/LS device on a root port cannot be driven by
 * EHCI (no TT on root ports): software sets PO to hand the port to
 * the companion UHCI/OHCI controller. Change bits CSC/PEC/OCC
 * (1/3/5) are write-1-to-clear, so the handoff value masks them
 * out to avoid clearing pending change status by accident. */
static inline bool ehci_portsc_connected(u32 v){ return (v & 1u) != 0; }
static inline bool ehci_portsc_enabled(u32 v){ return (v & (1u << 2)) != 0; }
static inline bool ehci_portsc_companion_owned(u32 v){
    return (v & (1u << 13)) != 0;
}
/* EPS for a root-port device after reset: 2 HS (PE set), 0 FS,
 * 1 LS, 3 = connected but speed unknown (FS/LS, line status 00/11
 * as QEMU presents a FS device on a companion bus). */
static inline u8 ehci_portsc_eps(u32 v){
    if(v & (1u << 2)) return 2;
    u32 ls = (v >> 10) & 3u;
    if(ls == 1) return 0;
    if(ls == 2) return 1;
    return 3;
}
static inline bool ehci_portsc_needs_companion(u32 v){
    return ehci_portsc_connected(v) && !ehci_portsc_enabled(v)
        && !ehci_portsc_companion_owned(v);
}
static inline u32 ehci_portsc_handoff(u32 v){
    return (v & ~((1u << 1) | (1u << 3) | (1u << 5) | (1u << 8)))
         | (1u << 12) | (1u << 13);
}
static inline bool ehci_qtd_active(u32 tok){ return (tok & (1u << 7)) != 0; }
static inline bool ehci_qtd_halted(u32 tok){ return (tok & (1u << 6)) != 0; }
static inline u32 ehci_qtd_residual(u32 tok){ return (tok >> 16) & 0x7fffu; }

#endif
