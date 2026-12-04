#include "memory.h"
#include "spinlock.h"
#include "serial.h"

/* ---------------- physical page frame allocator ---------------- */
static u8* bm;                 /* bitmap: 1 = used, 0 = free; index = phys>>12 */
static u64 total_pg, free_pg;
static u64 usable_pg;          /* hw inventory: EfiConventionalMemory pages in the map */
static u32 usable_regions;     /* hw inventory: count of conventional descriptors */
static spinlock_t pmm_lock, heap_lock;

static bool bget(u64 i){return (bm[i>>3]>>(i&7))&1;}
static void bset(u64 i){bm[i>>3]|=(u8)(1u<<(i&7));}
static void bclr(u64 i){bm[i>>3]&=(u8)~(1u<<(i&7));}

bool memory_init(MD*m,u64 sz,u64 ds){
 if(!m||ds<40||sz<ds)return false;
 u64 maxend=0,usable=0;
 for(u64 o=0;o+ds<=sz;o+=ds){MD*d=(MD*)((u8*)m+o);if(d->Type==7){u64 end=d->PhysicalStart+d->NumberOfPages*4096ULL;if(end>maxend)maxend=end;usable+=d->NumberOfPages;}}
 if(!usable||!maxend)return false;
 usable_pg=usable; usable_regions=0;
 for(u64 o=0;o+ds<=sz;o+=ds){MD*d=(MD*)((u8*)m+o);if(d->Type==7)usable_regions++;}
 total_pg=maxend>>12;
 u64 bmpages=((total_pg+7)/8+4095)/4096;
 u64 bmaddr=0;
 for(u64 o=0;o+ds<=sz&&!bmaddr;o+=ds){MD*d=(MD*)((u8*)m+o);if(d->Type==7&&d->NumberOfPages>=bmpages)bmaddr=d->PhysicalStart;}
 if(!bmaddr)return false;
 bm=(u8*)(uptr)bmaddr;
 for(u64 i=0;i<bmpages*4096ULL;i++)bm[i]=0xFF;
 for(u64 o=0;o+ds<=sz;o+=ds){MD*d=(MD*)((u8*)m+o);if(d->Type!=7)continue;u64 s=d->PhysicalStart>>12;for(u64 p=0;p<d->NumberOfPages;p++)bclr(s+p);}
 bset(0);
 u64 bs=bmaddr>>12;for(u64 p=0;p<bmpages;p++)bset(bs+p);
 /* O38-4: reserve the classic Linux load band [4 MiB, 64 MiB) so no
    kernel structure ever occupies those physical addresses (see
    lx_build_low_pml4 in process.c). o89: widened from 20 MiB with
    LX_BAND_HI - gcc's cc1 spans to 0x22C7228 and must stay inside
    the reserved band, not just inside the VA check. */
 for(u64 p = 0x400000ULL >> 12; p < (0x4000000ULL >> 12); p++) bset(p);
 /* O71: also reserve everything below 4 MiB. The UEFI map reports the
    conventional-memory range as usable, so first-fit PMM placed the
    kernel heap and the per-process lx syscall stacks at physical
    0x5000-0xE000 - inside the legacy first megabyte, where firmware
    data areas (EBDA/BDA) and other platform agents still live. A
    foreign dword write into that range intermittently stomped the
    high half of a saved frame pointer on an lx kstack and took the
    kernel down when a glibc child exited (o71 runs 5-9). General-
    purpose allocations never belong below 4 MiB on a UEFI machine;
    the bitmap's own pages already sit marked-used inside it. */
 for(u64 p = 1; p < (0x400000ULL >> 12); p++) bset(p);
 free_pg=0;for(u64 i=0;i<total_pg;i++)if(!bget(i))free_pg++;
 return true;
}
u64 pmm_total_pages(void){return total_pg;}
u64 pmm_free_pages(void){return free_pg;}
u64 pmm_usable_pages(void){return usable_pg;}
u32 mem_usable_regions(void){return usable_regions;}

static u64 pmm_alloc_frames_locked(u32 n){
 if(!n||(u64)n>free_pg)return 0;
 u64 run=0,start=0;
 for(u64 i=1;i<total_pg;i++){
  if(!bget(i)){if(!run)start=i;if(++run==(u64)n){for(u64 k=0;k<n;k++)bset(start+k);free_pg-=n;return start<<12;}}
  else run=0;
 }
 return 0;
}
u64 pmm_alloc_frames(u32 n){
 u64 f=spin_lock(&pmm_lock);
 u64 r=pmm_alloc_frames_locked(n);
 spin_unlock(&pmm_lock,f);
 return r;
}
void pmm_free_frames(u64 addr,u32 n){
 if(addr&4095)return;u64 s=addr>>12;
 u64 f=spin_lock(&pmm_lock);
 { u64 df=0; for(u64 k=0;k<n&&s+k<total_pg;k++)if(!bget(s+k))df++;
   if(df){ serial_text("[PMM] double-free addr="); serial_hex64(addr);
    serial_text(" n="); serial_hex32(n); serial_text(" free="); serial_hex64(df);
    serial_text("\r\n"); } }
 for(u64 k=0;k<n&&s+k<total_pg;k++)if(bget(s+k)){bclr(s+k);free_pg++;}
 spin_unlock(&pmm_lock,f);
}

