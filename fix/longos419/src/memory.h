#ifndef M_H
#define M_H
#include "types.h"
typedef struct{u32 Type,Pad;u64 PhysicalStart,VirtualStart,NumberOfPages,Attribute;} MD;
bool memory_init(MD*,u64,u64);
/* Physical page frame allocator (bitmap over the EFI memory map; only
   EfiConventionalMemory pages are handed out, so the kernel image, the
   EFI stack and the memory map itself are never allocated). */
u64 pmm_total_pages(void);
u64 pmm_free_pages(void);
u64 pmm_usable_pages(void);   /* conventional (Type 7) pages in the EFI map */
u32 mem_usable_regions(void); /* count of conventional descriptors */
u64 pmm_alloc_frames(u32 n);          /* physical address, or 0 */
void pmm_free_frames(u64 addr,u32 n);
/* Kernel heap on top of the PMM: first-fit free list, address-ordered
   insertion with coalescing, grows in >=256KiB frame runs. */
void* kmalloc(u64 n);
void* kzalloc(u64 n);
void kfree(void*p);
bool pmm_selftest(void);
#endif
