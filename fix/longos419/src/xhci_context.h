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
#endif
#define XHCI_CTX_SLOTS 8
bool xhci_context_prepare_address(xhci_device_state_t*,xhci_hw_t*,u8,u8,u8,u16);
bool xhci_context_prepare_endpoint(xhci_device_state_t*,xhci_hw_t*,u8,u16,u8,bool);
bool xhci_context_begin_config(xhci_device_state_t*,xhci_hw_t*,u8);
bool xhci_context_prepare_evaluate_ep0(xhci_device_state_t*,xhci_hw_t*,u8,u16);
bool xhci_context_add_endpoint(xhci_device_state_t*,xhci_hw_t*,u8,u64,u8,u16,u8);
/* s110: bulk endpoint with primary streams; sca_phys = stream
 * context array, max_pstreams = bMaxStreams encoding. */
bool xhci_context_add_endpoint_stream(xhci_device_state_t*,xhci_hw_t*,u8,u64,u8,u16,u8);
