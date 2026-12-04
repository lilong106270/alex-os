#pragma once
#include "types.h"
typedef struct { volatile u8 *mmio; u32 caplen; u32 rtsoff; u32 db_off; u64 er_base; u32 er_size; u32 er_index; u32 er_cycle; } xhci_event32_t;
bool xhci_event32_init(xhci_event32_t *e, volatile u8 *mmio, u64 dma_base, u32 entries);
u32 xhci_event32_poll(xhci_event32_t *e);
