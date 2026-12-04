#include "acpi.h"
typedef struct __attribute__((packed)){char sig[8];u8 cs;u8 oem[6];u8 rev;u32 rsdt,len;u64 xsdt;u8 ecs;u8 r[3];} R;
typedef struct __attribute__((packed)){char sig[4];u32 len;u8 rev,cs;u8 rest[28];} H;
static bool sig(const char*a,const char*b){for(int i=0;i<4;i++)if(a[i]!=b[i])return false;return true;}
static bool sum(const u8*p,u32 n){u8 s=0;for(u32 i=0;i<n;i++)s+=p[i];return s==0;}
bool acpi_parse(void*x,acpi_info*a){if(!x||!a)return false;R*r=x;if(r->rev<2||r->len<36||!sum((u8*)r,36))return false;H*h=(H*)(uptr)r->xsdt;if(!h||!sig(h->sig,"XSDT")||h->len<36||!sum((u8*)h,h->len))return false;a->lapic=a->ioapic=a->gsi_base=a->ioapic_count=a->iso_count=0;u32 n=(h->len-36)/8;u64*e=(u64*)((u8*)h+36);for(u32 i=0;i<n;i++){H*t=(H*)(uptr)e[i];if(!t||!sig(t->sig,"APIC")||t->len<44||!sum((u8*)t,t->len))continue;u8*p=(u8*)t+36;u32 left=t->len-36;a->lapic=*(u32*)p;p+=8;left-=8;while(left>=2){u8 ty=p[0],l=p[1];if(l<2||l>left)break;if(ty==1&&l>=12&&a->ioapic_count==0){a->ioapic=*(u32*)(p+2);a->gsi_base=*(u32*)(p+8);a->ioapic_count=1;}else if(ty==2&&l>=10&&a->iso_count<MAXISO){u32 j=a->iso_count++;a->iso[j].irq=p[3];a->iso[j].flags=*(u16*)(p+8);a->iso[j].gsi=*(u32*)(p+4);}p+=l;left-=l;}return a->ioapic_count!=0;}return false;}
u32 irq_gsi(const acpi_info*a,u8 irq,u16*f){if(f)*f=0;if(a)for(u32 i=0;i<a->iso_count;i++)if(a->iso[i].irq==irq){if(f)*f=a->iso[i].flags;return a->iso[i].gsi;}return irq;}

/* LongOS 2.5 multi-IOAPIC/MADT cache. */
static acpi_ioapic_t lios[16]; static u32 lion;
static u32 lapic_id_cache;
static u32 madt_checksum_ok(const u8 *p,u32 n){u8 s=0;for(u32 i=0;i<n;i++)s+=(u8)p[i];return s==0;}
static void parse_madt_extra(void *madt){
    if(!madt)return;
    u8 *p=(u8*)madt; u32 len=*(u32*)(p+4); if(len<44||!madt_checksum_ok(p,len))return;
    lapic_id_cache=*(u32*)(p+36);
    u32 o=44;lion=0;
    while(o+2<=len){
        u8 ty=p[o], sz=p[o+1]; if(sz<2||o+sz>len)break;
        if(ty==1 && sz>=12 && lion<16){
            lios[lion].address=*(u32*)(p+4+o);
            lios[lion].gsi_base=*(u32*)(p+8+o); lion++;
        } else if(ty==5 && sz>=12) {
            /* Local APIC Address Override */
            lapic_id_cache=(u32)(*(u64*)(p+4+o));
        }
        o+=sz;
    }
}
u32 acpi_ioapic_count(void){return lion;}
const acpi_ioapic_t *acpi_ioapic(u32 i){return i<lion?&lios[i]:0;}
u32 acpi_lapic_id(void){return lapic_id_cache;}
