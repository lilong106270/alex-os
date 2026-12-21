#include "nvme.h"
#include "block.h"
#include "types.h"
#include "pci.h"
#include "msi.h"
#include "interrupt.h"
#include "apic.h"
#include "serial.h"
#include "sched.h"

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
#define NV_OP_FLUSH       0x00
#define NV_ADMIN_Q 16
#define NV_IO_Q 64
#define NV_IO_QUEUES 2 /* s115 multi-queue */
#define NV_VECTOR 0x50
#define NV_MAX_CTRL 4
#define NV_MAX_NS_PER 8

/* Per-controller driver state (O2: the pre-O2 driver was a singleton,
   so a second NVMe controller on a real machine was invisible). DMA
   structures live in static pools: identity-mapped, page aligned. */
typedef struct {u64 dw[8];} nvme_cmd_t;
typedef struct {u32 dw0;u32 rsvd;u16 sq_head;u16 sq_id;u16 cid;u16 status;} nvme_cqe_t;
typedef struct nvme_ctrl {
    volatile u8 *mmio; u64 cap; u32 vs;
    u32 admin_sq_tail, admin_cq_head; u8 admin_cq_phase;
    u16 io_sq_tail[NV_IO_QUEUES], io_cq_head[NV_IO_QUEUES];
    u8 io_cq_phase[NV_IO_QUEUES]; u32 mq; u32 rr; /* s115 */
    u16 next_cid; u16 wait_cid; bool wait_done; bool wait_ok;
    u64 ns_size[NV_MAX_NS_PER]; u32 ns_lba[NV_MAX_NS_PER]; u32 ns_count;
    bool ready; bool irq_on; u8 bus, dev, func;
    u8 *admin_sq, *admin_cq, *io_sq[NV_IO_QUEUES], *io_cq[NV_IO_QUEUES];
    u8 *id_ctrl, *id_ns, *bounce; u64 *prp;
} nvme_ctrl_t;
typedef struct { nvme_ctrl_t *c; u32 nsid; } nvme_nsref_t;

/* Slice stride is one full page for every pool: slice 0 of an aligned
   array is page-aligned, but a 1024/256-byte slice 1 is not, and the
   controller rejects misaligned queue bases at enable time (CFS). */
static u8 admin_sq_mem[NV_MAX_CTRL][4096] __attribute__((aligned(4096)));
static u8 admin_cq_mem[NV_MAX_CTRL][4096] __attribute__((aligned(4096)));
static u8 io_sq_mem[NV_MAX_CTRL][NV_IO_QUEUES][NV_IO_Q*64] __attribute__((aligned(4096)));
static u8 io_cq_mem[NV_MAX_CTRL][NV_IO_QUEUES][4096] __attribute__((aligned(4096)));
static u8 id_ctrl_mem[NV_MAX_CTRL][4096] __attribute__((aligned(4096)));
static u8 id_ns_mem[NV_MAX_CTRL][4096] __attribute__((aligned(4096)));
static u8 bounce_mem[NV_MAX_CTRL][131072] __attribute__((aligned(4096)));
static u64 prp_mem[NV_MAX_CTRL][512] __attribute__((aligned(4096)));
static nvme_ctrl_t ctrls[NV_MAX_CTRL]; static u32 ctrl_n;
static nvme_nsref_t nsrefs[NV_MAX_CTRL*NV_MAX_NS_PER]; static u32 nsref_n;

