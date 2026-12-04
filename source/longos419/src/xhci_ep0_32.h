#pragma once
#include "types.h"
#include "xhci_completion.h"
typedef struct {
    xhci_completion_t wait;
    u8 *dma;
    u32 len;
    u32 slot;
    u32 ep;
    bool in;
} xhci_ep0_32_t;
void xhci_ep0_32_init(xhci_ep0_32_t *e,u8*buf,u32 len);
void xhci_ep0_32_event(u32 cc,u32 slot,u32 ep,u64 ptr,u32 residual);
bool xhci_ep0_32_wait(u32 spins);
