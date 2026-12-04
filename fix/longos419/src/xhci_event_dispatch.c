#include "xhci_event_dispatch.h"
static xhci_cmd_event_cb cmd_cb;
static xhci_xfer_event_cb xfer_cb;
void xhci_event_dispatch_set_cmd(xhci_cmd_event_cb cb){cmd_cb=cb;}
void xhci_event_dispatch_set_xfer(xhci_xfer_event_cb cb){xfer_cb=cb;}
void xhci_event_dispatch_cmd(u32 cc,u32 slot,u64 ptr){if(cmd_cb)cmd_cb(cc,slot,ptr);}
void xhci_event_dispatch_xfer(u32 cc,u32 slot,u32 ep,u64 ptr,u32 residual){if(xfer_cb)xfer_cb(cc,slot,ep,ptr,residual);}