static u32 le32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static u64 le64(const u8*p){return (u64)le32(p)|((u64)le32(p+4)<<32);}
static void zero(void*p,u32 n){u8*x=(u8*)p;for(u32 i=0;i<n;i++)x[i]=0;}
static volatile u32 *reg32(nvme_ctrl_t*c,u32 o){return (volatile u32*)(c->mmio+o);}
static volatile u64 *reg64(nvme_ctrl_t*c,u32 o){return (volatile u64*)(c->mmio+o);}
static bool wait_rdy(nvme_ctrl_t*c,bool want){for(u32 i=0;i<2000000;i++){u32 s=*reg32(c,NV_CSTS);if(s&NV_CSTS_CFS)return false;if(((s&NV_CSTS_RDY)!=0)==want)return true;}return false;}
static void cmd_zero(nvme_cmd_t*x){zero(x,sizeof(*x));}
static u32 admin_last_dw0;
static bool admin_submit(nvme_ctrl_t*c,nvme_cmd_t*cmd,void*data){
    nvme_cmd_t *sq=(nvme_cmd_t*)c->admin_sq; nvme_cqe_t*cq=(nvme_cqe_t*)c->admin_cq;
    u16 cid=(u16)(++c->next_cid); if(cid==0)cid=++c->next_cid; cmd->dw[0]=(cmd->dw[0]&~0xffff0000ULL)|((u64)cid<<16);
    if(data)cmd->dw[3]=(u64)(uptr)data;
    sq[c->admin_sq_tail%NV_ADMIN_Q]=*cmd; c->admin_sq_tail=(c->admin_sq_tail+1)%NV_ADMIN_Q; *reg32(c,NV_SQ0TDB)=c->admin_sq_tail;
    for(u32 t=0;t<2000000;t++){nvme_cqe_t e=cq[c->admin_cq_head];u16 st=e.status>>1;if(e.cid==cid && ((e.status&1)==c->admin_cq_phase)){admin_last_dw0=e.dw0;c->admin_cq_head=(c->admin_cq_head+1)%NV_ADMIN_Q;if(c->admin_cq_head==0)c->admin_cq_phase^=1;*reg32(c,NV_CQ0HDB)=c->admin_cq_head;return st==0;}}
    return false;
}
static inline void pci_outl(u16 p,u32 v){__asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p));}
static u32 pci_cfg_rd(u8 b,u8 d,u8 f,u8 o){u32 a=0x80000000u|((u32)b<<16)|((u32)d<<11)|((u32)f<<8)|(o&0xfcu);pci_outl(0xcf8,a);u32 v;__asm__ volatile("inl %1,%0":"=a"(v):"Nd"((u16)0xcfc));return v;}
static void pci_cfg_wr(u8 b,u8 d,u8 f,u8 o,u32 v){u32 a=0x80000000u|((u32)b<<16)|((u32)d<<11)|((u32)f<<8)|(o&0xfcu);pci_outl(0xcf8,a);pci_outl(0xcfc,v);}
static void pci_enable_dma(nvme_ctrl_t*c){u32 v=pci_cfg_rd(c->bus,c->dev,c->func,4);v|=0x00000006u;pci_cfg_wr(c->bus,c->dev,c->func,4,v);}
static bool identify(nvme_ctrl_t*c){
    nvme_cmd_t cmd;cmd_zero(&cmd);cmd.dw[0]=NV_OP_IDENTIFY;cmd.dw[3]=(u64)(uptr)c->id_ctrl;cmd.dw[5]=1;zero(c->id_ctrl,4096);
    if(!admin_submit(c,&cmd,0))return false;
    u32 nn=le32(c->id_ctrl+516);if(!nn)return false;
    if(nn>NV_MAX_NS_PER)nn=NV_MAX_NS_PER;
    c->ns_count=0;
    for(u32 id=1;id<=nn;id++){
        cmd_zero(&cmd);cmd.dw[0]=NV_OP_IDENTIFY|((u64)id<<32);cmd.dw[3]=(u64)(uptr)c->id_ns;cmd.dw[5]=0;zero(c->id_ns,4096);
        if(!admin_submit(c,&cmd,0))continue;
        u64 sz=le64(c->id_ns+0);if(!sz)continue;
        u8 flbas=c->id_ns[26]&0xf;u32 off=128+(u32)flbas*4;u32 lbaf=le32(c->id_ns+off);u8 ds=(u8)(lbaf>>16);if(ds>12)continue;u32 lba=1u<<ds;if(lba<512||lba>4096)continue;
        c->ns_size[id-1]=sz;c->ns_lba[id-1]=lba;c->ns_count=id;
        serial_text("[NVMe INIT] namespace ");serial_hex32(id);serial_text(" sectors=");serial_hex64(sz);serial_text("\r\n");
    }
    return c->ns_count>0;
}
/* s115: request NV_IO_QUEUES IO queue pairs (Set Features FID 0x07
 * Number of Queues), honour the allocated count, create each pair.
 * Falls back to a single pair if the controller allocates one. */
