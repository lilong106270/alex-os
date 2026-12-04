#pragma once
#include "types.h"
typedef enum { USB_D_BOOT=1,USB_D_PCI=2,USB_D_BAR=3,USB_D_XHCI_MMIO=4,USB_D_PORT=5,USB_D_RESET=6,USB_D_ENABLE_SLOT=7,USB_D_ADDRESS=8,USB_D_EP0=9,USB_D_DEVICE_DESC=10,USB_D_CONFIG_DESC=11,USB_D_HID_DESC=12,USB_D_CONFIG_EP=13,USB_D_INTR_IN=14,USB_D_KEY=15,USB_D_MOUSE=16,USB_D_WAIT=0xfe,USB_D_FAIL=0xff } usb_diag_stage_t;
void usb_diag_init(void);
void usb_diag(usb_diag_stage_t stage,bool ok,u32 code,u64 value);
void usb_diag_text(const char*s);
