#include "ahci.h"
#include "block.h"
#include "types.h"
#include "serial.h"

/* AHCI (SATA) driver: one HBA, ports scanned from the Port
   Implemented register; each populated ATA port becomes a block
   device. Synchronous polling like the NVMe driver (single command
   slot per port), DMA via one PRDT entry per <=128-sector chunk. */

#define HBA_CAP   0x00
#define HBA_GHC   0x04
#define HBA_PI    0x0c
#define PORT_BASE 0x100
#define P_CLB  0x00
#define P_FB   0x08
#define P_IS   0x10
#define P_IE   0x14
#define P_CMD  0x18
#define P_TFD  0x20
#define P_SIG  0x24
#define P_SSTS 0x28
#define P_SCTL 0x2c
#define P_SERR 0x30
#define P_SACT 0x34
#define P_CI   0x38
#define CMD_ST  (1u<<0)
#define CMD_FRE (1u<<4)
#define CMD_FR  (1u<<14)
#define CMD_CR  (1u<<15)
#define TFD_BSY 0x80u
#define TFD_DRQ 0x08u
#define AHCI_MAX_PORTS 8

typedef struct {
    volatile u8 *hba; u32 port; u32 idx; u32 cap;
    u8 *cmdlist, *rcvfis, *cmdtbl, *bounce, *idbuf;
    u64 sectors; bool ready; bool ncq; u32 qdepth; bool atapi;
} ahci_port_t;

static u8 cmdlist_mem[AHCI_MAX_PORTS][1024] __attribute__((aligned(1024)));
static u8 rcvfis_mem[AHCI_MAX_PORTS][256] __attribute__((aligned(256)));
static u8 cmdtbl_mem[AHCI_MAX_PORTS][512] __attribute__((aligned(128)));
static u8 bounce_mem[AHCI_MAX_PORTS][131072] __attribute__((aligned(4096)));
static u8 idbuf_mem[AHCI_MAX_PORTS][512] __attribute__((aligned(512)));
static ahci_port_t ports[AHCI_MAX_PORTS]; static u32 port_n;
/* s124 NCQ probe resources: per-tag command table + 1-sector buffer */
#define NCQ_TAGS 4
static u8 ncq_tbl[AHCI_MAX_PORTS][NCQ_TAGS][512] __attribute__((aligned(128)));
static u8 ncq_buf[AHCI_MAX_PORTS][NCQ_TAGS][512] __attribute__((aligned(512)));
static u8 ncq_save[NCQ_TAGS][512];

static void zero(void*p,u32 n){u8*x=(u8*)p;for(u32 i=0;i<n;i++)x[i]=0;}
static u32 r32(volatile u8*b,u32 o){return *(volatile u32*)(b+o);}
static void w32(volatile u8*b,u32 o,u32 v){*(volatile u32*)(b+o)=v;}
static void w64(volatile u8*b,u32 o,u64 v){*(volatile u64*)(b+o)=v;}
static volatile u8 *pbase(ahci_port_t*p){return p->hba+PORT_BASE+p->port*0x80;}
static void spin(u32 n){for(u32 i=0;i<n;i++)__asm__ volatile("pause");}

static inline void pci_outl(u16 p,u32 v){__asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p));}
static u32 pci_cfg_rd(u8 b,u8 d,u8 f,u8 o){u32 a=0x80000000u|((u32)b<<16)|((u32)d<<11)|((u32)f<<8)|(o&0xfcu);pci_outl(0xcf8,a);u32 v;__asm__ volatile("inl %1,%0":"=a"(v):"Nd"((u16)0xcfc));return v;}
static void pci_cfg_wr(u8 b,u8 d,u8 f,u8 o,u32 v){u32 a=0x80000000u|((u32)b<<16)|((u32)d<<11)|((u32)f<<8)|(o&0xfcu);pci_outl(0xcf8,a);pci_outl(0xcfc,v);}

