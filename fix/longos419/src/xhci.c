#include "xhci.h"
static xhci_t xs;
static u32 rr(u64 a){return *(volatile u32*)(uptr)a;} static void ww(u64 a,u32 v){*(volatile u32*)(uptr)a=v;}
bool xhci_probe(device_t*d){return d&&d->bus==DEV_BUS_PCI&&d->class_code==0x0c&&d->subclass==0x03&&d->prog_if==0x30;}
static bool reset(xhci_t*x){u32 s=rr(x->op_base+4);if(s&1)return false;ww(x->op_base,rr(x->op_base)|2);for(volatile u32 i=0;i<100000;i++)if(!(rr(x->op_base)&2))return true;return false;}
bool xhci_start(device_t*d){if(!xhci_probe(d)||!d->mmio_base)return false;xhci_t*x=&xs;x->cap_base=d->mmio_base;u32 cap=rr(x->cap_base);x->cap_length=(u8)(cap&0xff);x->op_base=x->cap_base+x->cap_length;x->hcs1=rr(x->cap_base+4);x->hcs2=rr(x->cap_base+8);x->hcc1=rr(x->cap_base+0x10);x->slots=(u8)x->hcs1;x->ports=(u8)(x->hcs1>>24);u32 dbo=rr(x->cap_base+0x14);u32 rto=rr(x->cap_base+0x18);x->db_base=x->cap_base+dbo;x->rt_base=x->cap_base+rto;x->running=reset(x);d->driver_data=x;return x->running;}
void xhci_stop(device_t*d){if(d&&d->driver_data)((xhci_t*)d->driver_data)->running=false;} driver_t xhci_driver={"xhci",xhci_probe,xhci_start,xhci_stop};
