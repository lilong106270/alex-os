#include "usb_enum.h"
#include "usb36_diag.h"
#include "xhci_dma.h"
#include "xhci_context.h"
#include "xhci_cmd.h"
#include "xhci_dispatch.h"
#include "xhci_hid3.h"
static xhci_hw_t *gh; static u8 next_addr=1;
static bool ctrl(u8 slot,u8 bm,u8 req,u16 v,u16 idx,void*b,u16 n,bool in){
    bool ok=xhci_hid3_control(slot,bm,req,v,idx,b,n,in);
    if(ok)d36_ok(D36_EP0);
    return ok;
}
bool usb_enum_init(xhci_hw_t*h){gh=h;return gh!=0;}
bool usb_enum_run_port(u8 port,usb_enum_device_t*d){
    if(!d||!gh||!xhci_port_connected(gh,port))return false;
    if(!xhci_port_connected(gh,port))return false;
    xhci_port_reset(gh,port);
    u32 ps=xhci_rd32(gh->op,XHCI_PORTSC(port));
    if(!(ps&XHCI_PORT_PED))return false;
    d36_ok(D36_PORT);
    d36_ok(D36_RESET);
    d->port=port;d->present=true;d->address=next_addr++;
    if(!xhci_cmd_enable_slot(0,gh,&d->slot))return false;
    d36_ok(D36_ENABLE);
    u8 speed=(u8)((xhci_rd32(gh->op,XHCI_PORTSC(port))>>10)&0xf);
    d->max_packet=64;
    if(!xhci_hid3_prepare_address(d->slot,d->port,speed,d->max_packet)){d36_fail(D36_ADDRESS,0xA001);return false;}
    d36_ok(D36_ADDRESS);
    if(!ctrl(d->slot,0x80,6,1<<8,0,d->device_raw,18,true))return false;
    if(!usb_parse_device(d->device_raw,18,&d->device))return false;
    d->vid=(u16)d->device.vid_lo|((u16)d->device.vid_hi<<8);
    d->pid=(u16)d->device.pid_lo|((u16)d->device.pid_hi<<8);
    d->device.address=d->address;
    if(!ctrl(d->slot,0x80,6,2<<8,0,d->config_raw,9,true))return false;
    u16 total=(u16)d->config_raw[2]|((u16)d->config_raw[3]<<8); if(total>512)total=512;
    d->config_len=total;
    if(total>9&&!ctrl(d->slot,0x80,6,2<<8,0,d->config_raw,total,true))return false;
    u32 endpoint_count=0;
    if(!usb_parse_config(d->config_raw,total,&d->iface_info,&d->hid,&d->endpoint,&endpoint_count))return false;
    d->iface=d->iface_info.number;d->ep=(u8)(((d->endpoint.address&0x0f)<<1)|1u);d->ep_packet=d->endpoint.max_packet;d->interval=d->endpoint.interval;
    d->keyboard=d->iface_info.protocol==USB_PROTO_KEYBOARD;
    d->mouse=d->iface_info.protocol==USB_PROTO_MOUSE;
    d->configuration=d->device.configuration;
    if(!ctrl(d->slot,0,9,d->configuration,0,0,0,false))return false;
    d->configured=true;return true;
}
bool usb_enum_configure_hid(usb_enum_device_t*d){
    if(!d||!d->configured)return false;
    return xhci_hid3_configure_boot(d->slot,d->ep,d->ep_packet,d->interval,d->keyboard,d->mouse);
}
