#ifndef LONGOS_XHCI_CONTEXT_H
#define LONGOS_XHCI_CONTEXT_H
#include "types.h"
#include "xhci_dma.h"
#include "xhci_trb.h"
#include "xhci_hw.h"
typedef struct{u32 d[8];}xhci_slot_context_t;
typedef struct{u32 d[8];}xhci_ep_context_t;
typedef struct{xhci_slot_context_t slot;xhci_ep_context_t ep[31];}xhci_device_context_t;
typedef struct{
 xhci_dma_t dcbaa,devctx,inputctx,cmdring,ep_ring;
 xhci_ring_t command,endpoint;
 u8 slot_id,address,speed,port;bool addressed,configured;
}xhci_device_state_t;
bool xhci_context_init(xhci_device_state_t*s);
bool xhci_controller_context(xhci_device_state_t*s,xhci_hw_t*h);
#define XHCI_CTX_SLOTS 8
bool xhci_context_prepare_address(xhci_device_state_t*,xhci_hw_t*,u8,u8,u8,u16);
bool xhci_context_prepare_endpoint(xhci_device_state_t*,xhci_hw_t*,u8,u16,u8,bool);
bool xhci_context_begin_config(xhci_device_state_t*,xhci_hw_t*,u8);
bool xhci_context_prepare_evaluate_ep0(xhci_device_state_t*,xhci_hw_t*,u8,u16);
bool xhci_context_add_endpoint(xhci_device_state_t*,xhci_hw_t*,u8,u64,u8,u16,u8);
/* s110: bulk endpoint with primary streams; sca_phys = stream
 * context array, max_pstreams = bMaxStreams encoding. */
bool xhci_context_add_endpoint_stream(xhci_device_state_t*,xhci_hw_t*,u8,u64,u8,u16,u8);
/* s113: EP Context DW4 = Average TRB Length | Max ESIT Payload<<16.
 * Periodic types (1 isoc OUT,3 intr OUT,5 isoc IN,7 intr IN) must
 * carry ESIT=mps; ESIT=0 is tolerated by QEMU but real Intel PCH
 * xHCI rejects Configure Endpoint (BT event ep, s111). */
static inline u32 xhci_ep_dw4(u8 ep_type,u16 mps){
 u32 avg=mps?mps:8;
 u32 esit=(ep_type==1||ep_type==3||ep_type==5||ep_type==7)?mps:0;
 return avg|(esit<<16);
}
/* s113: MaxPStreams encoding: primary stream array holds
 * 2^(v+1) entries (stream 0 unused); pick smallest v covering
 * nstreams usable streams (tags 1..nstreams). */
static inline u8 xhci_max_pstreams(u32 nstreams){
 u8 v=0; while(((u32)1<<(v+1))<nstreams+1 && v<15)v++; return v;
}
/* s113: SCA entry = ring dequeue | DCS(1) | SCT=1 primary TR (bits3:1). */
static inline u64 xhci_sca_entry(u64 ring_phys){return ring_phys|3ull;}
#endif /* LONGOS_XHCI_CONTEXT_H */
