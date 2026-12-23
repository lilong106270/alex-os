#include "acpi.h"
#include "serial.h"   /* s100: [ACPI-PRT] evidence */
static void acpi_prt_scan_all(void);
static void acpi_link_scan_all(void); /* s109 */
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
/* s141 P7: XSDT retained for acpi_find_table. */
static const u8 *xsdt_table;
const u8 *acpi_find_table(const char sig4[4], u32 *len_out){
    if(len_out) *len_out = 0;
    if(!xsdt_table) return 0;
    u32 xlen = *(const u32 *)(xsdt_table + 4);
    if(xlen < 36) return 0;
    u32 n = (xlen - 36) / 8;
    const u64 *e = (const u64 *)(xsdt_table + 36);
    for(u32 i = 0; i < n; i++){
        const u8 *t = (const u8 *)(uptr)e[i];
        if(!t) continue;
        u32 tlen = *(const u32 *)(t + 4);
        if(tlen < 36 || !sum(t, tlen)) continue;
        bool m = true;
        for(int k = 0; k < 4; k++) if(t[k] != (u8)sig4[k]) m = false;
        if(m){ if(len_out) *len_out = tlen; return t; }
    }
    return 0;
}
static void parse_madt_extra(void *madt);
void acpi_parse_fadt(H*t);
void acpi_parse_hpet(H*t);
bool acpi_parse(void*x,acpi_info*a){if(!x||!a)return false;R*r=x;if(r->rev<2||r->len<36||!sum((u8*)r,36))return false;H*h=(H*)(uptr)r->xsdt;if(!h||!sig(h->sig,"XSDT")||h->len<36||!sum((u8*)h,h->len))return false;xsdt_table=(const u8*)h;a->lapic=a->ioapic=a->gsi_base=a->ioapic_count=a->iso_count=0;bool ok=false;u32 n=(h->len-36)/8;u64*e=(u64*)((u8*)h+36);for(u32 i=0;i<n;i++){H*t=(H*)(uptr)e[i];if(!t||!sum((u8*)t,t->len))continue;if(sig(t->sig,"SSDT")&&aml_ssdt_n<AML_SSDT_MAX){aml_ssdt[aml_ssdt_n]=(const u8*)t;aml_ssdt_len[aml_ssdt_n]=t->len;aml_ssdt_n++;}if(sig(t->sig,"FACP")){acpi_parse_fadt(t);continue;}if(sig(t->sig,"HPET")){acpi_parse_hpet(t);continue;}if(!sig(t->sig,"APIC")||t->len<44)continue;parse_madt_extra(t);u8*p=(u8*)t+36;u32 left=t->len-36;a->lapic=*(u32*)p;p+=8;left-=8;while(left>=2){u8 ty=p[0],l=p[1];if(l<2||l>left)break;if(ty==1&&l>=12&&a->ioapic_count==0){a->ioapic=*(u32*)(p+2);a->gsi_base=*(u32*)(p+8);a->ioapic_count=1;}else if(ty==2&&l>=10&&a->iso_count<MAXISO){u32 j=a->iso_count++;a->iso[j].irq=p[3];a->iso[j].flags=*(u16*)(p+8);a->iso[j].gsi=*(u32*)(p+4);}p+=l;left-=l;}if(a->ioapic_count)ok=true;}acpi_prt_scan_all();return ok;}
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

/* ---- s100 P7: ACPI _PRT (PCI interrupt routing) ----
   AML scanner, not a full interpreter: find "_PRT" name segments,
   then the first Package within a short window whose elements all
   parse as routing entries {Address, Pin, Source, SourceIndex}
   (Name(_PRT, Package) and Method(_PRT){ Return(Package) } both
   fit). Validation is strict -- every element must be a 4-package
   of integers / a name -- so a false "_PRT" byte pattern inside
   other data does not register. Link-device sources keep their
   last NameSeg; resolving them through _CRS is the next step. */
static acpi_prt_entry_t prt_tab[ACPI_PRT_MAX];
static acpi_link_t link_tab[ACPI_LINK_MAX]; /* s109 fwd */
static u32 link_n;
static u32 prt_n, prt_overflow_n;

