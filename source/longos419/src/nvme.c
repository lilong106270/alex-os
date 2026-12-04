#include "nvme.h"
#include "block.h"
#include "types.h"
#include "pci.h"
#include "msi.h"
#include "interrupt.h"
#include "apic.h"
#include "serial.h"

#define NV_CAP   0x00
#define NV_VS    0x08
#define NV_CC    0x14
#define NV_CSTS  0x1c
#define NV_AQA   0x24
#define NV_ASQ   0x28
#define NV_ACQ   0x30
#define NV_SQ0TDB 0x1000
#define NV_CQ0HDB 0x1004

#define NV_CC_EN      0x1u
#define NV_CC_IOSQES  (6u<<16)
#define NV_CC_IOCQES  (4u<<20)
#define NV_CSTS_RDY   0x1u
#define NV_CSTS_CFS   0x2u
#define NV_OP_DELETE_IO_SQ 0x00
#define NV_OP_CREATE_IO_CQ 0x05
#define NV_OP_CREATE_IO_SQ 0x01
#define NV_OP_IDENTIFY    0x06
#define NV_OP_WRITE       0x01
#define NV_OP_READ        0x02
#define NV_CID_ADMIN 1
#define NV_CID_IO 2
#define NV_ADMIN_Q 16
#define NV_IO_Q 64
#define NV_VECTOR 0x50
#define NV_PAGE 4096u

/* The current LongOS VM is identity-mapped for low physical memory.
   Keep DMA structures below that boundary and page aligned. */
static u8 admin_sq_mem[NV_ADMIN_Q*64] __attribute__((aligned(4096)));
static u8 admin_cq_mem[NV_ADMIN_Q*16] __attribute__((aligned(4096)));
static u8 io_sq_mem[NV_IO_Q*64] __attribute__((aligned(4096)));
static u8 io_cq_mem[NV_IO_Q*16] __attribute__((aligned(4096)));
static u8 identify_ctrl_mem[4096] __attribute__((aligned(4096)));
static u8 identify_ns_mem[4096] __attribute__((aligned(4096)));
static u8 read_bounce[131072] __attribute__((aligned(4096)));
static u64 prp_list[512] __attribute__((aligned(4096)));