static bool port_wait_idle(ahci_port_t*p){
    volatile u8*b=pbase(p);
    for(u32 t=0;t<3000000;t++){ if(!(r32(b,P_TFD)&(TFD_BSY|TFD_DRQ)))return true; spin(1); }
    return false;
}
/* Issue the prepared command on slot 0 and poll for completion. */
static bool port_issue(ahci_port_t*p){
    volatile u8*b=pbase(p);
    if(!port_wait_idle(p))return false;
    w32(b,P_IS,0xffffffffu);
    w32(b,P_CI,1);
    for(u32 t=0;t<5000000;t++){
        if(!(r32(b,P_CI)&1))break;
        if(r32(b,P_IS)&(1u<<30))return false;   /* task file error */
        spin(1);
        if(t==4999999)return false;
    }
    if(r32(b,P_IS)&(1u<<30))return false;
    if(r32(b,P_TFD)&1)return false;              /* ERR bit */
    return true;
}
/* Build a host-to-device register FIS in the command table. */
static void make_fis(ahci_port_t*p,u8 cmd,u64 lba,u16 count,u8 features){
    u8*f=p->cmdtbl; zero(f,512);
    f[0]=0x27;                 /* register H2D FIS */
    f[1]=0x80;                 /* C bit: command update */
    f[2]=cmd; f[3]=features;
    f[4]=(u8)lba; f[5]=(u8)(lba>>8); f[6]=(u8)(lba>>16); f[7]=0x40;
    f[8]=(u8)(lba>>24); f[9]=(u8)(lba>>32); f[10]=(u8)(lba>>40);
    f[12]=(u8)count; f[13]=(u8)(count>>8);
}
static void set_cmdhdr(ahci_port_t*p,bool write,u32 prdt_bytes){
    u32*h=(u32*)p->cmdlist; zero(p->cmdlist,1024);
    h[0]=(5u) | (write?(1u<<6):0) | (1u<<16);   /* CFL=5, write flag, PRDTL=1 */
    h[1]=0; h[2]=(u32)(uptr)p->cmdtbl; h[3]=(u32)((u64)(uptr)p->cmdtbl>>32);
    /* PRDT at cmdtbl+0x80: data base, then byte count (bytes-1) */
    u32*q=(u32*)(p->cmdtbl+0x80);
    q[0]=(u32)(uptr)p->bounce; q[1]=(u32)((u64)(uptr)p->bounce>>32); q[2]=0; q[3]=(prdt_bytes-1);
}
static bool port_identify(ahci_port_t*p){
    make_fis(p,0xec,0,0,0);
    u32*q=(u32*)(p->cmdtbl+0x80);
    set_cmdhdr(p,false,512);
    q[0]=(u32)(uptr)p->idbuf; q[1]=(u32)((u64)(uptr)p->idbuf>>32); q[2]=0; q[3]=511;
    if(!port_issue(p))return false;
    const u16*id=(const u16*)p->idbuf;
    u64 s48=(u64)id[100]|((u64)id[101]<<16)|((u64)id[102]<<32)|((u64)id[103]<<48);
    u32 s28=(u32)id[60]|((u32)id[61]<<16);
    p->ncq=ahci_ncq_supported(p->cap,id[76]);
    p->qdepth=ahci_queue_depth(id[75]);
    bool lba48=(id[83]&(1<<10))!=0;
    p->sectors=lba48&&s48?s48:s28;
    return p->sectors>0;
}
static bool port_rw(ahci_port_t*p,u64 lba,u32 count,void*buf,bool write){
    if(!p->ready||count==0||count>255||lba+count>p->sectors)return false;
    u32 bytes=count*512;
    if(write)for(u32 i=0;i<bytes;i++)p->bounce[i]=((const u8*)buf)[i];
    make_fis(p,write?0x35:0x25,lba,(u16)count,0);
    set_cmdhdr(p,write,bytes);
    if(!port_issue(p))return false;
    if(!write)for(u32 i=0;i<bytes;i++)((u8*)buf)[i]=p->bounce[i];
    return true;
}
static bool port_op(ahci_port_t*p,u64 lba,u32 count,void*buf,bool write){
    while(count){
        u32 n=count>128?128:count;
        if(!port_rw(p,lba,n,buf,write))return false;
        lba+=n; count-=n; buf=(u8*)buf+(u64)n*512;
    }
    return true;
}

/* s124: NCQ (FPDMA QUEUED) multi-tag issue: build NCQ_TAGS command
   headers, set PxSACT+PxCI for all tags at once, poll both clear.
   One sector per tag at base_lba+tag, data in ncq_buf[idx][tag]. */