static u32 prt_pkglen(const u8 *p, u32 len, u32 pos, u32 *hdr) {
    if (pos >= len) return 0;
    u8 b = p[pos];
    u32 follow = b >> 6;
    if (pos + 1 + follow > len) return 0;
    u32 v;
    if (!follow) v = b & 0x3F;
    else {
        v = b & 0x0F;
        for (u32 i = 0; i < follow; i++) v |= (u32)p[pos + 1 + i] << (4 + 8 * i);
    }
    *hdr = 1 + follow;
    return v;
}
/* integer object; returns bytes consumed or 0 */
static u32 prt_int(const u8 *p, u32 len, u32 pos, u64 *val) {
    if (pos >= len) return 0;
    switch (p[pos]) {
    case 0x00: *val = 0; return 1;
    case 0x01: *val = 1; return 1;
    case 0xFF: *val = ~0ULL; return 1;
    case 0x0A: if (pos + 2 > len) return 0; *val = p[pos + 1]; return 2;
    case 0x0B: if (pos + 3 > len) return 0; *val = p[pos + 1] | ((u32)p[pos + 2] << 8); return 3;
    case 0x0C: if (pos + 5 > len) return 0; *val = rd32(p + pos + 1); return 5;
    case 0x0E: if (pos + 9 > len) return 0; *val = rd64(p + pos + 1); return 9;
    default: return 0;
    }
}
static bool prt_nameseg_char(u8 c, bool first) {
    if (c >= 'A' && c <= 'Z') return true;
    if (c == '_') return true;
    if (!first && c >= '0' && c <= '9') return true;
    return false;
}
/* NameString; copies last NameSeg into seg[5]; bytes or 0 */
static u32 prt_name(const u8 *p, u32 len, u32 pos, char seg[5]) {
    u32 o = pos;
    while (o < len && (p[o] == '\\' || p[o] == '^')) o++;
    if (o >= len) return 0;
    u32 count;
    if (p[o] == 0x2E) { count = 2; o++; }              /* DualNamePrefix */
    else if (p[o] == 0x2F) {                            /* MultiNamePrefix */
        if (o + 1 >= len) return 0;
        count = p[o + 1]; o += 2;
        if (!count || count > 16) return 0;
    } else count = 1;
    if (o + count * 4 > len) return 0;
    for (u32 i = 0; i < count; i++)
        for (u32 k = 0; k < 4; k++)
            if (!prt_nameseg_char(p[o + i * 4 + k], k == 0)) return 0;
    for (u32 k = 0; k < 4; k++) seg[k] = (char)p[o + (count - 1) * 4 + k];
    seg[4] = 0;
    return (o + count * 4) - pos;
}
/* one routing entry package at pos; bytes consumed or 0 */
static u32 prt_entry_pkg(const u8 *p, u32 len, u32 pos, acpi_prt_entry_t *e) {
    if (pos >= len || p[pos] != 0x12) return 0;         /* PackageOp */
    u32 hdr = 0, plen = prt_pkglen(p, len, pos + 1, &hdr);
    if (!plen || pos + 1 + plen > len) return 0;
    u32 o = pos + 1 + hdr;
    if (o >= len || p[o] != 4) return 0;                /* NumElements */
    o++;
    u64 addr, pin, sidx;
    u32 c = prt_int(p, len, o, &addr); if (!c) return 0; o += c;
    c = prt_int(p, len, o, &pin); if (!c) return 0; o += c;
    if (pin > 3) return 0;
    e->address = (u32)addr; e->pin = (u8)pin;
    e->gsi_valid = false; e->gsi = 0; e->source[0] = 0;
    u64 src;
    c = prt_int(p, len, o, &src);
    if (c) { e->gsi_valid = true; e->gsi = (u32)src; o += c; }
    else {
        c = prt_name(p, len, o, e->source);
        if (!c) return 0;
        o += c;
    }
    c = prt_int(p, len, o, &sidx); if (!c) return 0; o += c;
    e->source_index = (u32)sidx;
    if (o != pos + 1 + plen) return 0;
    return 1 + plen;
}
u32 acpi_prt_parse_aml(const u8 *aml, u32 len, acpi_prt_entry_t *out,
                       u32 max, u32 *overflow) {
    if (!aml || !out) return 0;
    /* Q35/real firmware: _PRT is often a Method returning a named
     * package (APRT/PPRT) defined elsewhere, so scan every Package
     * and keep those whose elements all validate as routing
     * entries. Strict shape (4-package, pin 0..3, plausible PCI
     * address) keeps false positives out. PIC (link-sourced) and
     * APIC (GSI) variants of the same slot dedupe, GSI wins. */
    u32 added = 0;
    for (u32 j = 0; j + 2 < len; j++) {
        if (aml[j] != 0x12) continue;                   /* PackageOp */
        u32 hdr = 0, plen = prt_pkglen(aml, len, j + 1, &hdr);
        if (!plen || j + 1 + plen > len) continue;
        u32 o = j + 1 + hdr;
        if (o >= len) continue;
        u32 num = aml[o++];
        if (num < 4 || num > 512) continue;   /* Q35 PRTA: 128 entries */
        u32 oo = o; bool ok = true;
        for (u32 k = 0; k < num; k++) {
            acpi_prt_entry_t e;
            u32 c = prt_entry_pkg(aml, len, oo, &e);
            if (!c) { ok = false; break; }
            u32 dev = e.address >> 16, func = e.address & 0xFFFF;
            if (dev >= 32 || (func != 0xFFFF && func >= 8)) { ok = false; break; }
            oo += c;
        }
        if (!ok || oo != j + 1 + plen) continue;
        oo = o;
        for (u32 k = 0; k < num; k++) {
            acpi_prt_entry_t e;
            oo += prt_entry_pkg(aml, len, oo, &e);
            bool dup = false;
            for (u32 m = 0; m < added; m++) {
                if (out[m].address == e.address && out[m].pin == e.pin) {
                    if (!out[m].gsi_valid && e.gsi_valid) out[m] = e;
                    dup = true; break;
                }
            }
            if (dup) continue;
            if (added < max) out[added++] = e;
            else if (overflow) (*overflow)++;
        }
        j += plen;   /* skip past this package */
    }
    return added;
}
static void acpi_prt_scan_all(void) {
    prt_n = 0; prt_overflow_n = 0;
    u32 nt = acpi_aml_table_count();
    for (u32 t = 0; t < nt; t++) {
        u32 len = 0;
        const u8 *tab = acpi_aml_table(t, &len);
        if (!tab || len <= 36) continue;
        prt_n += acpi_prt_parse_aml(tab + 36, len - 36,
                                    prt_tab + prt_n,
                                    ACPI_PRT_MAX - prt_n, &prt_overflow_n);
    }
    serial_text("[ACPI-PRT] count="); serial_hex32(prt_n);
    serial_text(" overflow="); serial_hex32(prt_overflow_n);
    serial_text(" tables="); serial_hex32(nt);
    serial_text("\r\n");
    acpi_link_scan_all();   /* s109: resolve _PRT link sources */
}
u32 acpi_prt_count(void) { return prt_n; }
u32 acpi_prt_overflow(void) { return prt_overflow_n; }
const acpi_prt_entry_t *acpi_prt_entry(u32 i) {
    return i < prt_n ? &prt_tab[i] : 0;
}
int acpi_prt_gsi(u32 dev, u32 func, u32 pin) {
    for (u32 i = 0; i < prt_n; i++) {
        const acpi_prt_entry_t *e = &prt_tab[i];
        if ((e->address >> 16) != dev || e->pin != pin) continue;
        u32 f = e->address & 0xFFFF;
        if (f != 0xFFFF && f != func) continue;
        if (e->gsi_valid) return (int)e->gsi;
        for (u32 li = 0; li < link_n; li++) {   /* s109 link _CRS */
            const acpi_link_t *lk = &link_tab[li];
            bool same = true;
            for (int m = 0; m < 4; m++)
                if (lk->name[m] != e->source[m]) same = false;
            if (same && e->source_index < lk->irq_n)
                return (int)lk->irqs[e->source_index];
        }
        return -1;
    }
    return -1;
}

