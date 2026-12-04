#include "acpi.h"
typedef struct __attribute__((packed)){char sig[8];u8 cs;u8 oem[6];u8 rev;u32 rsdt,len;u64 xsdt;u8 ecs;u8 r[3];} R;
typedef struct __attribute__((packed)){char sig[4];u32 len;u8 rev,cs;u8 rest[28];} H;
static bool sig(const char*a,const char*b){for(int i=0;i<4;i++)if(a[i]!=b[i])return false;return true;}
/* AML table registry for the hwprobe touchpad scan (see acpi.h). */
static const u8 *aml_dsdt; static u32 aml_dsdt_len;
#define AML_SSDT_MAX 8
static const u8 *aml_ssdt[AML_SSDT_MAX]; static u32 aml_ssdt_len[AML_SSDT_MAX];
static u32 aml_ssdt_n;
u32 acpi_aml_table_count(void){ return (aml_dsdt ? 1 : 0) + aml_ssdt_n; }
const u8 *acpi_aml_table(u32 i, u32 *len){
    if(i == 0 && aml_dsdt){ if(len) *len = aml_dsdt_len; return aml_dsdt; }
    u32 k = aml_dsdt ? i - 1 : i;
    if(k < aml_ssdt_n){ if(len) *len = aml_ssdt_len[k]; return aml_ssdt[k]; }
    if(len) *len = 0;
    return 0;
}
static bool sum(const u8*p,u32 n){u8 s=0;for(u32 i=0;i<n;i++)s+=p[i];return s==0;}
static void parse_madt_extra(void *madt);
void acpi_parse_fadt(H*t);
void acpi_parse_hpet(H*t);
bool acpi_parse(void*x,acpi_info*a){if(!x||!a)return false;R*r=x;if(r->rev<2||r->len<36||!sum((u8*)r,36))return false;H*h=(H*)(uptr)r->xsdt;if(!h||!sig(h->sig,"XSDT")||h->len<36||!sum((u8*)h,h->len))return false;a->lapic=a->ioapic=a->gsi_base=a->ioapic_count=a->iso_count=0;bool ok=false;u32 n=(h->len-36)/8;u64*e=(u64*)((u8*)h+36);for(u32 i=0;i<n;i++){H*t=(H*)(uptr)e[i];if(!t||!sum((u8*)t,t->len))continue;if(sig(t->sig,"SSDT")&&aml_ssdt_n<AML_SSDT_MAX){aml_ssdt[aml_ssdt_n]=(const u8*)t;aml_ssdt_len[aml_ssdt_n]=t->len;aml_ssdt_n++;}if(sig(t->sig,"FACP")){acpi_parse_fadt(t);continue;}if(sig(t->sig,"HPET")){acpi_parse_hpet(t);continue;}if(!sig(t->sig,"APIC")||t->len<44)continue;parse_madt_extra(t);u8*p=(u8*)t+36;u32 left=t->len-36;a->lapic=*(u32*)p;p+=8;left-=8;while(left>=2){u8 ty=p[0],l=p[1];if(l<2||l>left)break;if(ty==1&&l>=12&&a->ioapic_count==0){a->ioapic=*(u32*)(p+2);a->gsi_base=*(u32*)(p+8);a->ioapic_count=1;}else if(ty==2&&l>=10&&a->iso_count<MAXISO){u32 j=a->iso_count++;a->iso[j].irq=p[3];a->iso[j].flags=*(u16*)(p+8);a->iso[j].gsi=*(u32*)(p+4);}p+=l;left-=l;}if(a->ioapic_count)ok=true;}return ok;}
u32 irq_gsi(const acpi_info*a,u8 irq,u16*f){if(f)*f=0;if(a)for(u32 i=0;i<a->iso_count;i++)if(a->iso[i].irq==irq){if(f)*f=a->iso[i].flags;return a->iso[i].gsi;}return irq;}

