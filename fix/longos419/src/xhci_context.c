#include "xhci_context.h"
#include "xhci_dma.h"

static void put32(u8 *p,u32 v){*(u32*)p=v;}
static void put64(u8 *p,u64 v){put32(p,(u32)v);put32(p+4,(u32)(v>>32));}
static void zero_mem(void*p,u32 n){volatile u8*q=(volatile u8*)p;for(u32 i=0;i<n;i++)q[i]=0;}
static void copy_mem(void*d,const void*s,u32 n){volatile u8*q=(volatile u8*)d;const u8*r=(const u8*)s;for(u32 i=0;i<n;i++)q[i]=r[i];}

/* One output device context per slot (XHCI_CTX_SLOTS slots, 2048 bytes each:
   enough for 32 contexts of 64 bytes). The old code pointed every slot at a
   single shared context, so a second device overwrote the first. */
#define CTX_EACH 2048u

static u8 *dev_ctx(xhci_device_state_t*s,u8 slot){return (u8*)s->devctx.virt+(u32)(slot-1)*CTX_EACH;}
static u64 dev_ctx_phys(xhci_device_state_t*s,u8 slot){return s->devctx.phys+(u32)(slot-1)*CTX_EACH;}
static bool slot_ok(u8 slot){return slot>=1&&slot<=XHCI_CTX_SLOTS;}

bool xhci_context_init(xhci_device_state_t*s){
 if(!s)return false;
 s->dcbaa=xhci_dma_alloc(256*8,64);
 s->devctx=xhci_dma_alloc(CTX_EACH*XHCI_CTX_SLOTS,64);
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
 /* s113: scratchpad buffers (HCSPARAMS2). Real Intel PCH xHCI
  * requires them; QEMU reports 0 and masked the omission.
  * DCBAA[0] -> array of page pointers, each a 4K scratch page. */
 u32 hcs2=xhci_rd32(h->base,8);
 u32 nscratch=(((hcs2>>21)&0x1fu)<<5)|((hcs2>>27)&0x1fu);
 if(nscratch){
  if(nscratch>256)return false;
  xhci_dma_t arr=xhci_dma_alloc(nscratch*8,64);
  if(!arr.virt)return false;
  xhci_dma_zero(&arr);
  for(u32 i=0;i<nscratch;i++){
   xhci_dma_t pg=xhci_dma_alloc(4096,4096);
   if(!pg.virt)return false;
   xhci_dma_zero(&pg);
   put64((u8*)arr.virt+i*8,pg.phys);
  }
  put64((u8*)s->dcbaa.virt,arr.phys);
 }
 xhci_wr64((volatile u8*)h->op,XHCI_DCBAAP,s->dcbaa.phys);
 return true;
}

bool xhci_context_prepare_address(xhci_device_state_t*s,xhci_hw_t*h,u8 slot,u8 port,u8 speed,u16 ep0_mps){
 if(!s||!h||!s->inputctx.virt||!s->dcbaa.virt||!slot_ok(slot))return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *ic=(u8*)s->inputctx.virt;
 zero_mem(ic,4096);
 zero_mem(dev_ctx(s,slot),CTX_EACH);
 u8 *sc=ic+cs;
 u8 *ep0=sc+cs;
 /* Input Control Context: add flags (dword 1) = Slot + EP0. */
 put32(ic+4,(1u<<0)|(1u<<1));
 /* Slot Context: route string=0, speed, root hub port. */
 put32(sc+0,((u32)(speed&0xf)<<20)|(1u<<27)); /* s111: Context Entries=1 (EP0); real PCH xHCI rejects 0, QEMU tolerated it */
 put32(sc+4,((u32)port<<16));
 /* EP0 Context: error count=3, EP type control=4, max packet, dequeue ptr + DCS. */
 put32(ep0+4,((u32)3<<1)|((u32)4<<3)|((u32)ep0_mps<<16));
 put64(ep0+8,s->endpoint.phys|1ull);
 put32(ep0+16,8); /* average TRB length */
 put64((u8*)s->dcbaa.virt+(u32)slot*8,dev_ctx_phys(s,slot));
 s->slot_id=slot;s->speed=speed;s->port=port;s->addressed=false;s->configured=false;
 s->speed_of[slot]=speed; /* s118 per-slot */
 return true;
}

/* s119: like prepare_address but Slot Context carries the route
 * string (DW0 bits 19:0) and, for FS/LS behind a HS hub, the TT
 * Hub Slot ID (DW2 bits 7:0) + TT Port Number (DW2 bits 15:8)
 * so the HC issues split transactions through the hub's TT. */
bool xhci_context_prepare_address2(xhci_device_state_t*s,xhci_hw_t*h,u8 slot,u8 root_port,u32 route,u8 speed,u16 ep0_mps,u8 tt_slot,u8 tt_port){
 if(!xhci_context_prepare_address(s,h,slot,root_port,speed,ep0_mps))return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *sc=(u8*)s->inputctx.virt+cs;
 u32 dw0=*(u32*)(sc+0);
 put32(sc+0,(dw0&~0xFFFFFu)|(route&0xFFFFFu));
 if(tt_slot)put32(sc+8,xhci_tt_dw2(tt_slot,tt_port)); /* s120 */
 return true;
}

/* s119: Evaluate Context input for hub slots: copy the output slot
 * context, set Hub (DW0 bit26) / MTT (bit25), Number of Ports
 * (DW1 bits 31:24), TT Think Time (DW2 bits 17:16). */
