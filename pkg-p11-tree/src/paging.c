#include "paging.h"
#include "memory.h"

#define PG_P   0x1ULL
#define PG_RW  0x2ULL
#define PG_PCD 0x10ULL
#define PG_PS  0x80ULL
#define SZ2M   0x200000ULL

static u64 cr3_phys;
static u64* pml4t;

static u64* alloc_table(void){
 u64 f=pmm_alloc_frames(1);
 if(!f)return 0;
 u64*a=(u64*)(uptr)f;
 for(int i=0;i<512;i++)a[i]=0;
 return a;
}
/* Return the PD for the 1GiB chunk containing addr, allocating the
   PDPT/PD on first use. 0 on allocation failure. */
static u64* pd_for(u64 addr){
 u64 i4=(addr>>39)&0x1FF, i3=(addr>>30)&0x1FF;
 if(!pml4t[i4]){
  u64* t=alloc_table(); if(!t)return 0;
  pml4t[i4]=(u64)(uptr)t|PG_P|PG_RW;
 }
 u64* pdpt=(u64*)(uptr)(pml4t[i4]&~0xFFFULL);
 if(!pdpt[i3]){
  u64* t=alloc_table(); if(!t)return 0;
  pdpt[i3]=(u64)(uptr)t|PG_P|PG_RW;
 }
 return (u64*)(uptr)(pdpt[i3]&~0xFFFULL);
}
static bool map_range(u64 a0,u64 a1,bool uc){
 for(u64 a=a0;a<a1;a+=SZ2M){
  u64* pd=pd_for(a); if(!pd)return false;
  pd[(a>>21)&0x1FF]=a|PG_P|PG_RW|PG_PS|(uc?PG_PCD:0);
 }
 return true;
}

bool paging_init(void*map,u64 sz,u64 ds,u64 fb,u64 fb_bytes){
 if(!map||ds<40)return false;
 /* top of real memory: highest end among non-MMIO descriptors */
 u64 ram_top=0;
 for(u64 o=0;o+ds<=sz;o+=ds){MD*d=(MD*)((u8*)map+o);if(d->Type==11||d->Type==12)continue;u64 end=d->PhysicalStart+d->NumberOfPages*4096ULL;if(end>ram_top)ram_top=end;}
 if(!ram_top)return false;
 ram_top=(ram_top+SZ2M-1)&~(SZ2M-1);
 if(ram_top>0x100000000ULL)ram_top=0x100000000ULL;

 pml4t=alloc_table(); if(!pml4t)return false;
 if(!map_range(0,ram_top,false))return false;                              /* RAM, write-back */
 if(!map_range(ram_top,36ULL*0x40000000ULL,true))return false;            /* 32-bit PCI hole + LAPIC/IOAPIC */
 if(!map_range(0xC000000000ULL,0x10000000000ULL,true))return false;       /* OVMF/Q35 64-bit PCI hole */
 /* framebuffer granules: force uncacheable */
 if(fb&&fb_bytes){
  u64 a0=fb&~(SZ2M-1), a1=(fb+fb_bytes+SZ2M-1)&~(SZ2M-1);
  for(u64 a=a0;a<a1;a+=SZ2M){
   u64* pd=pd_for(a); if(!pd)return false;
   u64* e=&pd[(a>>21)&0x1FF];
   if(!*e)*e=a|PG_P|PG_RW|PG_PS;
   *e|=PG_PCD;
  }
 }
 cr3_phys=(u64)(uptr)pml4t;
 __asm__ volatile("mov %0,%%cr3"::"r"(cr3_phys):"memory");
 return true;
}
u64 paging_cr3(void){return cr3_phys;}
