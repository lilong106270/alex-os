#include "usb_control.h"
static void z(usb_setup_t*s){for(u32 i=0;i<8;i++)((u8*)s)[i]=0;}
void usb_setup_get_device(usb_setup_t*s,u16 len,u16 idx){z(s);s->bmRequestType=0x80;s->bRequest=6;s->wValueLo=1;s->wValueHi=0;s->wIndexLo=(u8)idx;s->wLengthLo=(u8)len;s->wLengthHi=(u8)(len>>8);}
void usb_setup_get_config(usb_setup_t*s,u16 len,u16 idx){z(s);s->bmRequestType=0x80;s->bRequest=6;s->wValueLo=2;s->wIndexLo=(u8)idx;s->wLengthLo=(u8)len;s->wLengthHi=(u8)(len>>8);}
void usb_setup_set_config(usb_setup_t*s,u8 c){z(s);s->bmRequestType=0;s->bRequest=9;s->wValueLo=c;}
void usb_setup_set_protocol(usb_setup_t*s,u8 iface,u8 p){z(s);s->bmRequestType=0x21;s->bRequest=0x0b;s->wValueLo=p;s->wIndexLo=iface;}
