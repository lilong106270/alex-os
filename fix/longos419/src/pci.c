#include "types.h"
#include "pci.h"

/* s98 P7: 128 was sized by current usage (framework gap list);
   512 covers multi-function server boards. Overflow is counted
   loudly via pci_overflow(), never silently dropped. */
#define PCI_MAX_DEVS 512
static pci_device_t devs[PCI_MAX_DEVS];
static u32 dev_count;
static u32 dev_overflow;

static inline void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static inline u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }

u32 pci_read32(u8 b,u8 d,u8 f,u8 o){
    u32 a=0x80000000u | ((u32)b<<16) | ((u32)d<<11) | ((u32)f<<8) | (o&0xfcu);
    outl(PCI_CONFIG_ADDR,a); return inl(PCI_CONFIG_DATA);
}
u16 pci_read16(u8 b,u8 d,u8 f,u8 o){ return (u16)(pci_read32(b,d,f,o&0xfcu)>>((o&2)*8)); }
u8 pci_read8(u8 b,u8 d,u8 f,u8 o){ return (u8)(pci_read32(b,d,f,o&0xfcu)>>((o&3)*8)); }
void pci_write32(u8 b,u8 d,u8 f,u8 o,u32 v){
    u32 a=0x80000000u | ((u32)b<<16) | ((u32)d<<11) | ((u32)f<<8) | (o&0xfcu);
    outl(PCI_CONFIG_ADDR,a); outl(PCI_CONFIG_DATA,v);
}
void pci_write16(u8 b,u8 d,u8 f,u8 o,u16 v){
    u32 cur=pci_read32(b,d,f,o&0xfcu); u32 sh=(o&2)*8;
    pci_write32(b,d,f,o&0xfcu,(cur&~(0xffffu<<sh))|((u32)v<<sh));
}

static void scan_func(u8 b,u8 d,u8 f){
    u16 v=pci_read16(b,d,f,0); if(v==0xffff) return;
    if(dev_count>=PCI_MAX_DEVS){ dev_overflow++; return; }
    pci_device_t *x=&devs[dev_count++];
    x->bus=b;x->dev=d;x->func=f;x->vendor=v;x->device=pci_read16(b,d,f,2);
    x->revision=pci_read8(b,d,f,8);x->prog_if=pci_read8(b,d,f,9);
    x->subclass=pci_read8(b,d,f,10);x->class_code=pci_read8(b,d,f,11);
    x->header_type=pci_read8(b,d,f,0x0e);
    u8 h=x->header_type&0x7f;
    if(h==0){
        for(u8 i=0;i<6;i++){
            u32 lo=pci_read32(b,d,f,0x10+i*4);
            if(lo==0){x->bars[i]=0;continue;}
            if(lo&1){ x->bar_is_io[i]=1; x->bars[i]=(u64)(lo&~3u); }
            else if(((lo>>1)&3)==2 && i<5){
                u32 hi=pci_read32(b,d,f,0x14+i*4);
                x->bar_is_64[i]=1; x->bars[i]=((u64)hi<<32)|(lo&~0xfu); i++;
            } else x->bars[i]=(u64)(lo&~0xfu);
        }
    }
}

static void scan_dev(u8 b,u8 d){
    scan_func(b,d,0);
    if(pci_read8(b,d,0,0x0e)&0x80)
        for(u8 f=1;f<8;f++) scan_func(b,d,f);
}

void pci_init(void){
    dev_count=0; dev_overflow=0;
    for(u16 b=0;b<256;b++) for(u8 d=0;d<32;d++) scan_dev((u8)b,d);
}
u32 pci_count(void){return dev_count;}
u32 pci_overflow(void){return dev_overflow;}
const pci_device_t *pci_device(u32 i){return i<dev_count?&devs[i]:0;}