static bool ncq_issue(ahci_port_t*p,u64 base_lba,bool write){
    volatile u8*b=pbase(p);
    if(!port_wait_idle(p))return false;
    zero(p->cmdlist,1024);
    for(u32 tag=0;tag<NCQ_TAGS;tag++){
        u8*tbl=ncq_tbl[p->idx][tag]; zero(tbl,512);
        u64 lba=base_lba+tag;
        tbl[0]=0x27; tbl[1]=0x80; tbl[2]=write?0x61:0x60;
        tbl[3]=1;                       /* features = sector count */
        tbl[4]=(u8)lba; tbl[5]=(u8)(lba>>8); tbl[6]=(u8)(lba>>16); tbl[7]=0x40;
        tbl[8]=(u8)(lba>>24); tbl[9]=(u8)(lba>>32); tbl[10]=(u8)(lba>>40);
        tbl[12]=ahci_ncq_tag_field(tag); tbl[13]=0;
        u32*h=(u32*)(p->cmdlist+tag*32);
        h[0]=5u|(write?(1u<<6):0)|(1u<<16); h[1]=0;
        h[2]=(u32)(uptr)tbl; h[3]=(u32)((u64)(uptr)tbl>>32);
        u32*q=(u32*)(tbl+0x80);
        q[0]=(u32)(uptr)ncq_buf[p->idx][tag];
        q[1]=(u32)((u64)(uptr)ncq_buf[p->idx][tag]>>32);
        q[2]=0; q[3]=511;
    }
    w32(b,P_IS,0xffffffffu);
    w32(b,P_SACT,(1u<<NCQ_TAGS)-1);
    w32(b,P_CI,(1u<<NCQ_TAGS)-1);
    for(u32 t=0;t<5000000;t++){
        if(!(r32(b,P_CI)&((1u<<NCQ_TAGS)-1))&&!(r32(b,P_SACT)&((1u<<NCQ_TAGS)-1)))break;
        if(r32(b,P_IS)&(1u<<30))return false;
        spin(1);
        if(t==4999999)return false;
    }
    if(r32(b,P_IS)&(1u<<30))return false;
    if(r32(b,P_TFD)&1)return false;
    return true;
}
/* s124 selftest, UAS s113口径: small disks only, last NCQ_TAGS
   sectors, pattern write via NCQ, read back via NCQ, restore. */
static void ncq_probe(ahci_port_t*p){
    if(!p->ncq){serial_text("[AHCI] NCQ SKIP unsupported\r\n");return;}
    if(p->sectors>0x40000||p->sectors<8){
        serial_text("[AHCI] NCQ SKIP large disk depth=");serial_hex32(p->qdepth);serial_text("\r\n");return;
    }
    u64 base=p->sectors-NCQ_TAGS;
    if(!port_op(p,base,NCQ_TAGS,ncq_save,false)){
        serial_text("[AHCI] NCQ FAIL save-read\r\n");return;
    }
    for(u32 tag=0;tag<NCQ_TAGS;tag++)
        for(u32 i=0;i<512;i++)ncq_buf[p->idx][tag][i]=(u8)(0x5a^(tag*31+i*7));
    bool ok=ncq_issue(p,base,true);
    if(ok){
        for(u32 tag=0;tag<NCQ_TAGS;tag++)zero(ncq_buf[p->idx][tag],512);
        ok=ncq_issue(p,base,false);
    }
    if(ok)for(u32 tag=0;tag<NCQ_TAGS&&ok;tag++)
        for(u32 i=0;i<512;i++)
            if(ncq_buf[p->idx][tag][i]!=(u8)(0x5a^(tag*31+i*7)))ok=false;
    bool restored=port_op(p,base,NCQ_TAGS,ncq_save,true);
    if(ok&&restored){
        serial_text("[AHCI] NCQ PASS tags=");serial_hex32(NCQ_TAGS);
        serial_text(" depth=");serial_hex32(p->qdepth);serial_text("\r\n");
    }else{
        serial_text("[AHCI] NCQ FAIL restored=");serial_hex32(restored?1:0);serial_text("\r\n");
    }
}
/* s125: ATAPI PACKET command (0xA0) over DMA. CDB at cmdtbl+0x40,
   cmdhdr A bit (bit5), byte-count limit in FIS LBA mid/high. */
