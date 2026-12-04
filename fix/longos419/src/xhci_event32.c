#include "xhci_event32.h"
#include "xhci_event_dispatch.h"
#define ETYPE(x) (((x)>>10)&0x3f)
#define CC(x) (((x)>>24)&0xff)
#define SLOT(x) (((x)>>24)&0xff)
#define EPID(x) (((x)>>16)&0x1f)
#define CYCLE(x) ((x)&1)
#define ERDP_OFF 0x38
static inline u32 r32(volatile u8*b,u32 o){return *(volatile u32*)(b+o);}
static inline void w32(volatile u8*b,u32 o,u32 v){*(volatile u32*)(b+o)=v;}
bool xhci_event32_init(xhci_event32_t*e,volatile u8*mmio,u64 dma,u32 entries){
    e->mmio=mmio; e->rtsoff=r32(mmio,0x18); e->caplen=*(volatile u8*)mmio;
    e->db_off=0x20; e->er_base=dma; e->er_size=entries; e->er_index=0; e->er_cycle=1;
    return true;
}
u32 xhci_event32_poll(xhci_event32_t*e){
    u32 n=0;
    while(n<64){
        volatile u32 *t=(volatile u32*)(e->er_base + (u64)e->er_index*16);
        u32 lo=t[0], hi=t[1], dw2=t[2], dw3=t[3];
        if((dw3&1)!=e->er_cycle) break;
        u32 type=ETYPE(dw3), cc=CC(dw2), slot=SLOT(dw3), ep=EPID(dw3);
        u64 ptr=((u64)hi<<32)|lo;
        if(type==33) xhci_event_dispatch_cmd(cc,slot,ptr);
        else if(type==32) xhci_event_dispatch_xfer(cc,slot,ep,ptr,dw2&0x00ffffff);
        e->er_index++;
        if(e->er_index>=e->er_size){e->er_index=0;e->er_cycle^=1;}
        n++;
    }
    u32 erdp=(u32)(e->er_base + (u64)e->er_index*16);
    volatile u8 *rt=e->mmio+e->rtsoff;
    w32(rt,ERDP_OFF+4,0); w32(rt,ERDP_OFF,erdp|8);
    return n;
}
