#ifndef LONGOS_XHCI_HW_H
#define LONGOS_XHCI_HW_H
#include "types.h"
#include "xhci_trb.h"

#define XHCI_USBCMD   0x00
#define XHCI_USBSTS   0x04
#define XHCI_CRCR     0x18
#define XHCI_DCBAAP   0x30
#define XHCI_CONFIG   0x38
#define XHCI_PORTSC(n) (0x400 + ((n)-1)*0x10)

#define XHCI_CMD_RS   (1u<<0)
#define XHCI_CMD_HCRST (1u<<1)
#define XHCI_STS_HCH  (1u<<0)
#define XHCI_STS_CNR  (1u<<11)

#define XHCI_TRB_TYPE(v) (((v) >> 10) & 0x3f)
#define XHCI_TRB_PTR(t) ((u64)(t).d0 | ((u64)(t).d1 << 32))
#define XHCI_COMPLETION_CODE(t) (((t).d2 >> 24) & 0xff)
#define XHCI_SLOT_ID(t) ((t).d3 >> 24)
#define XHCI_EP_ID(t) (((t).d3 >> 16) & 0x1f)

#define XHCI_PORT_CCS (1u<<0)
#define XHCI_PORT_PED (1u<<1)
#define XHCI_PORT_PR  (1u<<4)
#define XHCI_PORT_PLS_MASK (0xfu<<5)
#define XHCI_PORT_PP  (1u<<9)
#define XHCI_PORT_CSC (1u<<17)
#define XHCI_PORT_PRC (1u<<21)

#define XHCI_INTR_MAN 0x00
#define XHCI_INTR_IMAN 0x00
#define XHCI_INTR_IMOD 0x04
#define XHCI_INTR_ERSTSZ 0x08
#define XHCI_INTR_ERSTBA 0x10
#define XHCI_INTR_ERDP 0x18
#define XHCI_IMAN_IE (1u<<1)
#define XHCI_IMAN_IP (1u<<0)

typedef struct {
    volatile u8 *base;
    u32 caplen;
    volatile u8 *op;
    volatile u8 *runtime;
    volatile u8 *db;
    u32 ports;
    u32 slots;
    u32 context_size;
} xhci_hw_t;

typedef struct {
    u32 addr;
    u32 size;
} xhci_range_t;

u32 xhci_rd32(volatile u8 *p, u32 off);
void xhci_wr32(volatile u8 *p, u32 off, u32 v);
u64 xhci_rd64(volatile u8 *p, u32 off);
void xhci_wr64(volatile u8 *p, u32 off, u64 v);
/* s123: connect-wait deadline in TSC cycles. The old wait spun
 * 30M iterations reading every PORTSC over MMIO; with zero devices
 * attached that is hundreds of millions of VM exits and boot sat
 * at "[XHCI] controller found" for minutes. Bound the wait by TSC
 * instead: ~3e9 cycles is roughly 1-3 s on any x86_64 part (TSC
 * >= 1 GHz), long enough for slow firmware-reload devices (s111
 * CNVi Bluetooth) and short enough that a zero-device controller
 * no longer stalls boot. */
#define XHCI_CONNECT_WAIT_CYCLES 3000000000ULL
static inline bool xhci_connect_wait_expired(u64 start, u64 now){
    return (now - start) >= XHCI_CONNECT_WAIT_CYCLES;
}
bool xhci_hw_attach(xhci_hw_t *h, u64 mmio);
bool xhci_hw_reset_start(xhci_hw_t *h);
bool xhci_hw_run(xhci_hw_t *h);
void xhci_port_reset(xhci_hw_t *h, u32 port);
bool xhci_port_connected(xhci_hw_t *h, u32 port);
/* PORTSC bits [13:10]: 1 FS, 2 LS, 3 HS, 4 SS, 5 SS+ (0 = none) */
u32 xhci_port_speed_code(xhci_hw_t *h, u32 port);

#endif
