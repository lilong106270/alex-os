#include "types.h"
#include "pci.h"
#include "msi.h"
static inline void outl(u16 p,u32 v){__asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p));}
static inline u32 rd(pci_device_t*d,u8 o){u32 a=0x80000000u|((u32)d->bus<<16)|((u32)d->dev<<11)|((u32)d->func<<8)|(o&0xfcu);outl(0xcf8,a);u32 v;__asm__ volatile("inl %1,%0":"=a"(v):"Nd"((u16)0xcfc));return v;}
static inline void wr(pci_device_t*d,u8 o,u32 v){u32 a=0x80000000u|((u32)d->bus<<16)|((u32)d->dev<<11)|((u32)d->func<<8)|(o&0xfcu);outl(0xcf8,a);outl(0xcfc,v);}
static u8 cap(pci_device_t*d,u8 id){u32 st=rd(d,4);if(!((st>>16)&0x10))return 0;u8 p=(u8)(rd(d,0x34)&0xff);for(u8 i=0;i<64&&p;i++){u32 v=rd(d,p);if((v&0xff)==id)return p;p=(u8)((v>>8)&0xff);}return 0;}
int pci_msi_enable(pci_device_t*d,u8 vector,u8 dest){u8 p=cap(d,5);if(!p)return -1;u32 h=rd(d,p);u16 ctl=(u16)(h>>16);bool is64=(ctl&(1u<<7))!=0;ctl&=~(0x7u<<4);ctl|=1;wr(d,p,(h&0xffffu)|((u32)ctl<<16));u32 addrlo=0xFEE00000u|((u32)dest<<12);wr(d,p+4,addrlo);if(is64){wr(d,p+8,0);wr(d,p+12,vector);}else wr(d,p+8,vector);return 0;}
int pci_msix_enable(pci_device_t*d,u8 vector,u8 dest){(void)d;(void)vector;(void)dest;return -2;}
