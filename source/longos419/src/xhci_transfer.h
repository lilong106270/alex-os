#ifndef LONGOS_XHCI_TRANSFER_H
#define LONGOS_XHCI_TRANSFER_H
#include "types.h"
typedef struct{u8 slot_id,ep_id,max_packet,interval;bool in,mouse;void*report_virt;u64 report_phys;}xhci_endpoint_t;
bool xhci_endpoint_init(xhci_endpoint_t*e,u8 slot,u8 ep,u8 mps,bool in,bool mouse);bool xhci_submit_interrupt(xhci_endpoint_t*e,u32 len);void xhci_handle_transfer_event(u32 slot,u32 ep,u32 completion);
#endif
