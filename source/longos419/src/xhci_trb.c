#include "xhci_trb.h"
void xhci_ring_init(xhci_ring_t*r,void*m,u64 p,u32 n){r->trbs=(xhci_trb_t*)m;r->phys=p;r->count=n;r->enqueue=0;r->cycle=1;for(u32 i=0;i<n;i++)r->trbs[i]=(xhci_trb_t){0};}
bool xhci_ring_push(xhci_ring_t*r,const xhci_trb_t*t){if(!r||!t||!r->trbs||r->count<2)return false;u32 lim=r->count-1;if(r->enqueue>=lim)r->enqueue=0;r->trbs[r->enqueue]=*t;r->trbs[r->enqueue].d3=(r->trbs[r->enqueue].d3&~TRB_C)|r->cycle;r->enqueue++;return true;}
void xhci_ring_link(xhci_ring_t*r){if(!r||!r->trbs||r->count<2)return;u32 i=r->count-1;u64 p=r->phys;r->trbs[i].d0=(u32)p;r->trbs[i].d1=(u32)(p>>32);r->trbs[i].d2=0;r->trbs[i].d3=(TRB_LINK<<10)|TRB_C|TRB_ENT|(1u<<1);}
