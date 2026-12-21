#include "usb_enum.h"
#include "serial.h"
#include "usb36_diag.h"
#include "xhci_dma.h"
#include "xhci_context.h"
#include "xhci_cmd.h"
#include "xhci_dispatch.h"
#include "xhci_hid3.h"
static xhci_hw_t *gh; static u8 next_addr=1;
#ifdef LONGOS_DIAG_INPUT
/* Per-port enumeration stage for the on-screen diag panel:
   1=connected 2=port enabled 3=slot 4=addressed 5=device desc
   6=config hdr 7=config full 8=config parsed  F=configured.
   The stage a port stops at is where enumeration died. */
volatile u8 diag_estage[16]; volatile u16 diag_evid[16],diag_epid[16]; volatile u8 diag_ecls[16];
static void dstage(u8 p,u8 s){if(p<16)diag_estage[p]=s;}
static int diag_pick(void){int best=-1;for(int p=1;p<16;p++)if(diag_ecls[p]==3)return p;for(int p=1;p<16;p++)if(diag_estage[p]>=5)best=p;return best;}
u32 diag_estage_lo(void){u32 v=0;for(int i=0;i<8;i++)v|=((u32)diag_estage[i+1])<<(i*4);return v;}
u32 diag_estage_hi(void){u32 v=0;for(int i=0;i<5;i++)v|=((u32)diag_estage[i+9])<<(i*4);return v;}
u32 diag_e_vidpid(void){int p=diag_pick();if(p<0)return 0;return ((u32)diag_evid[p]<<16)|(u32)diag_epid[p];}
u32 diag_e_port(void){int p=diag_pick();return p<0?0:(u32)p;}
#else
#define dstage(p,s) ((void)0)
#endif
static bool ctrl(u8 slot,u8 bm,u8 req,u16 v,u16 idx,void*b,u16 n,bool in){
    bool ok=xhci_hid3_control(slot,bm,req,v,idx,b,n,in);
    if(ok)d36_ok(D36_EP0);
    return ok;
}
bool usb_enum_init(xhci_hw_t*h){gh=h;return gh!=0;}
/* s119: common enumeration from Enable Slot on. Root-port devices
 * arrive via usb_enum_run_port (route=0, no TT); hub-downstream
 * devices via usb_enum_run_downstream with route string + TT. */
static bool enum_common(u8 root_port,u32 route,u8 speed,u8 tt_slot,u8 tt_port,usb_enum_device_t*d){
    u8 dport=route?0:root_port; /* diag stage only for root devices */
    d->port=root_port;d->speed=speed;d->present=true;d->address=next_addr++;
    if(!xhci_hid3_enable_slot(&d->slot)){serial_text("[XHCI] enum: enable slot FAIL\r\n");return false;}
    dstage(dport,3);
    d36_ok(D36_ENABLE);
    d->max_packet=(speed==2)?8:64; /* s111: LS EP0=8; FS guess 64 (real BT bMaxPacketSize0=64, mps=8 babbles cc=3), corrected via Evaluate Context after device desc */
    serial_text("[XHCI] enum: slot=");serial_hex32(d->slot);serial_text(" speed=");serial_hex32(speed);serial_text("\r\n");
    if(!xhci_hid3_prepare_address2(d->slot,root_port,route,speed,d->max_packet,tt_slot,tt_port)){d36_fail(D36_ADDRESS,0xA001);serial_text("[XHCI] enum: address FAIL\r\n");return false;}
    d36_ok(D36_ADDRESS);
    dstage(dport,4);
    if(!ctrl(d->slot,0x80,6,1<<8,0,d->device_raw,18,true)){serial_text("[XHCI] enum: device desc FAIL\r\n");return false;}
    if(!usb_parse_device(d->device_raw,18,&d->device)){serial_text("[XHCI] enum: parse device FAIL\r\n");return false;}
    d->vid=(u16)d->device.vid_lo|((u16)d->device.vid_hi<<8);
    d->pid=(u16)d->device.pid_lo|((u16)d->device.pid_hi<<8);
#ifdef LONGOS_DIAG_INPUT
    if(dport&&dport<16){diag_evid[dport]=d->vid;diag_epid[dport]=d->pid;}
#endif
    dstage(dport,5);
    if(d->device_raw[7]>=8&&d->device_raw[7]<=64&&d->device_raw[7]!=d->max_packet){
        if(xhci_hid3_evaluate_ep0_mps(d->slot,d->device_raw[7]))d->max_packet=d->device_raw[7];
    }
    d->device.address=d->address;
    if(!ctrl(d->slot,0x80,6,2<<8,0,d->config_raw,9,true)){serial_text("[XHCI] enum: config hdr FAIL\r\n");return false;}
    dstage(dport,6);
    u16 total=(u16)d->config_raw[2]|((u16)d->config_raw[3]<<8); if(total>512)total=512;
    d->config_len=total;
    if(total>9&&!ctrl(d->slot,0x80,6,2<<8,0,d->config_raw,total,true)){serial_text("[XHCI] enum: config full FAIL\r\n");return false;}
    dstage(dport,7);
    u32 endpoint_count=0;
    if(!usb_parse_config(d->config_raw,total,&d->iface_info,&d->hid,&d->endpoint,&endpoint_count)){serial_text("[XHCI] enum: parse config FAIL total=");serial_hex32(total);serial_text("\r\n");return false;}
#ifdef LONGOS_DIAG_INPUT
    if(dport&&dport<16)diag_ecls[dport]=d->iface_info.class_code;
#endif
    dstage(dport,8);
    d->iface=d->iface_info.number;d->ep=(u8)(((d->endpoint.address&0x0f)<<1)|1u);d->ep_packet=d->endpoint.max_packet;d->interval=d->endpoint.interval;
    d->keyboard=d->iface_info.protocol==USB_PROTO_KEYBOARD;
    d->mouse=d->iface_info.protocol==USB_PROTO_MOUSE;
    d->configuration=d->device.configuration;
    if(!ctrl(d->slot,0,9,d->configuration,0,0,0,false)){serial_text("[XHCI] enum: set config FAIL\r\n");return false;}
    dstage(dport,0xF);
    d->configured=true;return true;
}
bool usb_enum_run_port(u8 port,usb_enum_device_t*d){
    if(!d||!gh||!xhci_port_connected(gh,port))return false;
    dstage(port,1);
    xhci_port_reset(gh,port);
    u32 ps=xhci_rd32(gh->op,XHCI_PORTSC(port));
    if(!(ps&XHCI_PORT_PED))return false;
    dstage(port,2);
    d36_ok(D36_PORT);
    d36_ok(D36_RESET);
    u8 speed=(u8)((xhci_rd32(gh->op,XHCI_PORTSC(port))>>10)&0xf);
    return enum_common(port,0,speed,0,0,d);
}
bool usb_enum_run_downstream(u8 root_port,u32 route,u8 speed,u8 tt_slot,u8 tt_port,usb_enum_device_t*d){
    if(!d||!gh||!route)return false;
    return enum_common(root_port,route,speed,tt_slot,tt_port,d);
}
bool usb_enum_configure_hid(usb_enum_device_t*d){
    if(!d||!d->configured)return false;
    return xhci_hid3_configure_boot(d->slot,d->ep,d->ep_packet,d->interval,d->keyboard,d->mouse);
}
