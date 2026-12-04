#include "xhci_context.h"
#include "xhci_dma.h"

static void put32(u8 *p,u32 v){*(u32*)p=v;}
static void put64(u8 *p,u64 v){put32(p,(u32)v);put32(p+4,(u32)(v>>32));}

bool xhci_context_init(xhci_device_state_t*s){
 if(!s)return false;
 s->dcbaa=xhci_dma_alloc(256*8,64);
 s->devctx=xhci_dma_alloc(2048,64);
 s->inputctx=xhci_dma_alloc(4096,64);
 s->cmdring=xhci_dma_alloc(4096,64);
 s->ep_ring=xhci_dma_alloc(4096,64);
 if(!s->dcbaa.virt||!s->devctx.virt||!s->inputctx.virt||!s->cmdring.virt||!s->ep_ring.virt)return false;
 xhci_dma_zero(&s->dcbaa);xhci_dma_zero(&s->devctx);xhci_dma_zero(&s->inputctx);
 xhci_dma_zero(&s->cmdring);xhci_dma_zero(&s->ep_ring);
 xhci_ring_init(&s->command,s->cmdring.virt,s->cmdring.phys,256);
 xhci_ring_init(&s->endpoint,s->ep_ring.virt,s->ep_ring.phys,256);
 xhci_ring_link(&s->command);xhci_ring_link(&s->endpoint);
 s->slot_id=0;s->address=0;s->speed=0;s->port=0;s->addressed=false;s->configured=false;return true;
}

bool xhci_controller_context(xhci_device_state_t*s,xhci_hw_t*h){
 if(!s||!h||!s->dcbaa.virt)return false;
 xhci_wr64((volatile u8*)h->op,XHCI_DCBAAP,s->dcbaa.phys);
 return true;
}

bool xhci_context_prepare_address(xhci_device_state_t*s,xhci_hw_t*h,u8 slot,u8 port,u8 speed,u16 ep0_mps){
 if(!s||!h||!s->inputctx.virt||!s->dcbaa.virt||!slot)return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *ic=(u8*)s->inputctx.virt;
 u8 *sc=ic+cs;
 u8 *ep0=sc+cs;
 /* Input Control Context: drop/context add flags. Add Slot + EP0. */
 put32(ic+4,(1u<<0)|(1u<<1));
 /* Slot Context: route string=0, speed, root hub port. */
 put32(sc+0,((u32)(speed&0xf)<<20));
 put32(sc+4,((u32)port<<16));
 /* EP0 Context: error count=3, EP type control=4, max packet, dequeue ptr + DCS. */
 put32(ep0+4,((u32)3<<1)|((u32)4<<3)|((u32)ep0_mps<<16));
 put64(ep0+8,s->endpoint.phys|1ull);
 put32(ep0+16,8); /* average TRB length */
 /* Device Context Array slot entry points at device context. */
 put64((u8*)s->dcbaa.virt+(u32)slot*8,s->devctx.phys);
 s->slot_id=slot;s->speed=speed;s->port=port;s->addressed=false;s->configured=false;
 return true;
}

bool xhci_context_prepare_endpoint(xhci_device_state_t*s,xhci_hw_t*h,u8 ep,u16 mps,u8 interval,bool in){
 if(!s||!h||!s->inputctx.virt||ep==0||ep>31)return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *ic=(u8*)s->inputctx.virt;
 u8 *epc=ic+cs+(u32)ep*cs;
 /* Configure Endpoint input context must retain Slot Context and add the new DCI. */
 u32 *dw=(u32*)ic;dw[0]|=(1u<<0)|(1u<<ep);
 /* xHCI Interval is an exponent. For LS/FS interrupt endpoints USB bInterval is ms;
    for HS/SS it is already the USB exponent. */
 u8 iv=0;
 if(interval){
   if(s->speed<=2){
     u32 u=(u32)interval*8u;
     iv=0; while((1u<<iv)<u && iv<15)iv++;
   }else{
     iv=interval; if(iv>15)iv=15;
   }
 }
 put32(epc+0,(u32)iv<<16);
 /* EP Type 7 = interrupt IN, 3 = interrupt OUT. */
 put32(epc+4,((u32)3<<1)|((in?7u:3u)<<3)|((u32)mps<<16));
 put64(epc+8,s->endpoint.phys|1ull);
 put32(epc+16,mps?mps:8);
 return true;
}
