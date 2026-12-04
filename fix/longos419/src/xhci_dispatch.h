#ifndef LONGOS_XHCI_DISPATCH_H
#define LONGOS_XHCI_DISPATCH_H
#include "types.h"
#include "xhci_trb.h"
#include "xhci_cmd.h"
#include "xhci_transfer.h"
void xhci_dispatch_init(xhci_cmd_t*c,xhci_endpoint_t*ep);
void xhci_dispatch_event(const xhci_trb_t*t);
#endif