/* ---------------- kernel heap ---------------- */
typedef struct blk{ u64 size; struct blk* next; } blk_t;   /* size = total bytes incl. header, multiple of 16 */
static blk_t* fl;
#define KHDR 16

static void insert_free(blk_t*b){
 blk_t** pp=&fl;blk_t* prev=0;
 while(*pp&&(uptr)*pp<(uptr)b){prev=*pp;pp=&(*pp)->next;}
 b->next=*pp;*pp=b;
 if(b->next&&(u8*)b+b->size==(u8*)b->next){b->size+=b->next->size;b->next=b->next->next;}
 if(prev&&(u8*)prev+prev->size==(u8*)b){prev->size+=b->size;prev->next=b->next;}
}
static bool heap_grow(u64 need){
 /* Allocate the chunk WITHOUT the heap lock (PMM has its own), then insert
    it under the heap lock - keeps heap->pmm as the only nesting order and
    it is never actually nested. */
 u64 bytes=(need+4095)&~4095ULL;
 if(bytes<256*1024)bytes=256*1024;
 u64 addr=pmm_alloc_frames((u32)(bytes/4096));
 if(!addr)return false;
 blk_t*b=(blk_t*)(uptr)addr;b->size=bytes;b->next=0;
 u64 f=spin_lock(&heap_lock);
 insert_free(b);
 spin_unlock(&heap_lock,f);
 return true;
}
void* kmalloc(u64 n){
 if(!n)n=16;
 u64 need=((n+KHDR)+15)&~15ULL;if(need<32)need=32;
 for(int t=0;t<2;t++){
  u64 f=spin_lock(&heap_lock);
  blk_t** pp=&fl;
  while(*pp){blk_t*b=*pp;
   if(b->size>=need){
    if(b->size-need>=32){blk_t* nb=(blk_t*)((u8*)b+need);nb->size=b->size-need;nb->next=b->next;*pp=nb;b->size=need;}
    else *pp=b->next;
    b->next=0;spin_unlock(&heap_lock,f);return (u8*)b+KHDR;
   }
   pp=&(*pp)->next;
  }
  spin_unlock(&heap_lock,f);
  if(!heap_grow(need))return 0;
 }
 return 0;
}
void* kzalloc(u64 n){void*p=kmalloc(n);if(p)for(u64 i=0;i<n;i++)((u8*)p)[i]=0;return p;}
void kfree(void*p){if(!p)return;u64 f=spin_lock(&heap_lock);blk_t* kb=(blk_t*)((u8*)p-KHDR);
/* o151: double-free detector - a block already on the free list that is
   freed again gets inserted twice and handed out twice (aliased live
   allocations = object corruption with intact headers). */
for(blk_t* q=fl;q;q=q->next)if(q==kb){serial_text("[HEAP] DOUBLE FREE ");serial_hex64((u64)(uptr)p);serial_text("\r\n");break;}
insert_free(kb);spin_unlock(&heap_lock,f);}

/* ---------------- self test ---------------- */
bool pmm_selftest(void){
 u64 a=pmm_alloc_frames(1),b=pmm_alloc_frames(2),c=pmm_alloc_frames(1);
 if(!a||!b||!c)return false;
 if(a==b||b==c||a==c)return false;
 if((a|b|c)&4095)return false;
 volatile u8*p=(volatile u8*)(uptr)b;
 p[0]=0x5A;p[8191]=0xA5;if(p[0]!=0x5A||p[8191]!=0xA5)return false;
 pmm_free_frames(a,1);pmm_free_frames(b,2);pmm_free_frames(c,1);
 void*x=kmalloc(100),*y=kmalloc(5000),*z=kmalloc(24);
 if(!x||!y||!z)return false;
 if(((uptr)x|(uptr)y|(uptr)z)&15)return false;
 volatile u8*q=(volatile u8*)y;
 for(u32 i=0;i<5000;i++)q[i]=(u8)i;
 for(u32 i=0;i<5000;i++)if(q[i]!=(u8)i)return false;
 kfree(x);kfree(y);kfree(z);
 void*w=kmalloc(200000);         /* forces at least one heap_grow beyond the first chunk */
 if(!w)return false;
 kfree(w);
 return true;
}
