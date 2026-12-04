#ifndef LONGOS_XHCI_EVENT_H
#include "xhci_dma.h"
#define LONGOS_XHCI_EVENT_H
#include "types.h"
#include "xhci_trb.h"
#include "xhci_hw.h"
typedef void (*xhci_event_cb_t)(const xhci_trb_t *event);
typedef struct {
    xhci_dma_t ring_mem;
    xhci_ring_t ring;
    u8 cycle;
    u32 dequeue;
    u64 erst_phys;
    u64 erst_size;
    xhci_event_cb_t callback;
} xhci_event_ring_t;
bool xhci_event_init(xhci_event_ring_t *e, xhci_hw_t *h, xhci_event_cb_t cb);
void xhci_event_poll(xhci_event_ring_t *e, xhci_hw_t *h);
#endif
