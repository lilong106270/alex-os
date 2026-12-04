#include "xhci_completion.h"
#ifndef LONGOS_XHCI_CMD_H
#define LONGOS_XHCI_CMD_H
#include "types.h"
#include "xhci_trb.h"
#include "xhci_hw.h"
#include "xhci_context.h"
#include "xhci_event.h"
typedef struct {
    xhci_dma_t ring_mem;
    xhci_ring_t ring;
    u32 last_type;
    u32 last_cc;
    u8 last_slot;
    bool complete;
} xhci_cmd_t;
bool xhci_cmd_init(xhci_cmd_t*c,xhci_hw_t*h);
bool xhci_cmd_submit(xhci_cmd_t*c,xhci_hw_t*h,const xhci_trb_t*t);
bool xhci_cmd_enable_slot(xhci_cmd_t*c,xhci_hw_t*h,u8*slot);
bool xhci_cmd_address_device(xhci_cmd_t*c,xhci_hw_t*h,xhci_device_state_t*s,bool bsr);
#endif

void xhci_cmd_event_complete(u32 cc,u32 slot,u64 cmd_ptr);

void xhci_cmd_wait_init(void);
bool xhci_cmd_wait_result(u32 spins,u32*slot);
void xhci_cmd_bind_events(xhci_cmd_t*,xhci_event_ring_t*,xhci_hw_t*);
