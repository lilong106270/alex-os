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

/* Guest physical address width (CPUID 0x80000008), clamped to the
   4-level paging range; 36 on CPUs without the leaf. */
static u32 guest_phys_bits(void){
 u32 a,b,c,d;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000u));
 if(a<0x80000008u)return 36;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000008u));
 u32 p=a&0xFFu;
 if(p<36)p=36;
 if(p>48)p=48;
 return p;
}
static bool have_1g_pages(void){
 u32 a,b,c,d;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000u));
 if(a<0x80000001u)return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000001u));
 return (d>>26)&1u;
}
/* Map [a0,a1) UC with 1 GiB pages (PDPT entries with PG_PS);
   a0 must be 1 GiB aligned. Chunks whose PDPT entry is already
   taken (a PD pointer from the 2 MiB maps) are left alone. */
static bool map_range_1g(u64 a0,u64 a1){
 for(u64 a=a0;a<a1;a+=0x40000000ULL){
  u64 i4=(a>>39)&0x1FF;
  if(!pml4t[i4]){
   u64* t=alloc_table(); if(!t)return false;
   pml4t[i4]=(u64)(uptr)t|PG_P|PG_RW;
  }
  u64* pdpt=(u64*)(uptr)(pml4t[i4]&~0xFFFULL);
  u64 i3=(a>>30)&0x1FF;
  if(!pdpt[i3]) pdpt[i3]=a|PG_P|PG_RW|PG_PS|PG_PCD;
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
 /* High MMIO: QEMU parks the Q35/OVMF 64-bit PCI hole at the TOP of
    the guest physical address space, so its base moves with the
    CPU's physical address width (40-bit TCG max -> hole at
    0xC000000000; 39-bit KVM max/host, e.g. i5-9500T -> 0x7000000000;
    36-bit -> 0x800000000). A fixed window hardcoded to one host's
    layout leaves the BARs unmapped on the others and the first
    device MMIO write faults at boot. Map everything from 36 GiB
    to the top of the physical address space UC instead, using
    1 GiB pages when the CPU has them. */
 {
  u32 pb=guest_phys_bits();
  u64 top=(1ULL<<pb);
  bool ok;
  if(have_1g_pages()) ok=map_range_1g(36ULL*0x40000000ULL,top);
  else { u64 cap=top; if(cap>0x10000000000ULL)cap=0x10000000000ULL; ok=map_range(36ULL*0x40000000ULL,cap,true); }
  if(!ok)return false;
 }
 /* framebuffer granules: force uncacheable */
 if(fb&&fb_bytes){
  u64 a0=fb&~(SZ2M-1), a1=(fb+fb_bytes+SZ2M-1)&~(SZ2M-1);
  for(u64 a=a0;a<a1;a+=SZ2M){
   /* the chunk may be a direct 1 GiB page: set PCD on its PDPT entry */
   if(pml4t[(a>>39)&0x1FF]){
    u64* pdpt=(u64*)(uptr)(pml4t[(a>>39)&0x1FF]&~0xFFFULL);
    u64 pe=pdpt[(a>>30)&0x1FF];
    if(pe&PG_PS){ pdpt[(a>>30)&0x1FF]=pe|PG_PCD; continue; }
   }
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
