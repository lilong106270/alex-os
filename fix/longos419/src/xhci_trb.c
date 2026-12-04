#include "xhci_trb.h"
void xhci_ring_init(xhci_ring_t*r,void*m,u64 p,u32 n){r->trbs=(xhci_trb_t*)m;r->phys=p;r->count=n;r->enqueue=0;r->cycle=1;for(u32 i=0;i<n;i++)r->trbs[i]=(xhci_trb_t){0};}
bool xhci_ring_push(xhci_ring_t*r,const xhci_trb_t*t){
 if(!r||!t||!r->trbs||r->count<2)return false;
 /* The last slot holds the Link TRB. When the producer reaches it, stamp the
    Link with the CURRENT cycle so the controller follows it, wrap, and flip
    the producer cycle. The old code wrapped without flipping, so any ring
    stalled permanently after its first 255 TRBs. */
 if(r->enqueue>=r->count-1){
   r->trbs[r->count-1].d3=(r->trbs[r->count-1].d3&~TRB_C)|(r->cycle?TRB_C:0);
   r->enqueue=0;r->cycle^=1;
 }
 r->trbs[r->enqueue]=*t;
 r->trbs[r->enqueue].d3=(r->trbs[r->enqueue].d3&~TRB_C)|(r->cycle?TRB_C:0);
 r->enqueue++;
 return true;
}
void xhci_ring_link(xhci_ring_t*r){if(!r||!r->trbs||r->count<2)return;u32 i=r->count-1;u64 p=r->phys;r->trbs[i].d0=(u32)p;r->trbs[i].d1=(u32)(p>>32);r->trbs[i].d2=0;r->trbs[i].d3=(TRB_LINK<<10)|TRB_C|TRB_ENT|(1u<<1);}
