#ifndef LONGOS_XHCI_TRB_H
#define LONGOS_XHCI_TRB_H
#include "types.h"
typedef struct{u32 d0,d1,d2,d3;}xhci_trb_t;
typedef struct{xhci_trb_t*trbs;u64 phys;u32 count,enqueue;u8 cycle;}xhci_ring_t;
enum{TRB_NORMAL=1,TRB_SETUP=2,TRB_DATA=3,TRB_STATUS=4,TRB_LINK=6,TRB_ENABLE_SLOT=9,TRB_ADDRESS_DEVICE=11,TRB_CONFIGURE_EP=12,TRB_TRANSFER_EVENT=32,TRB_CMD_COMPLETION=33};
#define TRB_C 1u
#define TRB_ENT (1u<<1)
#define TRB_IOC (1u<<5)
void xhci_ring_init(xhci_ring_t*r,void*m,u64 p,u32 n);bool xhci_ring_push(xhci_ring_t*r,const xhci_trb_t*t);void xhci_ring_link(xhci_ring_t*r);
#endif
