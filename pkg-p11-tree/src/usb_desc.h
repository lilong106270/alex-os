#ifndef LONGOS_USB_DESC_H
#define LONGOS_USB_DESC_H
#include "types.h"
#define USB_DT_DEVICE 1
#define USB_DT_CONFIG 2
#define USB_DT_INTERFACE 4
#define USB_DT_ENDPOINT 5
#define USB_DT_HID 0x21
#define USB_CLASS_HID 3
#define USB_SUBCLASS_BOOT 1
#define USB_PROTO_KEYBOARD 1
#define USB_PROTO_MOUSE 2
#define USB_EP_IN 0x80
typedef struct {u8 vid_lo,vid_hi,pid_lo,pid_hi;u8 address,max_packet0,configuration;} usb_device_desc_info_t;
typedef struct {u8 number,alt,class_code,subclass,protocol,ep_count;} usb_interface_info_t;
typedef struct {u8 address,attributes,interval;u16 max_packet;} usb_endpoint_info_t;
typedef struct {u16 hid_version;u8 country,num_desc,report_type;u16 report_len;} usb_hid_info_t;
bool usb_parse_device(const u8*,u32,usb_device_desc_info_t*);
bool usb_parse_config(const u8*,u32,usb_interface_info_t*,usb_hid_info_t*,usb_endpoint_info_t*,u32*);
bool usb_parse_bulk_eps(const u8*,u32,usb_endpoint_info_t*,usb_endpoint_info_t*);
#endif
