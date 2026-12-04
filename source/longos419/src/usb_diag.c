#include "usb_diag.h"
#include "serial.h"
extern void console_text(u64,u64,const char*,u32);
static u64 y=170;
static const char*name(usb_diag_stage_t s){switch(s){case USB_D_BOOT:return "BOOT";case USB_D_PCI:return "PCI";case USB_D_BAR:return "BAR";case USB_D_XHCI_MMIO:return "XHCI-MMIO";case USB_D_PORT:return "PORT";case USB_D_RESET:return "PORT-RESET";case USB_D_ENABLE_SLOT:return "ENABLE-SLOT";case USB_D_ADDRESS:return "ADDRESS";case USB_D_EP0:return "EP0";case USB_D_DEVICE_DESC:return "DEVICE-DESC";case USB_D_CONFIG_DESC:return "CONFIG-DESC";case USB_D_HID_DESC:return "HID-DESC";case USB_D_CONFIG_EP:return "CONFIG-EP";case USB_D_INTR_IN:return "HID-IN";case USB_D_KEY:return "KEY";case USB_D_MOUSE:return "MOUSE";case USB_D_WAIT:return "WAIT";default:return "FAIL";}}
void usb_diag_init(void){serial_init();y=170;usb_diag(USB_D_BOOT,true,0,0);}
void usb_diag(usb_diag_stage_t s,bool ok,u32 code,u64 value){serial_text("[USB ");serial_text(name(s));serial_text(ok?"] OK code=":"] FAIL code=");serial_hex32(code);serial_text(" value=0x");serial_hex64(value);serial_text("\r\n");char b[80];u32 i=0;const char*n=name(s);while(*n&&i<45)b[i++]=*n++;b[i++]=' ';b[i++]=ok?'O':'X';b[i++]='K';b[i]=0;console_text(30,y,b,ok?0x00aaff00:0x00ff4040);y+=15;if(y>600)y=170;}
void usb_diag_text(const char*s){serial_text("[USB] ");serial_text(s);serial_text("\r\n");}
