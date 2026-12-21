#include "xhci_cmd.h"
#include "xhci_dma.h"
#include "serial.h"
static u32 typ(const xhci_trb_t*t){return (t->d3>>10)&0x3f;}
static xhci_event_ring_t *g_er; static xhci_hw_t *g_hw;
bool xhci_cmd_init(xhci_cmd_t*c,xhci_hw_t*h){
 if(!c||!h)return false;
 c->ring_mem=xhci_dma_alloc(4096,64);if(!c->ring_mem.virt)return false;
 xhci_dma_zero(&c->ring_mem);xhci_ring_init(&c->ring,c->ring_mem.virt,c->ring_mem.phys,256);xhci_ring_link(&c->ring);
 xhci_wr64(h->op,XHCI_CRCR,c->ring_mem.phys|1);
 c->complete=false;c->last_type=0;c->last_cc=0;c->last_slot=0;return true;
}
bool xhci_cmd_submit(xhci_cmd_t*c,xhci_hw_t*h,const xhci_trb_t*t){
 if(!c||!h||!t)return false;
 c->complete=false;c->last_type=typ(t);
 bool ok=xhci_ring_push(&c->ring,t); if(ok && h->db) xhci_wr32(h->db,0,0); return ok;
}
bool xhci_cmd_enable_slot(xhci_cmd_t*c,xhci_hw_t*h,u8*slot){
 c->last_slot=0; /* s110: stale slot id made every device slot 1 */
 xhci_trb_t t={0};t.d3=TRB_ENABLE_SLOT<<10;
 if(!xhci_cmd_submit(c,h,&t))return false;
 /* Completion is consumed by the Event Ring callback in the real interrupt path. */
 for(u32 i=0;i<1000000 && c->last_slot==0;i++){ if(g_er) xhci_event_poll(g_er,h); __asm__ volatile("pause"); }
 if(c->last_slot==0){
   serial_text("[XHCI] enable slot timeout: complete=");serial_hex32(c->complete?1:0);
   serial_text(" cc=");serial_hex32(c->last_cc);
   serial_text(" usbsts=");serial_hex32(xhci_rd32(h->op,0x04));
   if(g_er){xhci_trb_t*t=&g_er->ring.trbs[0];serial_text(" ev0 d3=");serial_hex32(t->d3);serial_text(" d2=");serial_hex32(t->d2);}
   serial_text("\r\n");
   return false;
 }
 *slot=c->last_slot;return true;
}
bool xhci_cmd_address_device(xhci_cmd_t*c,xhci_hw_t*h,xhci_device_state_t*s,bool bsr){
 if(!c||!h||!s||!s->slot_id)return false;
 xhci_trb_t t={0};t.d0=(u32)s->inputctx.phys;t.d1=(u32)(s->inputctx.phys>>32);
 t.d3=(TRB_ADDRESS_DEVICE<<10)|((u32)s->slot_id<<24)|(bsr?1u<<9:0);
 bool ok=xhci_cmd_submit(c,h,&t);
 if(!ok)return false;
 for(u32 i=0;i<1000000 && !c->complete;i++){if(g_er)xhci_event_poll(g_er,h);__asm__ volatile("pause");}
 return c->complete && c->last_cc==1;
}

#include "xhci_event_dispatch.h"
static xhci_completion_t g_cmd_wait;
static volatile u32 g_cmd_slot;
void xhci_cmd_event_complete(u32 cc,u32 slot,u64 cmd_ptr){
    g_cmd_slot=slot;
    xhci_completion_signal(&g_cmd_wait,cc,slot,0,cmd_ptr,0);
}
void xhci_cmd_wait_init(void){ xhci_completion_reset(&g_cmd_wait); xhci_event_dispatch_set_cmd(xhci_cmd_event_complete); }
bool xhci_cmd_wait_result(u32 spins,u32*slot){ bool ok=xhci_completion_wait(&g_cmd_wait,spins); if(slot)*slot=g_cmd_slot; return ok; }

void xhci_cmd_bind_events(xhci_cmd_t*c,xhci_event_ring_t*e,xhci_hw_t*h){(void)c;g_er=e;g_hw=h;}
