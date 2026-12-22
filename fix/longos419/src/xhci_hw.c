#include "xhci_hw.h"

u32 xhci_rd32(volatile u8 *p,u32 off){return *(volatile u32*)(p+off);}
void xhci_wr32(volatile u8 *p,u32 off,u32 v){*(volatile u32*)(p+off)=v;}
u64 xhci_rd64(volatile u8 *p,u32 off){u32 lo=xhci_rd32(p,off),hi=xhci_rd32(p,off+4);return (u64)lo|((u64)hi<<32);}
void xhci_wr64(volatile u8 *p,u32 off,u64 v){xhci_wr32(p,off,(u32)v);xhci_wr32(p,off+4,(u32)(v>>32));}

bool xhci_hw_attach(xhci_hw_t*h,u64 mmio){
    if(!h||!mmio)return false;
    h->base=(volatile u8*)(uptr)mmio;
    u32 cap=xhci_rd32(h->base,0);
    h->caplen=cap&0xff;
    u32 hcs1=xhci_rd32(h->base,4);
    h->slots=hcs1&0xff; h->ports=(hcs1>>24)&0xff;
    u32 hcc=xhci_rd32(h->base,0x10);
    h->context_size=(hcc&(1u<<2))?64:32;
    u32 dboff=xhci_rd32(h->base,0x14)&~3u;
    u32 rtsoff=xhci_rd32(h->base,0x18)&~31u;
    h->op=h->base+h->caplen;
    h->db=h->base+dboff;
    h->runtime=h->base+rtsoff;
    return true;
}
bool xhci_hw_reset_start(xhci_hw_t*h){
    if(!h||!h->op)return false;
    u32 c=xhci_rd32(h->op,XHCI_USBCMD);
    c&=~XHCI_CMD_RS; xhci_wr32(h->op,XHCI_USBCMD,c);
    for(volatile u32 i=0;i<100000;i++) if(xhci_rd32(h->op,XHCI_USBSTS)&XHCI_STS_HCH) break;
    c=xhci_rd32(h->op,XHCI_USBCMD)|XHCI_CMD_HCRST; xhci_wr32(h->op,XHCI_USBCMD,c);
    for(volatile u32 i=0;i<1000000;i++) if(!(xhci_rd32(h->op,XHCI_USBCMD)&XHCI_CMD_HCRST)) break;
    return !(xhci_rd32(h->op,XHCI_USBCMD)&XHCI_CMD_HCRST);
}
bool xhci_hw_run(xhci_hw_t*h){
    if(!h||!h->op)return false;
    /* CONFIG.MaxSlotsEn must be non-zero before Enable Slot is issued. */
    u32 slots=h->slots ? h->slots : 1;
    xhci_wr32(h->op,XHCI_CONFIG,slots & 0xffu);
    u32 c=xhci_rd32(h->op,XHCI_USBCMD)|XHCI_CMD_RS;
    xhci_wr32(h->op,XHCI_USBCMD,c);
    bool running=false;
    for(volatile u32 i=0;i<100000;i++) if(!(xhci_rd32(h->op,XHCI_USBSTS)&XHCI_STS_HCH)){running=true;break;}
    if(!running)return false;
    /* s111 VFIO real-hardware evidence: after HCRST real PCH xHCI ports sit
       unpowered (PORTSC.PP=0) and CCS never asserts, so enumeration saw zero
       devices; QEMU's model powers ports itself and masked this. Power every
       port, then give attached devices time to connect (CNVi Bluetooth
       firmware reload is slow) before the caller scans. */
    for(u32 port=1;port<=h->ports;port++){
        u32 o=XHCI_PORTSC(port),v=xhci_rd32(h->op,o);
        if(!(v&(1u<<9)))xhci_wr32(h->op,o,(v&~0x00FE0000u)|(1u<<9));
    }
    /* s123: TSC-bounded connect wait (see xhci_hw.h). Check CCS
     * first so the common device-present case never waits, then
     * poll sparsely: PORTSC reads are MMIO VM exits under KVM. */
    {
        u32 lo,hi;
        __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
        u64 start=((u64)hi<<32)|lo;
        for(;;){
            bool any=false;
            for(u32 port=1;port<=h->ports;port++)
                if(xhci_rd32(h->op,XHCI_PORTSC(port))&XHCI_PORT_CCS){any=true;break;}
            if(any)break;
            __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
            if(xhci_connect_wait_expired(start,((u64)hi<<32)|lo))break;
            for(u32 i=0;i<4096;i++)__asm__ volatile("pause");
        }
    }
    return true;
}
void xhci_port_reset(xhci_hw_t*h,u32 port){
    if(!h||port==0||port>h->ports)return;
    u32 o=XHCI_PORTSC(port),v=xhci_rd32(h->op,o);
    if(!(v&XHCI_PORT_CCS))return;
    v&=~(XHCI_PORT_CSC|XHCI_PORT_PRC);v|=XHCI_PORT_PR;
    xhci_wr32(h->op,o,v);
    for(volatile u32 i=0;i<1000000;i++){
        u32 s=xhci_rd32(h->op,o);
        if(!(s&XHCI_PORT_PR))return;
        __asm__ volatile("pause");
    }
}
bool xhci_port_connected(xhci_hw_t*h,u32 port){
    if(!h||port==0||port>h->ports)return false;
    return (xhci_rd32(h->op,XHCI_PORTSC(port))&XHCI_PORT_CCS)!=0;
}

u32 xhci_port_speed_code(xhci_hw_t *h, u32 port){
    if(!h || port == 0 || port > h->ports) return 0;
    return (xhci_rd32(h->op, XHCI_PORTSC(port)) >> 10) & 0xf;
}