static bool create_queues(nvme_ctrl_t*c){
    nvme_cmd_t cmd;cmd_zero(&cmd);
    cmd.dw[0]=0x09; /* Set Features */
    cmd.dw[5]=0x07; /* FID Number of Queues */
    cmd.dw[6]=((u64)(NV_IO_QUEUES-1)<<16)|(NV_IO_QUEUES-1);
    u32 alloc=1;
    if(admin_submit(c,&cmd,0)){
        u32 nsqa=(admin_last_dw0&0xffff)+1, ncqa=((admin_last_dw0>>16)&0xffff)+1;
        alloc=nsqa<ncqa?nsqa:ncqa;
        if(alloc>NV_IO_QUEUES)alloc=NV_IO_QUEUES;
        if(!alloc)alloc=1;
    }
    c->mq=alloc;
    for(u32 q=1;q<=alloc;q++){
        cmd_zero(&cmd);cmd.dw[0]=NV_OP_CREATE_IO_CQ;cmd.dw[3]=(u64)(uptr)c->io_cq[q-1];
        cmd.dw[5]=(u64)(q|((NV_IO_Q-1)<<16))|((u64)(c->irq_on?3:1)<<32);
        if(!admin_submit(c,&cmd,0)){if(q==1)return false;c->mq=q-1;break;}
        cmd_zero(&cmd);cmd.dw[0]=NV_OP_CREATE_IO_SQ;cmd.dw[3]=(u64)(uptr)c->io_sq[q-1];
        cmd.dw[5]=(u64)(q|((NV_IO_Q-1)<<16))|((u64)((q<<16)|1u)<<32);
        if(!admin_submit(c,&cmd,0)){if(q==1)return false;c->mq=q-1;break;}
    }
    serial_text("[NVMe INIT] mq=");serial_hex32(c->mq);
    serial_text(" io-queues\r\n");
    return c->mq>=1;
}
/* s115: single-consumer poll across all IO CQs (submitting context
 * only; the IRQ handler stays count-only). Doorbell for CQ qid q is
 * 0x1000+(2q+1)*stride, SQ qid q is 0x1000+2q*stride. */
static void poll_io_cq(nvme_ctrl_t*c){
    u32 stride=4u<<((u32)((c->cap>>32)&0xf));
    for(u32 q=0;q<c->mq;q++){
        nvme_cqe_t*cq=(nvme_cqe_t*)c->io_cq[q];
        for(u32 guard=0;guard<NV_IO_Q;guard++){
            nvme_cqe_t e=cq[c->io_cq_head[q]];
            if((e.status&1)!=c->io_cq_phase[q])break;
            u16 st=e.status>>1;u16 cid=e.cid;
            c->io_cq_head[q]=(c->io_cq_head[q]+1)%NV_IO_Q;
            if(c->io_cq_head[q]==0)c->io_cq_phase[q]^=1;
            *reg32(c,0x1000+(2u*(q+1)+1u)*stride)=c->io_cq_head[q];
            if(cid==c->wait_cid){c->wait_ok=(st==0);c->wait_done=true;}
        }
    }
}
static volatile u32 nvme_irqs;
/* Count-only handler: completions are consumed solely by the
   submitting context's poll loop. Polling the CQ here as well raced
   that loop (two consumers advancing io_cq_head/phase), which is how
   the first MSI-X run broke storagetest; the interrupt stays a live,
   counted signal and the single-consumer invariant is restored. */