/* Alex OS 2.5 multi-IOAPIC/MADT cache. */
static acpi_ioapic_t lios[16]; static u32 lion;
static u32 cpuids[16]; static u32 cpun;
static u32 lapic_id_cache;
static u32 madt_checksum_ok(const u8 *p,u32 n){u8 s=0;for(u32 i=0;i<n;i++)s+=(u8)p[i];return s==0;}
static void parse_madt_extra(void *madt){
    if(!madt)return;
    u8 *p=(u8*)madt; u32 len=*(u32*)(p+4); if(len<44||!madt_checksum_ok(p,len))return;
    lapic_id_cache=*(u32*)(p+36);
    u32 o=44;lion=0;cpun=0;
    while(o+2<=len){
        u8 ty=p[o], sz=p[o+1]; if(sz<2||o+sz>len)break;
        if(ty==0 && sz>=8){
            /* Processor Local APIC: [2]=UID, [3]=APIC ID, [4..7]=flags (bit0 enabled) */
            u32 fl=*(u32*)(p+o+4);
            if((fl&1)&&cpun<16){bool dup=false;for(u32 k=0;k<cpun;k++)if(cpuids[k]==p[o+3])dup=true;if(!dup)cpuids[cpun++]=(u32)p[o+3];}
        } else if(ty==1 && sz>=12 && lion<16){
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
u32 acpi_cpu_count(void){return cpun;}
u32 acpi_cpu_id(u32 i){return i<cpun?cpuids[i]:0;}

/* ---- FADT + \_S5 capture for ACPI poweroff ----
   acpi_parse walks every XSDT entry; the FADT gives the PM1 control
   block ports, and the DSDT's \_S5 package gives the S5 sleep type
   values. acpi_poweroff writes SLP_TYP|SLP_EN to PM1a (and PM1b). */
static u32 pm1a_port, pm1b_port; static u8 s5_typa, s5_typb; static bool s5_found;
static u32 rd32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static u64 rd64(const u8*p){return (u64)rd32(p)|((u64)rd32(p+4)<<32);}
static void scan_s5(const u8*d,u32 len){
 if(!d||len<40)return;
 for(u32 i=0;i+6<len;i++){
  if(d[i]=='_'&&d[i+1]=='S'&&d[i+2]=='5'&&d[i+3]=='_'&&d[i+4]==0x12){
   u32 o=i+5; u8 b=d[o];
   if((b>>6)==0)o+=1; else if((b>>6)==1)o+=2; else if((b>>6)==2)o+=3; else o+=4;
   if(o>=len)return;
   o++; /* NumElements */
   u8 vals[2]={0,0};
   for(int k=0;k<2;k++){
    if(o>=len)return;
    if(d[o]==0x0a){ if(o+1>=len)return; vals[k]=d[o+1]; o+=2; }
    else if(d[o]==0x00){ vals[k]=0; o+=1; }
    else if(d[o]==0x01){ vals[k]=1; o+=1; }
    else return;
   }
   s5_typa=vals[0]; s5_typb=vals[1]; s5_found=true; return;
  }
 }
}

/* ---- HPET (O27): base address from the ACPI HPET table; the period
   is read from the MMIO capability register on demand. ---- */
static u64 hpet_addr;
void acpi_parse_hpet(H*t){
 const u8*b=(const u8*)t;
 if(t->len<52)return;
 /* GAS at offset 40: space(1) width(1) offset(1) access(1) addr(8) */
 if(b[40]==0) hpet_addr=rd64(b+44);
}
bool hpet_present(void){ return hpet_addr != 0; }
u64 hpet_address(void){ return hpet_addr; }
u32 hpet_period_fs(void){
 if(!hpet_addr) return 0;
 volatile u64 *cap = (volatile u64 *)(uptr)hpet_addr;
 return (u32)(*cap >> 32);
}
void acpi_parse_fadt(H*t){
 u32 len=t->len; const u8*b=(const u8*)t;
 if(len<92)return;
 pm1a_port=rd32(b+64); pm1b_port=rd32(b+68);
 const u8*dsdt=(const u8*)(uptr)rd32(b+40);
 if((u64)(uptr)dsdt>=0x100000000ULL)dsdt=0;
 if(len>=148){ u64 x=rd64(b+140); if(x&&x<0x100000000ULL&&!(x&0xf))dsdt=(const u8*)(uptr)x; }   /* X_DSDT at 140 */
 if(len>=180){ /* X_PM1a_CNT_BLK GAS at 168: space, width, offset, access, u64 addr at +4 */
  const u8*g=b+168;
  if(g[0]==1&&rd64(g+4)&&rd64(g+4)<0x10000)pm1a_port=(u32)rd64(g+4);
 }
 if(dsdt&&dsdt[0]=='D'&&dsdt[1]=='S'&&dsdt[2]=='D'&&dsdt[3]=='T'){scan_s5(dsdt,rd32(dsdt+4));aml_dsdt=dsdt;aml_dsdt_len=rd32(dsdt+4);}
}
static inline void outw(u16 p,u16 v){__asm__ volatile("outw %0,%1"::"a"(v),"Nd"(p));}
bool acpi_poweroff(void){
 if(!pm1a_port||!s5_found)return false;
 outw((u16)pm1a_port,(u16)(((u16)s5_typa<<10)|(1u<<13)));
 if(pm1b_port)outw((u16)pm1b_port,(u16)(((u16)s5_typb<<10)|(1u<<13)));
 return true;
}
