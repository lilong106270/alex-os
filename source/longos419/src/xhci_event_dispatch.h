#pragma once
#include "types.h"
typedef void (*xhci_cmd_event_cb)(u32 cc,u32 slot,u64 cmd_ptr);
typedef void (*xhci_xfer_event_cb)(u32 cc,u32 slot,u32 ep,u64 trb_ptr,u32 residual);
void xhci_event_dispatch_set_cmd(xhci_cmd_event_cb cb);
void xhci_event_dispatch_set_xfer(xhci_xfer_event_cb cb);
void xhci_event_dispatch_cmd(u32 cc,u32 slot,u64 cmd_ptr);
void xhci_event_dispatch_xfer(u32 cc,u32 slot,u32 ep,u64 trb_ptr,u32 residual);