/* ---- s109 P7: link-device _CRS IRQ resolution ---- */
static u32 link_overflow_n;

u32 acpi_crs_irq_list(const u8 *res, u32 len, u32 *out, u32 max) {
    u32 n = 0, o = 0;
    while (o < len) {
        u8 tag = res[o];
        if (tag == 0x79) break;                    /* End Tag */
        if (tag & 0x80) {                          /* large resource */
            if (o + 3 > len) break;
            u32 rl = res[o + 1] | ((u32)res[o + 2] << 8);
            if (o + 3 + rl > len) break;
            if (tag == 0x89 && rl >= 2) {          /* Extended IRQ */
                u32 cnt = res[o + 4];
                for (u32 i = 0; i < cnt && o + 5 + i * 4 + 4 <= o + 3 + rl; i++)
                    if (n < max) out[n++] = rd32(res + o + 5 + i * 4);
            }
            o += 3 + rl;
        } else {                                   /* small resource */
            u32 rl = tag & 0x07;
            if (o + 1 + rl > len) break;
            if ((tag & 0xF8) == 0x20 && rl >= 2) { /* IRQ descriptor */
                u32 mask = res[o + 1] | ((u32)res[o + 2] << 8);
                for (u32 i = 0; i < 16; i++)
                    if ((mask & (1u << i)) && n < max) out[n++] = i;
            }
            o += 1 + rl;
        }
    }
    return n;
}

