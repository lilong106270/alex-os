#ifndef LONGOS_XHCI_HID3_H
#define LONGOS_XHCI_HID3_H
#include "types.h"
#include "xhci_hw.h"
#include "xhci_event.h"
#include "xhci_cmd.h"
#include "xhci_context.h"
#include "usb_desc.h"
#include "hid_tablet.h"
typedef struct {bool valid;u8 slot,ep,iface;u16 max_packet;u8 interval;bool keyboard,mouse,tablet;bool bulk;bool bt_evt;bool isoc;volatile u32 xcount;u16 stream_id;u32 trb_len;volatile bool xdone;u32 xcc,xresid;u8*report;u64 report_phys;xhci_ring_t ring;xhci_dma_t ring_mem;hid_tablet_map_t tabmap;} xhci_hid3_ep_t;
bool xhci_hid3_init(u64 mmio);
bool xhci_hid3_configure_boot(u8 slot,u8 ep,u16 mps,u8 interval,bool keyboard,bool mouse);
bool xhci_hid3_configure_tablet(u8 slot,u8 ep,u16 mps,u8 interval,const hid_tablet_map_t* map);
bool xhci_hid3_submit(xhci_hid3_ep_t*);
void xhci_hid3_poll(void);
/* 3.7 integration: real USB enumeration uses this same Event Ring. */
bool xhci_hid3_enumerate_and_configure(void);
bool xhci_hid3_enable_slot(u8*slot);
bool xhci_hid3_prepare_address(u8 slot,u8 port,u8 speed,u16 ep0_mps);
/* s119: hub-downstream addressing (route string + TT) and hub
 * slot marking via Evaluate Context. */
bool xhci_hid3_prepare_address2(u8 slot,u8 root_port,u32 route,u8 speed,u16 ep0_mps,u8 tt_slot,u8 tt_port);
bool xhci_hid3_evaluate_hub(u8 slot,u8 nports,u8 ttt,bool mtt);
bool xhci_hid3_evaluate_ep0_mps(u8 slot,u16 ep0_mps);
bool xhci_hid3_control(u8 slot,u8 bm,u8 req,u16 value,u16 index,void*buf,u16 len,bool in);
/* O3: bulk endpoints (USB mass storage). ep_addr is the bEndpointAddress byte. */
int  xhci_hid3_add_bulk(u8 slot,u8 ep_addr,u16 mps,bool in);
/* s110: bulk endpoint with primary streams (UAS data/status
 * pipes); transfers carry stream_id in the TRB. */
int  xhci_hid3_add_bulk_stream(u8 slot,u8 ep_addr,u16 mps,bool in,u16 stream_id);
/* s113: one bulk endpoint with nstreams primary streams (tags
 * 1..nstreams), each stream its own transfer ring + ep slot;
 * idx_out[tag-1] receives the ep index. Returns nstreams or -1. */
int  xhci_hid3_add_bulk_streams(u8 slot,u8 ep_addr,u16 mps,bool in,u32 nstreams,int*idx_out);
bool xhci_hid3_bulk_xfer(int idx,void*buf,u32 len,u32*actual);
/* s100: async bulk-IN arm/status for CDC-ECM RX (single armed
 * transfer, harvested by polling; cc 13 short packet is a
 * normal frame end). status: -1 pending, else completion code. */
bool xhci_hid3_bulk_arm(int idx,void*buf,u32 len);
int  xhci_hid3_bulk_status(int idx,u32*resid);
/* O30: generic interrupt-IN endpoint (Bluetooth HCI events). The TRB
 * length is buf_len (events can exceed the endpoint's max packet). */
int  xhci_hid3_add_interrupt(u8 slot,u8 ep_addr,u16 mps,u8 interval,void*buf,u32 buf_len);
bool xhci_hid3_intr_arm(int idx);
void xhci_hid3_ep_ctx_dump(int idx); /* s113 diag */
u32 xhci_hid3_portsc(u32 port);
int  xhci_hid3_intr_status(int idx,u32*resid);   /* -1 pending, else completion code */
bool xhci_hid3_intr_redoorbell(int idx);          /* s115 BT variant */
bool xhci_hid3_intr_stop_rearm(int idx);          /* s115 BT variant */
bool xhci_hid3_intr_reconfigure(int idx,u8 interval,u8 cerr); /* s115 */
bool xhci_hid3_intr_reconfigure_raw(int idx,u8 raw_iv,u8 cerr); /* s118 */
/* s110: isochronous endpoints (USB audio). add returns ep index;
 * isoc_xfer submits len bytes in pkt-sized Isoch TRBs (SIA) and
 * returns the completion-event count. */
int  xhci_hid3_add_isoc(u8 slot,u8 ep_addr,u16 mps,u8 interval,bool in);
u32  xhci_hid3_isoc_xfer(int idx,void*buf,u32 len,u32 pkt);
bool xhci_summary(char *buf, u32 cap);   /* O29: System Monitor line */
#endif
