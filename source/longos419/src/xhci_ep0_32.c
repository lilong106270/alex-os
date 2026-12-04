#include "xhci_ep0_32.h"
#include "xhci_event_dispatch.h"
static xhci_ep0_32_t *active;
void xhci_ep0_32_init(xhci_ep0_32_t*e,u8*buf,u32 len){e->dma=buf;e->len=len;e->slot=0;e->ep=1;e->in=false;xhci_completion_reset(&e->wait);active=e;xhci_event_dispatch_set_xfer(xhci_ep0_32_event);}
void xhci_ep0_32_event(u32 cc,u32 slot,u32 ep,u64 ptr,u32 residual){
    if(!active)return;
    active->slot=slot;active->ep=ep;
    xhci_completion_signal(&active->wait,cc,slot,ep,ptr,residual);
}
bool xhci_ep0_32_wait(u32 spins){return active?xhci_completion_wait(&active->wait,spins):false;}
