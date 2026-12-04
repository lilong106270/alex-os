#pragma once
#include "types.h"
typedef enum { XHCI_WAIT_NONE=0, XHCI_WAIT_CMD=1, XHCI_WAIT_XFER=2 } xhci_wait_kind_t;
typedef struct {
    volatile u32 done;
    u32 cc;
    u32 slot;
    u32 endpoint;
    u64 trb_ptr;
    u32 residual;
} xhci_completion_t;
void xhci_completion_reset(xhci_completion_t *c);
void xhci_completion_signal(xhci_completion_t *c,u32 cc,u32 slot,u32 ep,u64 ptr,u32 residual);
bool xhci_completion_wait(xhci_completion_t *c,u32 spins);