bool xhci_context_prepare_evaluate_hub(xhci_device_state_t*s,xhci_hw_t*h,u8 slot,u8 nports,u8 ttt,bool mtt){
 if(!s||!h||!s->inputctx.virt||!slot_ok(slot))return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *ic=(u8*)s->inputctx.virt;
 zero_mem(ic,4096);
 put32(ic+4,(1u<<0)); /* add slot context only */
 u8 *sc=ic+cs;
 copy_mem(sc,dev_ctx(s,slot),cs);
 u32 dw0=*(u32*)(sc+0);
 put32(sc+0,dw0|(1u<<26)|(mtt?(1u<<25):0));
 u32 dw1=*(u32*)(sc+4);
 put32(sc+4,(dw1&0x00FFFFFFu)|((u32)nports<<24));
 u32 dw2=*(u32*)(sc+8);
 put32(sc+8,(dw2&~(3u<<16))|(((u32)ttt&3u)<<16));
 return true;
}

/* s111: Evaluate Context input for EP0 Max Packet Size correction after the
   device descriptor reveals bMaxPacketSize0. */
bool xhci_context_prepare_evaluate_ep0(xhci_device_state_t*s,xhci_hw_t*h,u8 slot,u16 ep0_mps){
 if(!s||!h||!s->inputctx.virt||!slot_ok(slot))return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *ic=(u8*)s->inputctx.virt;
 zero_mem(ic,4096);
 put32(ic+4,(1u<<1)); /* add EP0 only */
 u8 *ep0=ic+cs+cs;
 copy_mem(ep0,dev_ctx(s,slot)+cs,cs);
 u32 d1=*(u32*)(ep0+4);
 put32(ep0+4,(d1&0x0000ffffu)|((u32)ep0_mps<<16));
 return true;
}

/* Begin a Configure Endpoint input context for `slot`: fresh input context
   with the slot context copied from that slot's OUTPUT context (the spec
   requires the input slot context to match the current device state). */
bool xhci_context_begin_config(xhci_device_state_t*s,xhci_hw_t*h,u8 slot){
 if(!s||!h||!s->inputctx.virt||!slot_ok(slot))return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *ic=(u8*)s->inputctx.virt;
 zero_mem(ic,4096);
 copy_mem(ic+cs,dev_ctx(s,slot),cs);
 put32(ic+4,(1u<<0)); /* add slot context */
 s->cfg_slot=slot; /* s118: add_endpoint reads this slot's speed */
 return true;
}

/* Add one endpoint to the input context begun by xhci_context_begin_config.
   ep_type uses the xHCI encoding: 2=bulk OUT, 6=bulk IN, 3=interrupt OUT,
   7=interrupt IN. ring_phys is the endpoint's OWN transfer ring (the old
   code pointed every endpoint at one shared ring, which never worked for
   more than EP0). */
bool xhci_context_add_endpoint(xhci_device_state_t*s,xhci_hw_t*h,u8 dci,u64 ring_phys,u8 ep_type,u16 mps,u8 interval){
 if(!s||!h||!s->inputctx.virt||dci<2||dci>31||!ring_phys)return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *ic=(u8*)s->inputctx.virt;
 /* s112: Slot Context Entries must cover the highest DCI added. */
 { u32 *sc0=(u32*)(ic+cs); u32 ent=(*sc0>>27)&0x1f; if(ent<dci)*sc0=(*sc0&~(0x1fu<<27))|((u32)dci<<27); }
 u8 *epc=ic+cs+(u32)dci*cs;
 zero_mem(epc,cs);
 u32 *add=(u32*)(ic+4); *add|=(1u<<dci);
 /* s118: encode from the configured slot's own speed. */
 u8 spd=(s->cfg_slot>=1&&s->cfg_slot<=8&&s->speed_of[s->cfg_slot])
        ?s->speed_of[s->cfg_slot]:s->speed;
 u8 iv=xhci_ep_interval(spd,interval);
 put32(epc+0,(u32)iv<<16);
 put32(epc+4,((u32)3<<1)|((u32)ep_type<<3)|((u32)mps<<16));
 put64(epc+8,ring_phys|1ull);
 put32(epc+16,xhci_ep_dw4(ep_type,mps)); /* s113 ESIT */
 return true;
}

bool xhci_context_add_endpoint_stream(xhci_device_state_t*s,xhci_hw_t*h,u8 dci,u64 sca_phys,u8 ep_type,u16 mps,u8 max_pstreams){
 if(!s||!h||!s->inputctx.virt||dci<2||dci>31||!sca_phys)return false;
 u32 cs=h->context_size? h->context_size:32;
 u8 *ic=(u8*)s->inputctx.virt;
 { u32 *sc0=(u32*)(ic+cs); u32 ent=(*sc0>>27)&0x1f; if(ent<dci)*sc0=(*sc0&~(0x1fu<<27))|((u32)dci<<27); }
 u8 *epc=ic+cs+(u32)dci*cs;
 zero_mem(epc,cs);
 u32 *add=(u32*)(ic+4); *add|=(1u<<dci);
 /* dword0: MaxPStreams bits14:10, LSA bit15 */
 put32(epc+0,((u32)(max_pstreams&0x1f)<<10)|(1u<<15));
 put32(epc+4,((u32)3<<1)|((u32)ep_type<<3)|((u32)mps<<16));
 /* TR dequeue = SCA base, SCT=1 (primary stream context array) */
 put64(epc+8,sca_phys|(1ull<<1));
 put32(epc+16,xhci_ep_dw4(ep_type,mps));
 return true;
}

/* Legacy single-endpoint helper kept for signature compatibility. */
bool xhci_context_prepare_endpoint(xhci_device_state_t*s,xhci_hw_t*h,u8 ep,u16 mps,u8 interval,bool in){
 (void)s;(void)h;(void)ep;(void)mps;(void)interval;(void)in;
 return false;
}
