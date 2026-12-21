#ifndef LONGOS_USB_ENUM_H
#define LONGOS_USB_ENUM_H
#include "types.h"
#include "xhci_hw.h"
#include "xhci_control.h"
#include "usb_desc.h"
typedef struct {
    bool present,configured;
    u8 port,slot,address,configuration,iface,ep;
    u8 speed; /* s119: xHCI speed code (1 FS,2 LS,3 HS,4 SS) */
    bool keyboard,mouse;
    u16 vid,pid,max_packet,ep_packet;
    u8 interval;
    usb_device_desc_info_t device;
    usb_interface_info_t iface_info;
    usb_hid_info_t hid;
    usb_endpoint_info_t endpoint;
    u8 device_raw[18];
    u8 config_raw[512];
    u16 config_len;
} usb_enum_device_t;
bool usb_enum_init(xhci_hw_t*);
bool usb_enum_run_port(u8,usb_enum_device_t*);
/* s119: enumerate a hub-downstream device. root_port is the xHCI
 * root hub port the chain hangs off, route the route string,
 * tt_slot/tt_port the TT hub for FS/LS behind a HS hub (0 = none). */
bool usb_enum_run_downstream(u8 root_port,u32 route,u8 speed,
                             u8 tt_slot,u8 tt_port,usb_enum_device_t*d);
bool usb_enum_configure_hid(usb_enum_device_t*);
void usb_enum_on_transfer_event(const xhci_trb_t*);
#endif
