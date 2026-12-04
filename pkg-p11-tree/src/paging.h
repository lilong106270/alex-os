#ifndef PAGING_H
#define PAGING_H
#include "types.h"
/* Build the kernel's own page tables and take over CR3 from OVMF.
   Identity map, 2MiB pages: [0, ram_top) write-back; the PCI apertures
   uncacheable — [ram_top, 36GiB) 32-bit hole and OVMF/Q35's 64-bit hole
   [0xC000000000, 0x10000000000) where NVMe/xHCI BARs are assigned.
   The GOP framebuffer granules are forced uncacheable as well.
   map/sz/ds are the EFI memory map (same values memory_init took). */
bool paging_init(void*map,u64 sz,u64 ds,u64 fb,u64 fb_bytes);
u64 paging_cr3(void);
#endif
