#ifndef LONGOS_XHCI_CONTROL_H
#define LONGOS_XHCI_CONTROL_H
#include "types.h"
#include "xhci_hw.h"
#include "xhci_context.h"
#include "xhci_cmd.h"
#include "xhci_event.h"
#include "xhci_trb.h"
typedef struct {
    xhci_ring_t ring;
    xhci_dma_t mem;
    u8 *data;
    u64 data_phys;
    u32 data_len;
    volatile bool complete;
    volatile u8 cc;
} xhci_ep0_t;
bool xhci_ep0_init(xhci_ep0_t*, u32 ring_trbs);
bool xhci_ep0_control(xhci_ep0_t*, xhci_hw_t*, u8 slot, u8 bm, u8 req,
                      u16 value, u16 index, void *buf, u16 len, bool in);
void xhci_ep0_event(xhci_ep0_t*, const xhci_trb_t*);
#endif
