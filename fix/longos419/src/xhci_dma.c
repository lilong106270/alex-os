#include "xhci_dma.h"
#define DMA_ARENA_SIZE (1024u*1024u) /* s113: scratchpad headroom */
static u8 arena[DMA_ARENA_SIZE] __attribute__((aligned(4096)));static u32 off;
static u32 au(u32 x,u32 a){return (x+a-1u)&~(a-1u);}
void xhci_dma_init(void){off=0;}
xhci_dma_t xhci_dma_alloc(u32 size,u32 align){xhci_dma_t d={0};if(!align||(align&(align-1)))align=64;u32 p=au(off,align);if(size>DMA_ARENA_SIZE-p)return d;d.virt=&arena[p];d.phys=(u64)(uptr)d.virt;d.size=size;off=p+size;return d;}
void xhci_dma_zero(xhci_dma_t*d){if(!d||!d->virt)return;volatile u8*p=(volatile u8*)d->virt;for(u32 i=0;i<d->size;i++)p[i]=0;}