static bool atapi_packet(ahci_port_t*p,const u8*cdb,u32 bytes){
    u8*f=p->cmdtbl; zero(f,512);
    f[0]=0x27; f[1]=0x80; f[2]=0xA0; f[3]=1;      /* PACKET, DMA */
    f[5]=(u8)bytes; f[6]=(u8)(bytes>>8);          /* byte-count limit */
    for(u32 i=0;i<12;i++)f[0x40+i]=cdb[i];
    u32*h=(u32*)p->cmdlist; zero(p->cmdlist,1024);
    h[0]=5u|(1u<<5)|(1u<<16);                     /* CFL=5, A, PRDTL=1 */
    h[1]=0; h[2]=(u32)(uptr)p->cmdtbl; h[3]=(u32)((u64)(uptr)p->cmdtbl>>32);
    u32*q=(u32*)(p->cmdtbl+0x80);
    q[0]=(u32)(uptr)p->bounce; q[1]=(u32)((u64)(uptr)p->bounce>>32);
    q[2]=0; q[3]=bytes?bytes-1:0;
    return port_issue(p);
}
static bool atapi_read(ahci_port_t*p,u64 lba,u32 count,void*buf){
    if(!p->atapi||count==0||count>64||lba+count>p->sectors)return false;
    u8 cdb[12]; ahci_atapi_cdb_read10(cdb,(u32)lba,(u16)count);
    if(!atapi_packet(p,cdb,count*2048))return false;
    for(u32 i=0;i<count*2048;i++)((u8*)buf)[i]=p->bounce[i];
    return true;
}
static bool atapi_rd(block_device_t*self,u64 l,u32 n,void*b){
    ahci_port_t*p=self?self->ctx:0; if(!p||!b)return false;
    while(n){u32 c=n>64?64:n; if(!atapi_read(p,l,c,b))return false;
        l+=c;n-=c;b=(u8*)b+(u64)c*2048;}
    return true;
}
static bool atapi_wr(block_device_t*self,u64 l,u32 n,const void*b){
    (void)self;(void)l;(void)n;(void)b; return false;   /* optical: read-only */
}
static bool atapi_probe(ahci_port_t*p){
    u8 cdb[12];
    for(u32 i=0;i<12;i++)cdb[i]=0;
    cdb[0]=0x12; cdb[4]=36;                        /* INQUIRY */
    if(!atapi_packet(p,cdb,36))return false;
    for(u32 i=0;i<12;i++)cdb[i]=0;
    cdb[0]=0x25;                                   /* READ CAPACITY */
    if(!atapi_packet(p,cdb,8))return false;
    p->sectors=ahci_atapi_capacity_sectors(p->bounce);
    if(!p->sectors)return false;
    static u8 sec0[2048];
    bool rdok=atapi_read(p,0,1,sec0);
    const char*magic="ALEXCD125"; bool mok=rdok;
    for(u32 k=0;k<9;k++)if(sec0[k]!=(u8)magic[k])mok=false;
    serial_text("[AHCI ATAPI] PASS sectors=");serial_hex64(p->sectors);
    serial_text(" magic=");serial_hex32(mok?1:0);serial_text("\r\n");
    return true;
}
static bool port_flush(ahci_port_t*p){
    make_fis(p,0xea,0,0,0);
    u32*h=(u32*)p->cmdlist; zero(p->cmdlist,1024);
    h[0]=5u; h[2]=(u32)(uptr)p->cmdtbl; h[3]=(u32)((u64)(uptr)p->cmdtbl>>32);
    return port_issue(p);
}
static bool block_flush(void*ctx){ahci_port_t*p=ctx;return p&&port_flush(p);}
static bool rd(block_device_t*self,u64 l,u32 n,void*b){ahci_port_t*p=self?self->ctx:0;if(!p||!b)return false;return port_op(p,l,n,b,false);}
static bool wr(block_device_t*self,u64 l,u32 n,const void*b){ahci_port_t*p=self?self->ctx:0;if(!p||!b)return false;return port_op(p,l,n,(void*)b,true);}

