#include "types.h"
#include "xhci_usb.h"
#include "usb_hid.h"
#include "usb_diag.h"

#define XHCI_PORTSC_CCS (1u<<0)
#define XHCI_PORTSC_PED (1u<<1)
#define XHCI_PORTSC_PR  (1u<<4)
#define XHCI_PORTSC_PP  (1u<<9)
#define XHCI_PORTSC_CSC (1u<<17)
#define XHCI_PORTSC_PEC (1u<<18)
#define XHCI_PORTSC_PRC (1u<<21)
#define XHCI_CMD_RS     (1u<<0)
#define XHCI_CMD_HCRST  (1u<<1)
#define XHCI_STS_HCH    (1u<<0)
#define XHCI_STS_CNR    (1u<<11)
#define TRB_TYPE(t) (((u32)(t))<<10)

typedef struct { u32 lo,hi; } trb_t;
typedef struct {
    trb_t ring[64];
    u32 enqueue,dequeue;
    u8 cycle;
} trb_ring_t;

typedef struct {
    u8 cap_len;
    u64 base;
    u64 op;
    u64 runtime;
    u64 db;
    u32 hcs1,hcs2,hcc1;
    u8 ports;
    u8 slots;
    trb_ring_t cmd;
    trb_ring_t evt;
    u32 evt_index;
    bool ready;
} xhci_usb_controller_t;

static xhci_usb_controller_t xc;
static usb_device_t usbdev[16];
static usb_hid_device_t hiddev[16];
static u32 usb_n,hid_n;

static inline u32 rd32(u64 a){return *(volatile u32*)(uptr)a;}
static inline void wr32(u64 a,u32 v){*(volatile u32*)(uptr)a=v;}
static inline u64 rd64(u64 a){return *(volatile u64*)(uptr)a;}
static inline void wr64(u64 a,u64 v){*(volatile u64*)(uptr)a=v;}

static void ring_init(trb_ring_t*r){
    for(u32 i=0;i<64;i++){r->ring[i].lo=0;r->ring[i].hi=0;}
    r->enqueue=0;r->dequeue=0;r->cycle=1;
}
static bool wait_clear(u64 a,u32 mask,u32 limit){
    for(u32 i=0;i<limit;i++)if(!(rd32(a)&mask))return true;
    return false;
}
static bool controller_start(void){
    usb_diag(USB_D_XHCI_MMIO,true,0,xc.base);
    u32 st=rd32(xc.op+0x04);
    if(st & XHCI_STS_CNR) return false;
    u32 cmd=rd32(xc.op+0x00);
    cmd &= ~XHCI_CMD_RS;
    wr32(xc.op+0x00,cmd);
    if(!wait_clear(xc.op+0x04,XHCI_STS_HCH,100000)){usb_diag(USB_D_FAIL,false,1,rd32(xc.op+0x04));return false;}
    wr32(xc.op+0x00,cmd|XHCI_CMD_HCRST);
    if(!wait_clear(xc.op+0x00,XHCI_CMD_HCRST,100000)){usb_diag(USB_D_FAIL,false,2,rd32(xc.op));return false;}
    if(!wait_clear(xc.op+0x04,XHCI_STS_CNR,100000)){usb_diag(USB_D_FAIL,false,3,rd32(xc.op+0x04));return false;}
    ring_init(&xc.cmd); ring_init(&xc.evt); usb_diag_text("controller reset complete");
    wr32(xc.op+0x00,cmd|XHCI_CMD_RS);
    return true;
}
static bool port_connected(u32 p){
    u64 a=xc.op+0x400+(u64)p*0x10;
    return (rd32(a)&XHCI_PORTSC_CCS)!=0;
}
static bool port_reset(u32 p){
    u64 a=xc.op+0x400+(u64)p*0x10;
    u32 v=rd32(a);
    if(!(v&XHCI_PORTSC_CCS))return false;
    wr32(a,(v|XHCI_PORTSC_PP|XHCI_PORTSC_PR)&~(XHCI_PORTSC_CSC|XHCI_PORTSC_PEC|XHCI_PORTSC_PRC));
    for(u32 i=0;i<200000;i++){
        u32 s=rd32(a);
        if(!(s&XHCI_PORTSC_PR) && (s&XHCI_PORTSC_PED))return true;
    }
    return false;
}
void xhci_usb_init(void){
    usb_n=0;hid_n=0;
    xc.ready=false;
}
bool xhci_usb_enumerate(void){ return false; }
u32 xhci_usb_device_count(void){return usb_n;}
const usb_device_t*xhci_usb_device(u32 i){return i<usb_n?&usbdev[i]:0;}
u32 xhci_hid_count(void){return hid_n;}
const usb_hid_device_t*xhci_hid_device(u32 i){return i<hid_n?&hiddev[i]:0;}

bool xhci_usb_attach_controller(u64 mmio){
    if(!mmio)return false;
    xc.base=mmio;
    u32 cap=rd32(mmio);
    xc.cap_len=(u8)(cap&0xff);
    xc.op=mmio+xc.cap_len;
    xc.hcs1=rd32(mmio+4); xc.hcs2=rd32(mmio+8); xc.hcc1=rd32(mmio+0x10);
    xc.slots=(u8)(xc.hcs1&0xff); xc.ports=(u8)((xc.hcs1>>24)&0xff);
    u32 dbo=rd32(mmio+0x14);
    u32 rto=rd32(mmio+0x18);
    xc.db=mmio+dbo; xc.runtime=mmio+rto;
    if(!controller_start()){usb_diag(USB_D_XHCI_MMIO,false,1,mmio);return false;}
    usb_diag(USB_D_BAR,true,0,mmio);
    xc.ready=true;
    return true;
}