static void nvme_irq(frame*f){(void)f;nvme_irqs++;apic_eoi();}
u32 nvme_irq_count(void){return nvme_irqs;}
static bool io_op_impl(nvme_ctrl_t*c,u32 nsid,u32 op,u64 lba,u32 count,void*buf,bool is_write){
 if(!c->ready||nsid<1||nsid>c->ns_count||count==0||count>256)return false;u64 nsze=c->ns_size[nsid-1];u32 lba_size=c->ns_lba[nsid-1];if(lba>=nsze||count>nsze-lba)return false;u64 bytes=(u64)count*lba_size;if(bytes>131072)return false;
 if(is_write){for(u64 i=0;i<bytes;i++)c->bounce[i]=((const u8*)buf)[i];}else zero(c->bounce,(u32)bytes);
 nvme_cmd_t cmd;cmd_zero(&cmd);cmd.dw[0]=op|((u64)nsid<<32);u16 cid=(u16)(++c->next_cid);if(!cid)cid=++c->next_cid;cmd.dw[0]|=((u64)cid<<16);cmd.dw[3]=(u64)(uptr)c->bounce;cmd.dw[5]=(u64)lba;cmd.dw[6]=(count-1);
 u32 pages=(u32)((bytes+4095)/4096);if(pages>1){if(pages==2)cmd.dw[4]=(u64)(uptr)(c->bounce+4096);else{for(u32 i=0;i<pages-1;i++)c->prp[i]=(u64)(uptr)(c->bounce+(u64)(i+1)*4096);cmd.dw[4]=(u64)(uptr)c->prp;}}
 u32 q=c->mq?(c->rr++%c->mq):0; /* s115 round-robin IO queue */
 nvme_cmd_t*sq=(nvme_cmd_t*)c->io_sq[q];c->wait_cid=cid;c->wait_done=false;c->wait_ok=false;sq[c->io_sq_tail[q]]=cmd;c->io_sq_tail[q]=(c->io_sq_tail[q]+1)%NV_IO_Q;u32 stride=4u<<((u32)((c->cap>>32)&0xf));*reg32(c,0x1000+2u*(q+1)*stride)=c->io_sq_tail[q];
 for(u32 t=0;t<3000000;t++){poll_io_cq(c);if(c->wait_done){if(!c->wait_ok)return false;if(!is_write)for(u64 i=0;i<bytes;i++)((u8*)buf)[i]=c->bounce[i];return true;}__asm__ volatile("pause");}return false;
}
/* P9-close (o102): one controller = one shared bounce buffer, one SQ
   tail, one wait_cid - io_op was never reentrant, exactly the A-7
   hazard fs_lock documents, but raw block users (install/update)
   bypass fs_lock. svc (o147) made concurrent LX disk activity a
   permanent condition, and an install racing a service spawn lost
   exactly one KA.EFI sector and failed its verify read. Serialize
   every I/O transaction with the same recursive sleep mutex pattern
   as fs_lock (incl. dead-owner steal for killed LX threads). */
