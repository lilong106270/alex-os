#ifndef LONGOS_XHCI_USB_H
#define LONGOS_XHCI_USB_H
#include "types.h"
#include "device.h"

#define USB_DIR_OUT 0
#define USB_DIR_IN  1
#define USB_REQ_GET_DESCRIPTOR 6
#define USB_DESC_DEVICE 1
#define USB_DESC_CONFIG 2
#define USB_CLASS_HID 3
#define USB_SUBCLASS_BOOT 1
#define USB_PROTO_KBD 1
#define USB_PROTO_MOUSE 2

typedef struct {
    u8 address;
    u8 speed;
    u8 max_packet0;
    u8 configuration;
    bool configured;
} usb_device_t;

typedef struct {
    u8 bus,slot,port;
    u8 class_code,subclass,protocol;
    u8 interface_num;
    u8 ep_in,ep_out;
    u16 max_packet;
    u8 interval;
    bool keyboard,mouse;
} usb_hid_device_t;

bool xhci_usb_attach_controller(u64 mmio);
void xhci_usb_init(void);
bool xhci_usb_enumerate(void);
u32 xhci_usb_device_count(void);
const usb_device_t *xhci_usb_device(u32);
u32 xhci_hid_count(void);
const usb_hid_device_t *xhci_hid_device(u32);
#endif
