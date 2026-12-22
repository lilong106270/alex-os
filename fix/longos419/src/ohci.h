#ifndef LONGOS_OHCI_H
#define LONGOS_OHCI_H
#include "types.h"
#include "device.h"

/* OHCI (USB 1.1) host controller driver, s120 P7. PCI class 0C/03/10.
 * Brings up the controller (HCCA, control + periodic lists), takes the
 * root-hub ports, enumerates FS/LS devices with control transfers and
 * arms HID interrupt endpoints. Verified on QEMU pci-ohci; real
 * hardware unverified, stated. */
extern driver_t ohci_driver;

void ohci_intr_poll(void);        /* harvest completed interrupt TDs */
bool ohci_present(void);          /* a controller completed start() */
u32  ohci_port_count(void);       /* RhDescriptorA NDP of the first ctl */

/* ---- pure encodings (host-testable) ---- */
/* Endpoint Descriptor dw0: FA[6:0] EN[10:7] D[12:11] (0=from TD,
 * 1=OUT, 2=IN) S=bit13 (low speed) K=bit14 (skip) F=bit15 (isoc)
 * MPS[26:16]. */
static inline u32 ohci_ed_dw0(u8 fa, u8 en, u8 dir, bool ls, u16 mps){
    return (u32)(fa & 0x7fu) | ((u32)(en & 0xfu) << 7)
         | ((u32)(dir & 3u) << 11) | (ls ? (1u << 13) : 0)
         | ((u32)(mps & 0x7ffu) << 16);
}
/* General Transfer Descriptor dw0: R=bit18 (rounding, short IN ok),
 * DP[20:19] (0=SETUP 1=OUT 2=IN), DI[23:21] (7=no interrupt; we
 * poll), T[25:24] (2=data0, 3=data1), EC[27:26], CC[31:28]
 * (0xF = not accessed, written by HC on completion). */
static inline u32 ohci_td_dw0(u8 dp, u8 toggle){
    return (1u << 18) | ((u32)(dp & 3u) << 19) | (7u << 21)
         | ((u32)(toggle & 3u) << 24) | (0xfu << 28);
}
static inline u8 ohci_td_cc(u32 dw0){ return (u8)(dw0 >> 28); }
static inline bool ohci_td_done(u32 dw0){ return ohci_td_cc(dw0) != 0xfu; }
/* HcFmInterval: FI=11999 (1ms), FSMPS=((FI-210)*6)/7, FIT toggles. */
static inline u32 ohci_fm_interval(bool fit){
    u32 fi = 11999u, fsmps = ((fi - 210u) * 6u) / 7u;
    return fi | (fsmps << 16) | (fit ? (1u << 31) : 0);
}

/* s121: USB hub class requests (USB 2.0 spec 11.24.2), pure setup
 * encodings for the OHCI downstream path. bmRequestType: hub
 * device 0xA0/0x20, hub port 0xA3/0x23. */
#define OHCI_HUB_REQ_GET_DESC     0x06u /* GET_DESCRIPTOR (hub 0x29) */
#define OHCI_HUB_REQ_GET_PORT_ST  0x00u /* GET_STATUS (port) */
#define OHCI_HUB_REQ_SET_FEATURE  0x03u
#define OHCI_HUB_REQ_CLEAR_FEATURE 0x01u
#define OHCI_HUB_FEAT_PORT_POWER  8u
#define OHCI_HUB_FEAT_PORT_RESET  4u
#define OHCI_HUB_FEAT_C_PORT_CONNECTION 16u
#define OHCI_HUB_FEAT_C_PORT_RESET      20u
/* wPortStatus bits: CONNECTION 0, ENABLE 1, SUSPEND 2, OVER_CURRENT 3,
 * RESET 4, POWER 8, LOW_SPEED 9, HIGH_SPEED 10. */
static inline bool ohci_hub_port_connected(u16 st){ return (st & 1u) != 0; }
static inline bool ohci_hub_port_enabled(u16 st){ return (st & 2u) != 0; }
static inline bool ohci_hub_port_low_speed(u16 st){ return (st & (1u<<9)) != 0; }
/* Build an 8-byte setup packet. */
/* s122: bulk data toggle after a transfer: flips once per packet
 * actually moved (short final packet counts). got=0 keeps toggle. */
static inline u32 ohci_bulk_toggle_advance(u32 tgl, u32 got, u16 mps){
    if(!got || !mps) return tgl & 1u;
    u32 pkts = (got + mps - 1) / mps;
    return (tgl ^ (pkts & 1u)) & 1u;
}
static inline void ohci_setup(u8 *s, u8 bm, u8 req, u16 value,
                              u16 index, u16 len){
    s[0]=bm; s[1]=req;
    s[2]=(u8)value; s[3]=(u8)(value>>8);
    s[4]=(u8)index; s[5]=(u8)(index>>8);
    s[6]=(u8)len; s[7]=(u8)(len>>8);
}
#endif
