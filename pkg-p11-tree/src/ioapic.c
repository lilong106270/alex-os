#include "types.h"
#include "ioapic.h"
#include "acpi.h"

static ioapic_t ios[16];
static u32 n;

static inline u32 mmio_r(u64 a){ return *(volatile u32 *)(uptr)a; }
static inline void mmio_w(u64 a,u32 v){ *(volatile u32 *)(uptr)a=v; }
static u32 rreg(ioapic_t*x,u8 r){ mmio_w(x->phys,r); return mmio_r(x->phys+0x10); }
static void wreg(ioapic_t*x,u8 r,u32 v){ mmio_w(x->phys,r); mmio_w(x->phys+0x10,v); }

void ioapic_init(void){
    n=acpi_ioapic_count();
    if(n>16)n=16;
    for(u32 i=0;i<n;i++){
        const acpi_ioapic_t*a=acpi_ioapic(i);
        ios[i].phys=a->address;
        ios[i].gsi_base=a->gsi_base;
        ios[i].max_redir=(rreg(&ios[i],1)>>16)&0xff;
    }
}

u32 ioapic_count(void){ return n; }
const ioapic_t*ioapic_get(u32 i){ return i<n?&ios[i]:0; }

int ioapic_find_for_gsi(u32 gsi){
    for(u32 i=0;i<n;i++)
        if(gsi>=ios[i].gsi_base && gsi<=ios[i].gsi_base+ios[i].max_redir)
            return (int)i;
    return -1;
}

void ioapic_mask_gsi(u32 gsi){
    int k=ioapic_find_for_gsi(gsi); if(k<0)return;
    ioapic_t*x=&ios[k]; u32 pin=gsi-x->gsi_base;
    u8 r=(u8)(0x10+pin*2);
    wreg(x,r,rreg(x,r)|(1u<<16));
}

void ioapic_unmask_gsi(u32 gsi){
    int k=ioapic_find_for_gsi(gsi); if(k<0)return;
    ioapic_t*x=&ios[k]; u32 pin=gsi-x->gsi_base;
    u8 r=(u8)(0x10+pin*2);
    wreg(x,r,rreg(x,r)&~(1u<<16));
}

#ifdef LONGOS_DIAG_INPUT
u32 ioapic_redir_lo(u32 gsi){
    int k=ioapic_find_for_gsi(gsi); if(k<0)return 0xFFFFFFFF;
    ioapic_t*x=&ios[k]; u32 pin=gsi-x->gsi_base;
    return rreg(x,(u8)(0x10+pin*2));
}
#endif

void ioapic_route(u32 gsi,u8 vector,u8 dest,u8 flags){
    int k=ioapic_find_for_gsi(gsi); if(k<0)return;
    ioapic_t*x=&ios[k]; u32 pin=gsi-x->gsi_base;
    u8 r=(u8)(0x10+pin*2);
    u32 lo=vector;
    if(flags&1)lo|=1u<<13; /* active low */
    if(flags&2)lo|=1u<<15; /* level */
    wreg(x,r,lo);
    wreg(x,r+1,(u32)dest<<24);
}