static volatile int io_mtx_gate;
static volatile int io_mtx_owner = -1;
static volatile int io_mtx_depth;
static void io_lock(void){
 int me = sched_current_tid();
 for(;;){
  while(__sync_lock_test_and_set(&io_mtx_gate, 1)) { }
  if(io_mtx_owner == me){ io_mtx_depth++; __sync_lock_release(&io_mtx_gate); return; }
  if(io_mtx_owner == -1){ io_mtx_owner = me; io_mtx_depth = 1; __sync_lock_release(&io_mtx_gate); return; }
  if(io_mtx_owner != me && (sched_state_of(io_mtx_owner) == 0 || sched_state_of(io_mtx_owner) == 2)){ io_mtx_owner = me; io_mtx_depth = 1; __sync_lock_release(&io_mtx_gate); return; }
  __sync_lock_release(&io_mtx_gate);
  thread_sleep_ticks(1);
 }
}
static void io_unlock(void){
 while(__sync_lock_test_and_set(&io_mtx_gate, 1)) { }
 if(io_mtx_owner == sched_current_tid() && --io_mtx_depth <= 0){ io_mtx_depth = 0; io_mtx_owner = -1; }
 __sync_lock_release(&io_mtx_gate);
}
static bool io_op(nvme_ctrl_t*c,u32 nsid,u32 op,u64 lba,u32 count,void*buf,bool is_write){
 io_lock(); bool r = io_op_impl(c,nsid,op,lba,count,buf,is_write); io_unlock(); return r;
}
static bool io_flush_impl(nvme_ctrl_t*c,u32 nsid){
 if(!c->ready||nsid<1||nsid>c->ns_count)return false;
 nvme_cmd_t cmd;cmd_zero(&cmd);cmd.dw[0]=NV_OP_FLUSH|((u64)nsid<<32);u16 cid=(u16)(++c->next_cid);if(!cid)cid=++c->next_cid;cmd.dw[0]|=((u64)cid<<16);
 u32 q=c->mq?(c->rr++%c->mq):0;
 nvme_cmd_t*sq=(nvme_cmd_t*)c->io_sq[q];c->wait_cid=cid;c->wait_done=false;c->wait_ok=false;sq[c->io_sq_tail[q]]=cmd;c->io_sq_tail[q]=(c->io_sq_tail[q]+1)%NV_IO_Q;u32 stride=4u<<((u32)((c->cap>>32)&0xf));*reg32(c,0x1000+2u*(q+1)*stride)=c->io_sq_tail[q];
 for(u32 t=0;t<3000000;t++){poll_io_cq(c);if(c->wait_done)return c->wait_ok;__asm__ volatile("pause");}return false;
}
static bool io_flush(nvme_ctrl_t*c,u32 nsid){ io_lock(); bool r = io_flush_impl(c,nsid); io_unlock(); return r; }
static bool block_flush(void*ctx){nvme_nsref_t*r=ctx;return r&&io_flush(r->c,r->nsid);}
static bool rd(block_device_t*self,u64 l,u32 n,void*b){nvme_nsref_t*r=self?self->ctx:0;if(!r||!b||n==0)return false;return io_op(r->c,r->nsid,NV_OP_READ,l,n,b,false);}
static bool wr(block_device_t*self,u64 l,u32 n,const void*b){nvme_nsref_t*r=self?self->ctx:0;if(!r||!b||n==0)return false;return io_op(r->c,r->nsid,NV_OP_WRITE,l,n,(void*)b,true);}
bool nvme_probe(device_t*d){return d&&d->bus==DEV_BUS_PCI&&d->class_code==0x01&&d->subclass==0x08&&d->prog_if==0x02;}
bool nvme_start(device_t*d){
    if(!nvme_probe(d))return false;
    if(ctrl_n>=NV_MAX_CTRL){serial_text("[NVMe INIT] FAIL controller pool full\r\n");return false;}
    serial_text("[NVMe INIT] PCI class match\r\n");
    if(!d->mmio_base){serial_text("[NVMe INIT] FAIL BAR0 missing\r\n");return false;}
    nvme_ctrl_t*c=&ctrls[ctrl_n];
    zero(c,sizeof(*c));
    c->bus=d->pci_bus;c->dev=d->pci_dev;c->func=d->pci_func;
    c->admin_sq=admin_sq_mem[ctrl_n];c->admin_cq=admin_cq_mem[ctrl_n];
    for(u32 q=0;q<NV_IO_QUEUES;q++){c->io_sq[q]=io_sq_mem[ctrl_n][q];c->io_cq[q]=io_cq_mem[ctrl_n][q];}
    c->id_ctrl=id_ctrl_mem[ctrl_n];c->id_ns=id_ns_mem[ctrl_n];c->bounce=bounce_mem[ctrl_n];c->prp=prp_mem[ctrl_n];
    pci_device_t pv={c->bus,c->dev,c->func,d->vendor_id,d->device_id};
    c->mmio=(volatile u8*)(uptr)d->mmio_base;
    pci_enable_dma(c);
    c->cap=*reg64(c,NV_CAP);c->vs=*reg32(c,NV_VS);c->next_cid=10;
    if(!(*reg32(c,NV_CC)&NV_CC_EN)){if(!wait_rdy(c,false)){serial_text("[NVMe INIT] FAIL controller not disabled/ready timeout\r\n");return false;}}else{*reg32(c,NV_CC)&=~NV_CC_EN;if(!wait_rdy(c,false)){serial_text("[NVMe INIT] FAIL disable timeout\r\n");return false;}}
    zero(c->admin_sq,NV_ADMIN_Q*64);zero(c->admin_cq,NV_ADMIN_Q*16);
    for(u32 q=0;q<NV_IO_QUEUES;q++){zero(c->io_sq[q],NV_IO_Q*64);zero(c->io_cq[q],NV_IO_Q*16);
        c->io_sq_tail[q]=0;c->io_cq_head[q]=0;c->io_cq_phase[q]=1;}
    c->admin_sq_tail=0;c->admin_cq_head=0;c->admin_cq_phase=1;c->mq=1;c->rr=0;
    *reg32(c,NV_AQA)=((NV_ADMIN_Q-1)<<16)|(NV_ADMIN_Q-1);*reg64(c,NV_ASQ)=(u64)(uptr)c->admin_sq;*reg64(c,NV_ACQ)=(u64)(uptr)c->admin_cq;*reg32(c,NV_CC)=NV_CC_EN|NV_CC_IOSQES|NV_CC_IOCQES;
    if(!wait_rdy(c,true)){serial_text("[NVMe INIT] FAIL enable timeout/CFS\r\n");return false;}
    serial_text("[NVMe INIT] controller ready; identify namespace\r\n");
    if(!identify(c)){serial_text("[NVMe INIT] FAIL identify controller/namespace\r\n");return false;}
    if(pci_msix_enable(&pv,NV_VECTOR,0)==0){c->irq_on=true;serial_text("[NVMe INIT] MSI-X active vec=");serial_hex32(NV_VECTOR);serial_text("\r\n");}
    else if(pci_msi_enable(&pv,NV_VECTOR,0)==0){c->irq_on=true;serial_text("[NVMe INIT] MSI active vec=");serial_hex32(NV_VECTOR);serial_text("\r\n");}
    else serial_text("[NVMe INIT] MSI unavailable; I/O completions polled\r\n");
    if(!create_queues(c)){serial_text("[NVMe INIT] FAIL create I/O queues\r\n");return false;}
    if(ctrl_n==0)interrupt_register(NV_VECTOR,nvme_irq);
    c->ready=true;d->driver_data=c;ctrl_n++;
    for(u32 id=1;id<=c->ns_count;id++){
        if(!c->ns_size[id-1])continue;
        if(nsref_n>=NV_MAX_CTRL*NV_MAX_NS_PER){serial_text("[NVMe INIT] FAIL nsref pool full\r\n");break;}
        nvme_nsref_t*r=&nsrefs[nsref_n++];r->c=c;r->nsid=id;
        block_device_t b={0,c->ns_lba[id-1],c->ns_size[id-1],rd,wr,r,block_flush};
        if(!block_register(&b)){serial_text("[NVMe INIT] FAIL block registry full\r\n");return false;}
    }
    serial_text("[NVMe INIT] PASS namespace sectors=");serial_hex64(c->ns_size[0]);serial_text(" lba_size=");serial_hex32(c->ns_lba[0]);serial_text("\r\n");
    return true;
}
void nvme_stop(device_t*d){if(d&&d->driver_data)((nvme_ctrl_t*)d->driver_data)->ready=false;}
bool nvme_ready(void){for(u32 i=0;i<ctrl_n;i++)if(ctrls[i].ready)return true;return false;}
const char*nvme_status(void){if(nvme_ready())return "NVMe READY / Admin+multi I/O queues / multi-controller";return "NVMe not ready";}
driver_t nvme_driver={"nvme",nvme_probe,nvme_start,nvme_stop};