/* Buffer object at pos (0x11 pkglen size-int bytes): resource
 * bytes pointer/length via out params; returns bytes consumed. */
static u32 crs_buffer(const u8 *p, u32 len, u32 pos,
                      const u8 **res, u32 *res_len) {
    if (pos >= len || p[pos] != 0x11) return 0;
    u32 hdr = 0, plen = prt_pkglen(p, len, pos + 1, &hdr);
    if (!plen || pos + 1 + plen > len) return 0;
    u32 o = pos + 1 + hdr;
    u64 sz = 0;
    u32 c = prt_int(p, len, o, &sz);
    if (!c) return 0;
    o += c;
    u32 avail = (pos + 1 + plen) - o;
    *res = p + o;
    *res_len = (u32)sz < avail ? (u32)sz : avail;
    return 1 + plen;
}

u32 acpi_link_parse_aml(const u8 *aml, u32 len, acpi_link_t *out,
                        u32 max, u32 *overflow) {
    u32 added = 0;
    for (u32 i = 0; i + 8 < len; i++) {
        if (aml[i] != 0x5B || aml[i + 1] != 0x82) continue;  /* DeviceOp */
        u32 hdr = 0, plen = prt_pkglen(aml, len, i + 2, &hdr);
        if (!plen || i + 2 + plen > len) continue;
        u32 o = i + 2 + hdr;
        char seg[5];
        u32 c = prt_name(aml, len, o, seg);
        if (!c) continue;
        u32 dev_end = i + 2 + plen;
        /* find _CRS buffer inside this device package */
        for (u32 j = o + c; j + 5 < dev_end; j++) {
            if (aml[j] != '_' || aml[j+1] != 'C' || aml[j+2] != 'R' || aml[j+3] != 'S')
                continue;
            /* Buffer may follow directly (Name) or after ReturnOp */
            for (u32 k = j + 4; k < dev_end && k < j + 12; k++) {
                const u8 *res = 0; u32 res_len = 0;
                if (!crs_buffer(aml, len, k, &res, &res_len)) continue;
                u32 irqs[8];
                u32 n = acpi_crs_irq_list(res, res_len, irqs, 8);
                if (!n) break;
                if (added >= max) { if (overflow) (*overflow)++; break; }
                acpi_link_t *e = &out[added++];
                for (int m = 0; m < 5; m++) e->name[m] = seg[m];
                e->irq_n = n;
                for (u32 m = 0; m < n; m++) e->irqs[m] = irqs[m];
                break;
            }
            break;
        }
    }
    return added;
}

static void acpi_link_scan_all(void) {
    link_n = 0; link_overflow_n = 0;
    u32 nt = acpi_aml_table_count();
    for (u32 t = 0; t < nt; t++) {
        u32 len = 0;
        const u8 *tab = acpi_aml_table(t, &len);
        if (!tab || len <= 36) continue;
        link_n += acpi_link_parse_aml(tab + 36, len - 36,
                                      link_tab + link_n,
                                      ACPI_LINK_MAX - link_n,
                                      &link_overflow_n);
    }
    serial_text("[ACPI-LINK] count="); serial_hex32(link_n);
    serial_text(" overflow="); serial_hex32(link_overflow_n);
    serial_text("\r\n");
}
u32 acpi_link_count(void) { return link_n; }
const acpi_link_t *acpi_link(u32 i) { return i < link_n ? &link_tab[i] : 0; }
