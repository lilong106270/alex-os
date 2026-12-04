#include "xhci_event.h"
#include "xhci_dma.h"

typedef struct { u64 base; u32 size; u32 rsvd; } erst_entry_t;
static xhci_dma_t erst_mem;

bool xhci_event_init(xhci_event_ring_t*e,xhci_hw_t*h,xhci_event_cb_t cb){
    if(!e||!h)return false;
    e->ring_mem=xhci_dma_alloc(4096,64);
    erst_mem=xhci_dma_alloc(16,64);
    if(!e->ring_mem.virt||!erst_mem.virt)return false;
    xhci_dma_zero(&e->ring_mem);xhci_dma_zero(&erst_mem);
    /* Event Rings are not Transfer/Command Rings: no Link TRB is placed here. */
    e->ring.trbs=(xhci_trb_t*)e->ring_mem.virt;
    e->ring.phys=e->ring_mem.phys;
    e->ring.count=256;
    e->ring.enqueue=0;
    e->ring.cycle=1;
    e->cycle=1;e->dequeue=0;e->callback=cb;
    erst_entry_t*t=(erst_entry_t*)erst_mem.virt;
    t[0].base=e->ring_mem.phys;t[0].size=256;
    e->erst_phys=erst_mem.phys;e->erst_size=1;
    volatile u8*ir=h->runtime+0x20; /* interrupter 0 */
    xhci_wr32(ir,XHCI_INTR_ERSTSZ,1);
    xhci_wr64(ir,XHCI_INTR_ERSTBA,e->erst_phys);
    xhci_wr64(ir,XHCI_INTR_ERDP,e->ring_mem.phys);
    xhci_wr32(ir,XHCI_INTR_IMAN,XHCI_IMAN_IE);
    return true;
}
void xhci_event_poll(xhci_event_ring_t*e,xhci_hw_t*h){
    if(!e||!h||!e->ring.trbs)return;
    for(u32 n=0;n<32;n++){
        xhci_trb_t*t=&e->ring.trbs[e->dequeue];
        if((t->d3&TRB_C)!=e->cycle)break;
        if(e->callback)e->callback(t);
        e->dequeue++;
        if(e->dequeue>=e->ring.count){e->dequeue=0;e->cycle^=1;}
    }
    volatile u8*ir=h->runtime+0x20;
    u64 p=e->ring_mem.phys+(u64)e->dequeue*sizeof(xhci_trb_t);
    xhci_wr64(ir,XHCI_INTR_ERDP,p);
    xhci_wr32(ir,XHCI_INTR_IMAN,XHCI_IMAN_IP|XHCI_IMAN_IE);
}
