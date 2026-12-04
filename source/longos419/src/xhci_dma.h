#ifndef LONGOS_XHCI_DMA_H
#define LONGOS_XHCI_DMA_H
#include "types.h"
typedef struct{void*virt;u64 phys;u32 size;}xhci_dma_t;
void xhci_dma_init(void); xhci_dma_t xhci_dma_alloc(u32 size,u32 align); void xhci_dma_zero(xhci_dma_t*d);
#endif