typedef struct {u64 dw[8];} nvme_cmd_t;
typedef struct {u32 dw0;u32 rsvd;u16 sq_head;u16 sq_id;u16 cid;u16 status;} nvme_cqe_t;
typedef struct {volatile u8 *mmio;u64 cap;u32 vs;u32 page_size;u32 max_q_entries;u32 admin_sq_tail;u32 admin_cq_head;u8 admin_cq_phase;u16 io_sq_tail;u16 io_cq_head;u8 io_cq_phase;u16 next_cid;u16 wait_cid;bool wait_done;bool wait_ok;u32 nsid;u64 nsze;u32 lba_size;bool ready;bool has_namespace;} nvme_state_t;
static nvme_state_t ns;
static pci_device_t nvme_pci;
static bool nvme_pci_valid;
static u32 le32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);} 
static u64 le64(const u8*p){return (u64)le32(p)|((u64)le32(p+4)<<32);} 
static void set32(u8*p,u32 v){p[0]=v;p[1]=v>>8;p[2]=v>>16;p[3]=v>>24;}
static volatile u32 *reg32(u32 o){return (volatile u32*)(ns.mmio+o);} 
static volatile u64 *reg64(u32 o){return (volatile u64*)(ns.mmio+o);} 
static bool wait_rdy(bool want){for(u32 i=0;i<2000000;i++){u32 c=*reg32(NV_CSTS);if(c&NV_CSTS_CFS)return false;if(((c&NV_CSTS_RDY)!=0)==want)return true;}return false;}
static void zero(void*p,u32 n){u8*x=(u8*)p;for(u32 i=0;i<n;i++)x[i]=0;}
static void cmd_zero(nvme_cmd_t*c){zero(c,sizeof(*c));}
static bool admin_submit(nvme_cmd_t*c,void*data,u32 bytes){
    nvme_cmd_t *sq=(nvme_cmd_t*)admin_sq_mem; nvme_cqe_t*cq=(nvme_cqe_t*)admin_cq_mem;
    u16 cid=(u16)(++ns.next_cid); if(cid==0)cid=++ns.next_cid; c->dw[0]=(c->dw[0]&0xffffu)|((u64)cid<<16);
    if(data){c->dw[6]=(u64)(uptr)data;}
    sq[ns.admin_sq_tail%NV_ADMIN_Q]=*c; ns.admin_sq_tail=(ns.admin_sq_tail+1)%NV_ADMIN_Q; *reg32(NV_SQ0TDB)=ns.admin_sq_tail;
    for(u32 t=0;t<2000000;t++){nvme_cqe_t e=cq[ns.admin_cq_head];u16 st=e.status>>1;if(e.cid==cid && ((e.status&1)==ns.admin_cq_phase)){ns.admin_cq_head=(ns.admin_cq_head+1)%NV_ADMIN_Q;if(ns.admin_cq_head==0)ns.admin_cq_phase^=1;*reg32(NV_CQ0HDB)=ns.admin_cq_head;return st==0;}}
    return false;
}
static inline void pci_outl(u16 p,u32 v){__asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p));}
static u32 pci_cfg_rd(u8 b,u8 d,u8 f,u8 o){u32 a=0x80000000u|((u32)b<<16)|((u32)d<<11)|((u32)f<<8)|(o&0xfcu);pci_outl(0xcf8,a);u32 v;__asm__ volatile("inl %1,%0":"=a"(v):"Nd"((u16)0xcfc));return v;}
static void pci_cfg_wr(u8 b,u8 d,u8 f,u8 o,u32 v){u32 a=0x80000000u|((u32)b<<16)|((u32)d<<11)|((u32)f<<8)|(o&0xfcu);pci_outl(0xcf8,a);pci_outl(0xcfc,v);}
static void pci_enable_dma(void){u32 v=pci_cfg_rd(nvme_pci.bus,nvme_pci.dev,nvme_pci.func,4);v|=0x00000006u;pci_cfg_wr(nvme_pci.bus,nvme_pci.dev,nvme_pci.func,4,v);}
static bool identify(void){
    nvme_cmd_t c;cmd_zero(&c);c.dw[0]=NV_OP_IDENTIFY;c.dw[10]=1;c.dw[4]=(u64)(uptr)identify_ctrl_mem;zero(identify_ctrl_mem,4096);
    /* PRP1 is dword 6/7; command is 64 bytes. */
    c.dw[6]=(u64)(uptr)identify_ctrl_mem;c.dw[10]=1;c.dw[11]=0;
    if(!admin_submit(&c,0,4096))return false;
    u32 nn=le32(identify_ctrl_mem+516);if(!nn)return false;
    ns.nsid=1;cmd_zero(&c);c.dw[0]=NV_OP_IDENTIFY;c.dw[6]=(u64)(uptr)identify_ns_mem;c.dw[10]=0;c.dw[11]=ns.nsid;zero(identify_ns_mem,4096);
    if(!admin_submit(&c,0,4096))return false;
    ns.nsze=le64(identify_ns_mem+0);if(!ns.nsze)return false;
    u8 flbas=identify_ns_mem[26]&0xf;u32 off=128+(u32)flbas*4;u32 lbaf=le32(identify_ns_mem+off);u8 ds=(u8)(lbaf>>16);if(ds>12)return false;ns.lba_size=1u<<ds;if(ns.lba_size<512||ns.lba_size>4096)return false;ns.has_namespace=true;return true;
}
static bool create_queues(void){
    nvme_cmd_t c;cmd_zero(&c);c.dw[0]=NV_OP_CREATE_IO_CQ;c.dw[6]=(u64)(uptr)io_cq_mem;c.dw[10]=1|((NV_IO_Q-1)<<16);c.dw[11]=(1u<<16); if(!admin_submit(&c,0,0))return false;
    cmd_zero(&c);c.dw[0]=NV_OP_CREATE_IO_SQ;c.dw[6]=(u64)(uptr)io_sq_mem;c.dw[10]=1|((NV_IO_Q-1)<<16);c.dw[11]=1;c.dw[12]=1;if(!admin_submit(&c,0,0))return false;return true;
}
static void nvme_irq(frame*f){(void)f;nvme_cqe_t*cq=(nvme_cqe_t*)io_cq_mem;for(u32 guard=0;guard<NV_IO_Q;guard++){nvme_cqe_t e=cq[ns.io_cq_head];if((e.status&1)!=ns.io_cq_phase)break;u16 st=e.status>>1;u16 cid=e.cid;ns.io_cq_head=(ns.io_cq_head+1)%NV_IO_Q;if(ns.io_cq_head==0)ns.io_cq_phase^=1;u32 stride=4u<<((u32)((ns.cap>>32)&0xf));*reg32(0x1000+3u*stride)=ns.io_cq_head;if(cid==ns.wait_cid){ns.wait_ok=(st==0);ns.wait_done=true;}}apic_eoi();}
static bool io_read(u64 lba,u32 count,void*out){
 if(!ns.ready||!ns.has_namespace||!out||count==0||count>256||lba>=ns.nsze||lba+count>ns.nsze)return false;u64 bytes=(u64)count*ns.lba_size;if(bytes>sizeof(read_bounce))return false;zero(read_bounce,(u32)bytes);
 nvme_cmd_t c;cmd_zero(&c);c.dw[0]=NV_OP_READ;c.dw[1]=ns.nsid;u16 cid=(u16)(++ns.next_cid);if(!cid)cid=++ns.next_cid;c.dw[0]|=((u64)cid<<16);c.dw[6]=(u64)(uptr)read_bounce;c.dw[10]=lba;c.dw[11]=lba>>32;c.dw[12]=(count-1);
 u32 pages=(u32)((bytes+4095)/4096);if(pages>1){if(pages==2)c.dw[5]=(u64)(uptr)(read_bounce+4096);else{for(u32 i=0;i<pages-1;i++)prp_list[i]=(u64)(uptr)(read_bounce+(u64)(i+1)*4096);c.dw[5]=(u64)(uptr)prp_list;}}
 nvme_cmd_t*sq=(nvme_cmd_t*)io_sq_mem;ns.wait_cid=cid;ns.wait_done=false;ns.wait_ok=false;sq[ns.io_sq_tail]=c;ns.io_sq_tail=(ns.io_sq_tail+1)%NV_IO_Q;u32 stride=4u<<((u32)((ns.cap>>32)&0xf));*reg32(0x1000+2u*stride)=ns.io_sq_tail;
 for(u32 t=0;t<3000000;t++){if(ns.wait_done){if(!ns.wait_ok)return false;for(u64 i=0;i<bytes;i++)((u8*)out)[i]=read_bounce[i];return true;}__asm__ volatile("pause");}return false;
}
static bool io_write(u64 lba,u32 count,const void*in){
 if(!ns.ready||!ns.has_namespace||!in||count==0||count>256||lba>=ns.nsze||count>ns.nsze-lba)return false;
 u64 bytes=(u64)count*ns.lba_size;if(bytes>sizeof(read_bounce))return false;
 for(u64 i=0;i<bytes;i++)read_bounce[i]=((const u8*)in)[i];
 nvme_cmd_t c;cmd_zero(&c);c.dw[0]=NV_OP_WRITE;c.dw[1]=ns.nsid;u16 cid=(u16)(++ns.next_cid);if(!cid)cid=++ns.next_cid;c.dw[0]|=((u64)cid<<16);c.dw[6]=(u64)(uptr)read_bounce;c.dw[10]=lba;c.dw[11]=lba>>32;c.dw[12]=(count-1);
 u32 pages=(u32)((bytes+4095)/4096);if(pages>1){if(pages==2)c.dw[5]=(u64)(uptr)(read_bounce+4096);else{if(pages-1>512)return false;for(u32 i=0;i<pages-1;i++)prp_list[i]=(u64)(uptr)(read_bounce+(u64)(i+1)*4096);c.dw[5]=(u64)(uptr)prp_list;}}
 nvme_cmd_t*sq=(nvme_cmd_t*)io_sq_mem;ns.wait_cid=cid;ns.wait_done=false;ns.wait_ok=false;sq[ns.io_sq_tail]=c;ns.io_sq_tail=(ns.io_sq_tail+1)%NV_IO_Q;u32 stride=4u<<((u32)((ns.cap>>32)&0xf));*reg32(0x1000+2u*stride)=ns.io_sq_tail;
 for(u32 t=0;t<3000000;t++){if(ns.wait_done)return ns.wait_ok;__asm__ volatile("pause");}return false;
}
static bool io_flush(void){if(!ns.ready||!ns.has_namespace)return false;nvme_cmd_t c;cmd_zero(&c);c.dw[0]=0x00;c.dw[1]=ns.nsid;u16 cid=(u16)(++ns.next_cid);if(!cid)cid=++ns.next_cid;c.dw[0]|=((u64)cid<<16);nvme_cmd_t*sq=(nvme_cmd_t*)io_sq_mem;ns.wait_cid=cid;ns.wait_done=false;ns.wait_ok=false;sq[ns.io_sq_tail]=c;ns.io_sq_tail=(ns.io_sq_tail+1)%NV_IO_Q;u32 stride=4u<<((u32)((ns.cap>>32)&0xf));*reg32(0x1000+2u*stride)=ns.io_sq_tail;for(u32 t=0;t<3000000;t++){if(ns.wait_done)return ns.wait_ok;__asm__ volatile("pause");}return false;}
static bool block_flush(void*ctx){(void)ctx;return io_flush();}
static bool rd(u64 l,u32 n,void*b){if(!b||n==0)return false;return io_read(l,n,b);}static bool wr(u64 l,u32 n,const void*b){if(!b||n==0)return false;return io_write(l,n,b);}
bool nvme_probe(device_t*d){return d&&d->bus==DEV_BUS_PCI&&d->class_code==0x01&&d->subclass==0x08&&d->prog_if==0x02;}
bool nvme_start(device_t*d){
    if(!nvme_probe(d))return false;
    serial_text("[NVMe INIT] PCI class match\r\n");
    if(!d->mmio_base){serial_text("[NVMe INIT] FAIL BAR0 missing\r\n");return false;}
    serial_text("[NVMe INIT] BAR0 mapped; controller setup\r\n");
    nvme_pci.bus=d->pci_bus;nvme_pci.dev=d->pci_dev;nvme_pci.func=d->pci_func;nvme_pci.vendor=d->vendor_id;nvme_pci.device=d->device_id;nvme_pci_valid=true;pci_enable_dma();ns.mmio=(volatile u8*)(uptr)d->mmio_base;ns.cap=*reg64(NV_CAP);ns.vs=*reg32(NV_VS);ns.page_size=4096;ns.max_q_entries=NV_IO_Q;ns.ready=false;ns.has_namespace=false;ns.next_cid=10;
    if(!(*reg32(NV_CC)&NV_CC_EN)){if(!wait_rdy(false)){serial_text("[NVMe INIT] FAIL controller not disabled/ready timeout\r\n");return false;}}else{*reg32(NV_CC)&=~NV_CC_EN;if(!wait_rdy(false)){serial_text("[NVMe INIT] FAIL disable timeout\r\n");return false;}}
    zero(admin_sq_mem,sizeof(admin_sq_mem));zero(admin_cq_mem,sizeof(admin_cq_mem));zero(io_sq_mem,sizeof(io_sq_mem));zero(io_cq_mem,sizeof(io_cq_mem));ns.admin_sq_tail=0;ns.admin_cq_head=0;ns.admin_cq_phase=1;ns.io_sq_tail=0;ns.io_cq_head=0;ns.io_cq_phase=1;
    *reg32(NV_AQA)=((NV_ADMIN_Q-1)<<16)|(NV_ADMIN_Q-1);*reg64(NV_ASQ)=(u64)(uptr)admin_sq_mem;*reg64(NV_ACQ)=(u64)(uptr)admin_cq_mem;*reg32(NV_CC)=NV_CC_EN|NV_CC_IOSQES|NV_CC_IOCQES;if(!wait_rdy(true)){serial_text("[NVMe INIT] FAIL enable timeout/CFS\r\n");return false;}
    serial_text("[NVMe INIT] controller ready; identify namespace\r\n");
    if(!identify()){serial_text("[NVMe INIT] FAIL identify controller/namespace\r\n");return false;}
    serial_text("[NVMe INIT] namespace identified; enable MSI\r\n");
    if(pci_msi_enable(&nvme_pci,NV_VECTOR,0)!=0){serial_text("[NVMe INIT] FAIL MSI enable\r\n");return false;}
    if(!create_queues()){serial_text("[NVMe INIT] FAIL create I/O queues\r\n");return false;}
    interrupt_register(NV_VECTOR,nvme_irq);ns.ready=true;d->driver_data=&ns;
    block_device_t b={0,ns.lba_size,ns.nsze,rd,wr,0,block_flush};
    if(!block_register(&b)){ns.ready=false;serial_text("[NVMe INIT] FAIL block registry full\r\n");return false;}
    serial_text("[NVMe INIT] PASS namespace sectors=");serial_hex64(ns.nsze);serial_text(" lba_size=");serial_hex32(ns.lba_size);serial_text("\r\n");
    return true;
}
void nvme_stop(device_t*d){if(d&&d->driver_data)((nvme_state_t*)d->driver_data)->ready=false;ns.ready=false;}
bool nvme_ready(void){return ns.ready;}const char*nvme_status(void){if(ns.ready)return "NVMe READY / Admin+I/O queues / namespace 1";return "NVMe not ready";}
driver_t nvme_driver={"nvme",nvme_probe,nvme_start,nvme_stop};
