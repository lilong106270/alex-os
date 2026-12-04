#include "xhci_transfer.h"
#include "xhci_dma.h"
#include "xhci_trb.h"
#include "usb_input.h"
static xhci_dma_t report,ringmem;static xhci_ring_t ring;static bool ready;
bool xhci_endpoint_init(xhci_endpoint_t*e,u8 slot,u8 ep,u8 mps,bool in,bool mouse){if(!e)return false;report=xhci_dma_alloc(64,64);ringmem=xhci_dma_alloc(4096,64);if(!report.virt||!ringmem.virt)return false;e->slot_id=slot;e->ep_id=ep;e->max_packet=mps;e->interval=1;e->in=in;e->mouse=mouse;e->report_virt=report.virt;e->report_phys=report.phys;xhci_ring_init(&ring,ringmem.virt,ringmem.phys,256);xhci_ring_link(&ring);ready=true;return true;}
bool xhci_submit_interrupt(xhci_endpoint_t*e,u32 len){if(!e||!ready||len==0||len>64)return false;xhci_trb_t t={0};t.d0=(u32)e->report_phys;t.d1=(u32)(e->report_phys>>32);t.d2=len;t.d3=(TRB_NORMAL<<10)|TRB_IOC;return xhci_ring_push(&ring,&t);}
void xhci_handle_transfer_event(u32 slot,u32 ep,u32 completion){(void)slot;(void)ep;if(completion!=1||!report.virt)return;input_keyboard((const u8*)report.virt,8);}