static bool port_init(ahci_port_t*p){
    volatile u8*b=pbase(p);
    /* Presence fast path: DET==0 means no device on the link. Give a
       short grace period for link training, but never run the full
       COMRESET wait for an empty port (10 empty ports used to cost
       tens of seconds of spin time under TCG). */
    u32 det=r32(b,P_SSTS)&0xf;
    if(det==0){
        for(u32 t=0;t<200000;t++){ det=r32(b,P_SSTS)&0xf; if(det)break; spin(1); }
        if(det==0)return false;
    }
    u32 cmd=r32(b,P_CMD);
    w32(b,P_CMD,cmd&~CMD_ST);
    for(u32 t=0;t<1000000&&(r32(b,P_CMD)&CMD_CR);t++)spin(1);
    w64(b,P_CLB,(u64)(uptr)p->cmdlist);
    w64(b,P_FB,(u64)(uptr)p->rcvfis);
    w32(b,P_SERR,0xffffffffu);
    w32(b,P_IS,0xffffffffu);
    w32(b,P_IE,0);
    w32(b,P_CMD,(r32(b,P_CMD)|CMD_FRE));
    /* device present? otherwise pulse a COMRESET */
    if((r32(b,P_SSTS)&0xf)!=3){
        w32(b,P_SCTL,(r32(b,P_SCTL)&~0xf)|1);
        spin(200000);
        w32(b,P_SCTL,r32(b,P_SCTL)&~0xf);
        for(u32 t=0;t<2000000&&(r32(b,P_SSTS)&0xf)!=3;t++)spin(1);
    }
    if((r32(b,P_SSTS)&0xf)!=3)return false;
    u32 sig=r32(b,P_SIG);
    if(!ahci_sig_ata(sig)&&!ahci_sig_atapi(sig))return false;
    p->atapi=ahci_sig_atapi(sig);
    w32(b,P_CMD,r32(b,P_CMD)|CMD_ST);
    if(p->atapi){
        if(!atapi_probe(p)){w32(b,P_CMD,r32(b,P_CMD)&~CMD_ST);return false;}
    }else if(!port_identify(p)){w32(b,P_CMD,r32(b,P_CMD)&~CMD_ST);return false;}
    p->ready=true;
    return true;
}

bool ahci_probe(device_t*d){return d&&d->bus==DEV_BUS_PCI&&d->class_code==0x01&&d->subclass==0x06&&d->prog_if==0x01;}
bool ahci_start(device_t*d){
    if(!ahci_probe(d))return false;
    serial_text("[AHCI INIT] PCI class match\r\n");
    /* ABAR is BAR5, read straight from config space */
    u32 bar5=pci_cfg_rd(d->pci_bus,d->pci_dev,d->pci_func,0x24);
    if(!bar5||(bar5&1)){serial_text("[AHCI INIT] FAIL BAR5 missing/IO\r\n");return false;}
    u32 cmd=pci_cfg_rd(d->pci_bus,d->pci_dev,d->pci_func,4);
    pci_cfg_wr(d->pci_bus,d->pci_dev,d->pci_func,4,cmd|0x00000006u);
    volatile u8*hba=(volatile u8*)(uptr)(bar5&~0xfu);
    w32(hba,HBA_GHC,r32(hba,HBA_GHC)|(1u<<31));          /* AHCI enable */
    u32 pi=r32(hba,HBA_PI);
    bool any=false;
    for(u32 i=0;i<32&&port_n<AHCI_MAX_PORTS;i++){
        if(!(pi&(1u<<i)))continue;
        ahci_port_t*p=&ports[port_n];
        zero(p,sizeof(*p));
        p->hba=hba; p->port=i; p->idx=port_n; p->cap=r32(hba,HBA_CAP);
        p->cmdlist=cmdlist_mem[port_n]; p->rcvfis=rcvfis_mem[port_n]; p->cmdtbl=cmdtbl_mem[port_n];
        p->bounce=bounce_mem[port_n]; p->idbuf=idbuf_mem[port_n];
        zero(p->cmdlist,1024); zero(p->rcvfis,256);
        if(!port_init(p)){serial_text("[AHCI INIT] port ");serial_hex32(i);serial_text(" no ATA disk\r\n");continue;}
        if(!p->atapi)ncq_probe(p);
        block_device_t bd=p->atapi
            ? (block_device_t){0,2048,p->sectors,atapi_rd,atapi_wr,p,0}
            : (block_device_t){0,512,p->sectors,rd,wr,p,block_flush};
        if(!block_register(&bd)){serial_text("[AHCI INIT] FAIL block registry full\r\n");return false;}
        port_n++; any=true;
        serial_text("[AHCI INIT] PASS port ");serial_hex32(i);serial_text(" sectors=");serial_hex64(p->sectors);serial_text("\r\n");
    }
    if(!any)serial_text("[AHCI INIT] no disks found\r\n");
    return any;
}
void ahci_stop(device_t*d){(void)d;}
driver_t ahci_driver={"ahci",ahci_probe,ahci_start,ahci_stop};
