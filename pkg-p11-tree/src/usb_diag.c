#include "usb_diag.h"
#include "serial.h"
/* Release gate (2026-11-08, user-spotted in the demo-p10 screens):
   usb_diag() used to draw every stage line straight into the
   framebuffer at x=30 (y from 170, +15 per line, wrapping back to
   170 and overwriting forever, never erased), bypassing the WM.
   Every USB keyboard / mouse event added a permanent "KEY OK" /
   "MOUSE OK" line down the left edge of release screens (the USB
   paths stay live on the desktop, unlike the boot-stage lines).
   Same pattern as the D36 gate in usb36_diag.c: the overlay is
   OFF in release builds, the serial output below is byte-for-byte
   unchanged, and the symbols / callers are untouched. Set to 1 to
   revive the on-screen overlay for a USB debugging session. */
#define USB_DIAG_OVERLAY 0
extern void console_text(u64,u64,const char*,u32);
static u64 y=170;
static const char*name(usb_diag_stage_t s){switch(s){case USB_D_BOOT:return "BOOT";case USB_D_PCI:return "PCI";case USB_D_BAR:return "BAR";case USB_D_XHCI_MMIO:return "XHCI-MMIO";case USB_D_PORT:return "PORT";case USB_D_RESET:return "PORT-RESET";case USB_D_ENABLE_SLOT:return "ENABLE-SLOT";case USB_D_ADDRESS:return "ADDRESS";case USB_D_EP0:return "EP0";case USB_D_DEVICE_DESC:return "DEVICE-DESC";case USB_D_CONFIG_DESC:return "CONFIG-DESC";case USB_D_HID_DESC:return "HID-DESC";case USB_D_CONFIG_EP:return "CONFIG-EP";case USB_D_INTR_IN:return "HID-IN";case USB_D_KEY:return "KEY";case USB_D_MOUSE:return "MOUSE";case USB_D_WAIT:return "WAIT";default:return "FAIL";}}
void usb_diag_init(void){serial_init();if(USB_DIAG_OVERLAY)y=170;usb_diag(USB_D_BOOT,true,0,0);}
void usb_diag(usb_diag_stage_t s,bool ok,u32 code,u64 value){serial_text("[USB ");serial_text(name(s));serial_text(ok?"] OK code=":"] FAIL code=");serial_hex32(code);serial_text(" value=0x");serial_hex64(value);serial_text("\r\n");if(USB_DIAG_OVERLAY){char b[80];u32 i=0;const char*n=name(s);while(*n&&i<45)b[i++]=*n++;b[i++]=' ';b[i++]=ok?'O':'X';b[i++]='K';b[i]=0;console_text(30,y,b,ok?0x00aaff00:0x00ff4040);y+=15;if(y>600)y=170;}}
void usb_diag_text(const char*s){serial_text("[USB] ");serial_text(s);serial_text("\r\n");}
