#ifndef LONGOS_XHCI_HID3_H
#define LONGOS_XHCI_HID3_H
#include "types.h"
#include "xhci_hw.h"
#include "xhci_event.h"
#include "xhci_cmd.h"
#include "xhci_context.h"
#include "usb_desc.h"
typedef struct {bool valid;u8 slot,ep,iface;u16 max_packet;u8 interval;bool keyboard,mouse;u8*report;u64 report_phys;xhci_ring_t ring;xhci_dma_t ring_mem;} xhci_hid3_ep_t;
bool xhci_hid3_init(u64 mmio);
bool xhci_hid3_configure_boot(u8 slot,u8 ep,u16 mps,u8 interval,bool keyboard,bool mouse);
bool xhci_hid3_submit(xhci_hid3_ep_t*);
void xhci_hid3_poll(void);
/* 3.7 integration: real USB enumeration uses this same Event Ring. */
bool xhci_hid3_enumerate_and_configure(void);
bool xhci_hid3_prepare_address(u8 slot,u8 port,u8 speed,u16 ep0_mps);
bool xhci_hid3_control(u8 slot,u8 bm,u8 req,u16 value,u16 index,void*buf,u16 len,bool in);
#endif
