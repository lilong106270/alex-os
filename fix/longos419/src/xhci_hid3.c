#include "xhci_hid3.h"
#include "xhci_dma.h"
#include "xhci_trb.h"
#include "usb_input.h"
#include "input_dev.h"
#include "hid_boot36.h"
#include "usb36_diag.h"
#include "usb_enum.h"
#include "usb_msc.h"
#include "usb_printer.h"
#include "usb_cdc_ecm.h"   /* s100 P7 */
#include "usb_audio.h"     /* s110 P7 */
#include "usb_uas.h"       /* s110 P7 */
#include "bt.h"
#include "usb_cdc_acm.h"   /* s114 P7 */
#include "usb_rndis.h"     /* s116 P7 */
#include "usb_ccid.h"      /* s118 P7 */
#include "usb_mtp.h"       /* s118 P7 */
#include "usb_hub.h"       /* s119 P7 */
#include "usb_wacom.h"     /* s119 P7 */
#include "usb_braille.h"   /* s143 P7 */
#include "serial.h"

#ifdef LONGOS_DIAG_INPUT
volatile u32 diag_hid_devs,diag_hid_rpts;
#endif
static xhci_hw_t hw;
#ifdef LONGOS_DIAG_INPUT
u32 xhci_diag_ports(void){return hw.op?hw.ports:0;}
u32 xhci_diag_conn(void){u32 m=0;if(hw.op)for(u32 p=1;p<=hw.ports&&p<=32;p++)if(xhci_port_connected(&hw,p))m|=1u<<(p-1);return m;}
u32 xhci_diag_hid(void){return diag_hid_devs;}
u32 xhci_diag_rpts(void){return diag_hid_rpts;}
#endif
static xhci_event_ring_t er;
static xhci_cmd_t cmd;
static xhci_device_state_t dev;
static xhci_ep0_t ep0;
/* s112: one EP0 transfer ring per slot. The single shared ring made
 * slot N's EP0 context dequeue point at the ring base while software
 * enqueue had advanced past slot 1's TRBs; the HC replayed stale
 * setup TRBs and the second device stalled (usb-audio cc=6). */
static xhci_ring_t ep0_rings[XHCI_CTX_SLOTS];
static u8 ep0_cur_slot;
static void ep0_select(u8 slot){
    if(slot<1||slot>XHCI_CTX_SLOTS||slot==ep0_cur_slot)return;
    if(ep0_cur_slot)ep0_rings[ep0_cur_slot-1]=ep0.ring;
    ep0.ring=ep0_rings[slot-1];
    ep0_cur_slot=slot;
    dev.endpoint=ep0.ring;
}
#define HID3_MAX_EPS 32   /* s113: UAS 3 pipes x 4 tags + cmd + others */
static xhci_hid3_ep_t eps[HID3_MAX_EPS];
static u32 nep;
static bool enum_active;
static u8 reportkbd[8] __attribute__((aligned(64)));
static u8 reportmouse[8] __attribute__((aligned(64)));
static u8 reporttab[64] __attribute__((aligned(64)));

static void event_cb(const xhci_trb_t*t){
    u32 type=XHCI_TRB_TYPE(t->d3);
    u32 cc=XHCI_COMPLETION_CODE(*t);
    u32 slot=XHCI_SLOT_ID(*t);
    u32 ep=XHCI_EP_ID(*t);

    if(type==TRB_CMD_COMPLETION){
        cmd.last_cc=(u8)cc;
        cmd.last_slot=(u8)slot;
        cmd.complete=true;
        return;
    }

    if(type==TRB_TRANSFER_EVENT){
        /* EP0 control completion belongs to the same Event Ring used by HID. */
        if(enum_active && ep==1){
            xhci_ep0_event(&ep0,t);
            return;
        }
        /* s113: same DCI can host several stream eps; the event
         * TRB pointer identifies the owning ring. Pass 0 requires
         * pointer-in-ring, pass 1 is the legacy first match. */
        u64 trb_phys=((u64)t->d1<<32)|t->d0;
        for(u32 pass=0;pass<2;pass++)for(u32 i=0;i<nep;i++){
            if(!eps[i].valid || eps[i].slot!=slot || eps[i].ep!=ep)continue;
            if(pass==0 && !(eps[i].bulk && trb_phys>=eps[i].ring.phys &&
                            trb_phys<eps[i].ring.phys+4096))continue;
            if(eps[i].bulk || eps[i].bt_evt || eps[i].isoc){ eps[i].xcount++;
                /* Synchronous transfer: record completion for the waiter. */
                eps[i].xcc=cc;
                eps[i].xresid=t->d2&0x00FFFFFFu; /* d2: residual in bits 23:0, completion code in 31:24 */
                eps[i].xdone=true;
                return;
            }
            if(cc==1||cc==13){
#ifdef LONGOS_DIAG_INPUT
                diag_hid_rpts++;
#endif
                if(eps[i].keyboard){
                    serial_text("[HID] rpt kbd\r\n"); /* s115 */
                    hid_boot36_keyboard(eps[i].report,eps[i].max_packet);
                    d36_ok(D36_HIDIN);
                }else if(eps[i].mouse){
                    serial_text("[HID] rpt mouse\r\n"); /* s115 */
                    hid_boot36_mouse(eps[i].report,eps[i].max_packet);
                    d36_ok(D36_HIDIN);
                }else if(eps[i].tablet){
                    hid_tablet_report(&eps[i].tabmap,eps[i].report,eps[i].max_packet);
                    d36_ok(D36_HIDIN);
                }
                xhci_hid3_submit(&eps[i]);
            }else{
                d36_fail(D36_HIDIN,cc);
            }
            return;
        }
    }
}

bool xhci_hid3_init(u64 mmio){
    xhci_dma_init();
    input_init();
    input_dev_init();
    hid_boot36_init();
    d36_init();
    if(!xhci_hw_attach(&hw,mmio)){serial_text("[XHCI] attach FAIL\r\n");return false;}
    if(!xhci_hw_reset_start(&hw)){serial_text("[XHCI] reset FAIL\r\n");return false;}
    d36_ok(D36_BAR);
    if(!xhci_context_init(&dev)){serial_text("[XHCI] ctx FAIL\r\n");return false;}
    if(!xhci_controller_context(&dev,&hw))return false;
    if(!xhci_cmd_init(&cmd,&hw)){serial_text("[XHCI] cmd FAIL\r\n");return false;}
    if(!xhci_event_init(&er,&hw,event_cb)){serial_text("[XHCI] event FAIL\r\n");return false;}
    xhci_cmd_wait_init();
    xhci_cmd_bind_events(&cmd,&er,&hw);
    if(!xhci_hw_run(&hw)){serial_text("[XHCI] run FAIL\r\n");return false;}
    if(!xhci_ep0_init(&ep0,256))return false;
    ep0_rings[0]=ep0.ring;
    for(u32 i=1;i<XHCI_CTX_SLOTS;i++){
        xhci_ep0_t tmp;
        if(!xhci_ep0_init(&tmp,256))return false;
        ep0_rings[i]=tmp.ring;
    }
    ep0_cur_slot=1;
    serial_text("[XHCI] ports=");serial_hex32(hw.ports);serial_text("\r\n");
    dev.endpoint=ep0.ring;
    nep=0;
    enum_active=false;
    d36_ok(D36_MMIO);
    return true;
}

bool xhci_hid3_enable_slot(u8*slot){
    return xhci_cmd_enable_slot(&cmd,&hw,slot);
}

bool xhci_hid3_prepare_address(u8 slot,u8 port,u8 speed,u16 ep0_mps){
    if(!slot)return false;
    ep0_select(slot);
    if(!xhci_context_prepare_address(&dev,&hw,slot,port,speed,ep0_mps))return false;
    xhci_trb_t t={0};
    t.d0=(u32)dev.inputctx.phys;
    t.d1=(u32)(dev.inputctx.phys>>32);
    t.d3=(TRB_ADDRESS_DEVICE<<10)|((u32)slot<<24);
    if(!xhci_cmd_submit(&cmd,&hw,&t))return false;
    for(u32 spin=0;spin<1000000 && !cmd.complete;spin++){
        xhci_event_poll(&er,&hw);
        __asm__ volatile("pause");
    }
    if(!(cmd.complete&&cmd.last_cc==1)){serial_text("[XHCI] address cc=");serial_hex32(cmd.last_cc);serial_text(" complete=");serial_hex32(cmd.complete?1:0);serial_text("\r\n");}
    return cmd.complete&&cmd.last_cc==1;
}

/* s119: Address Device for a hub-downstream device (route+TT). */
bool xhci_hid3_prepare_address2(u8 slot,u8 root_port,u32 route,u8 speed,u16 ep0_mps,u8 tt_slot,u8 tt_port){
    if(!slot)return false;
    ep0_select(slot);
    if(!xhci_context_prepare_address2(&dev,&hw,slot,root_port,route,speed,ep0_mps,tt_slot,tt_port))return false;
    xhci_trb_t t={0};
    t.d0=(u32)dev.inputctx.phys;
    t.d1=(u32)(dev.inputctx.phys>>32);
    t.d3=(TRB_ADDRESS_DEVICE<<10)|((u32)slot<<24);
    cmd.complete=false;
    if(!xhci_cmd_submit(&cmd,&hw,&t))return false;
    for(u32 spin=0;spin<1000000 && !cmd.complete;spin++){
        xhci_event_poll(&er,&hw);
        __asm__ volatile("pause");
    }
    if(!(cmd.complete&&cmd.last_cc==1)){serial_text("[XHCI] address2 cc=");serial_hex32(cmd.last_cc);serial_text(" route=");serial_hex32(route);serial_text("\r\n");}
    return cmd.complete&&cmd.last_cc==1;
}

/* s119: mark a slot as a hub via Evaluate Context. */
bool xhci_hid3_evaluate_hub(u8 slot,u8 nports,u8 ttt,bool mtt){
    if(!slot)return false;
    if(!xhci_context_prepare_evaluate_hub(&dev,&hw,slot,nports,ttt,mtt))return false;
    xhci_trb_t t={0};
    t.d0=(u32)dev.inputctx.phys;
    t.d1=(u32)(dev.inputctx.phys>>32);
    t.d3=(13u<<10)|((u32)slot<<24); /* Evaluate Context */
    cmd.complete=false;
    if(!xhci_cmd_submit(&cmd,&hw,&t))return false;
    for(u32 spin=0;spin<1000000 && !cmd.complete;spin++){
        xhci_event_poll(&er,&hw);
        __asm__ volatile("pause");
    }
    return cmd.complete&&cmd.last_cc==1;
}

bool xhci_hid3_evaluate_ep0_mps(u8 slot,u16 ep0_mps){
    if(!slot)return false;
    if(!xhci_context_prepare_evaluate_ep0(&dev,&hw,slot,ep0_mps))return false;
    xhci_trb_t t={0};
    t.d0=(u32)dev.inputctx.phys;
    t.d1=(u32)(dev.inputctx.phys>>32);
    t.d3=(13u<<10)|((u32)slot<<24); /* Evaluate Context */
    if(!xhci_cmd_submit(&cmd,&hw,&t))return false;
    for(u32 spin=0;spin<1000000 && !cmd.complete;spin++){
        xhci_event_poll(&er,&hw);
        __asm__ volatile("pause");
    }
    return cmd.complete&&cmd.last_cc==1;
}

/* s114: EP0 stall recovery. A stalled control transfer (cc=6,
 * e.g. a probe a device rejects) halts EP0 in the HC; without
 * Reset Endpoint + Set TR Dequeue every later control transfer
 * on that slot times out silently (FTDI claim after MSC/UAS
 * probes). Recover and retry once. */
static bool ep0_recover(u8 slot){
    xhci_trb_t t={0};
    t.d3=(14u<<10)|((u32)slot<<24)|(1u<<16); /* Reset Endpoint, DCI=1 */
    cmd.complete=false;
    if(!xhci_cmd_submit(&cmd,&hw,&t))return false;
    for(u32 spin=0;spin<1000000&&!cmd.complete;spin++){xhci_event_poll(&er,&hw);__asm__ volatile("pause");}
    if(!cmd.complete||cmd.last_cc!=1){serial_text("[XHCI] ep0 recover reset-ep FAIL cc=");serial_hex32(cmd.last_cc);serial_text("\r\n");return false;}
    u64 deq=ep0.ring.phys+(u64)ep0.ring.enqueue*16u|(u64)ep0.ring.cycle;
    xhci_trb_t s={0};
    s.d0=(u32)deq;s.d1=(u32)(deq>>32);
    s.d3=(16u<<10)|((u32)slot<<24)|(1u<<16); /* Set TR Dequeue, DCI=1 */
    cmd.complete=false;
    if(!xhci_cmd_submit(&cmd,&hw,&s))return false;
    for(u32 spin=0;spin<1000000&&!cmd.complete;spin++){xhci_event_poll(&er,&hw);__asm__ volatile("pause");}
    bool ok=cmd.complete&&cmd.last_cc==1;
    serial_text("[XHCI] ep0 recover slot=");serial_hex32(slot);
    serial_text(" ok=");serial_hex32(ok?1:0);serial_text("\r\n");
    return ok;
}
static bool control_once(u8 slot,u8 bm,u8 req,u16 value,u16 index,void*buf,u16 len,bool in){
    ep0_select(slot);
    ep0.complete=false;
    ep0.cc=0;
    enum_active=true;
    bool submitted=xhci_ep0_control(&ep0,&hw,slot,bm,req,value,index,buf,len,in);
    if(!submitted){enum_active=false;return false;}
    for(u32 spin=0;spin<1000000 && !ep0.complete;spin++){
        xhci_event_poll(&er,&hw);
        __asm__ volatile("pause");
    }
    enum_active=false;
    if(!(ep0.complete&&ep0.cc==1)){serial_text("[XHCI] control FAIL cc=");serial_hex32(ep0.cc);serial_text(" complete=");serial_hex32(ep0.complete?1:0);serial_text("\r\n");}
    return ep0.complete&&ep0.cc==1;
}
bool xhci_hid3_control(u8 slot,u8 bm,u8 req,u16 value,u16 index,void*buf,u16 len,bool in){
    if(control_once(slot,bm,req,value,index,buf,len,in))return true;
    if(ep0.cc==6||!ep0.complete){
        ep0_select(slot);
        if(ep0_recover(slot))
            return control_once(slot,bm,req,value,index,buf,len,in);
    }
    return false;
}

/* Issue Configure Endpoint for the input context prepared in `dev` and wait. */
static bool run_configure_ep(u8 slot){
    xhci_trb_t t={0};
    t.d0=(u32)dev.inputctx.phys;
    t.d1=(u32)(dev.inputctx.phys>>32);
    t.d3=(TRB_CONFIGURE_EP<<10)|((u32)slot<<24);
    cmd.complete=false;
    if(!xhci_cmd_submit(&cmd,&hw,&t))return false;
    for(u32 spin=0;spin<1000000 && !cmd.complete;spin++){
        xhci_event_poll(&er,&hw);
        __asm__ volatile("pause");
    }
    return cmd.complete&&cmd.last_cc==1;
}

static xhci_hid3_ep_t *alloc_ep(u8 slot,u8 dci,u16 mps){
    if(nep>=HID3_MAX_EPS||!dev.inputctx.virt)return 0;
    xhci_hid3_ep_t*e=&eps[nep];
    *e=(xhci_hid3_ep_t){0};
    e->slot=slot;e->ep=dci;e->max_packet=mps;
    e->ring_mem=xhci_dma_alloc(4096,64);
    if(!e->ring_mem.virt)return 0;
    xhci_dma_zero(&e->ring_mem);
    xhci_ring_init(&e->ring,e->ring_mem.virt,e->ring_mem.phys,256);
    xhci_ring_link(&e->ring);
    return e;
}

bool xhci_hid3_configure_boot(u8 slot,u8 ep,u16 mps,u8 interval,bool keyboard,bool mouse){
    xhci_hid3_ep_t*e=alloc_ep(slot,ep,mps);
    if(!e)return false;
    e->interval=interval;
    e->keyboard=keyboard;e->mouse=mouse;
    e->report=keyboard?reportkbd:reportmouse;
    e->report_phys=(u64)(uptr)e->report;
    for(u32 i=0;i<8;i++)e->report[i]=0;
    if(!xhci_context_begin_config(&dev,&hw,slot))return false;
    if(!xhci_context_add_endpoint(&dev,&hw,ep,e->ring.phys,7 /*interrupt IN*/,mps,interval))return false;
    if(!run_configure_ep(slot))return false;
    e->valid=true;
    nep++;
    return xhci_hid3_submit(e);
}

bool xhci_hid3_configure_tablet(u8 slot,u8 ep,u16 mps,u8 interval,const hid_tablet_map_t* map){
    xhci_hid3_ep_t*e=alloc_ep(slot,ep,mps);
    if(!e||!map)return false;
    e->interval=interval;
    e->tablet=true; e->tabmap=*map;
    e->report=reporttab;
    e->report_phys=(u64)(uptr)e->report;
    for(u32 i=0;i<64;i++)e->report[i]=0;
    if(!xhci_context_begin_config(&dev,&hw,slot))return false;
    if(!xhci_context_add_endpoint(&dev,&hw,ep,e->ring.phys,7 /*interrupt IN*/,mps,interval))return false;
    if(!run_configure_ep(slot))return false;
    e->valid=true;
    nep++;
    serial_text("[XHCI] tablet configured\r\n");
    return xhci_hid3_submit(e);
}

int xhci_hid3_add_bulk(u8 slot,u8 ep_addr,u16 mps,bool in){
    u8 dci=(u8)(((ep_addr&0x0f)<<1)|(in?1:0));
    xhci_hid3_ep_t*e=alloc_ep(slot,dci,mps);
    if(!e)return -1;
    e->bulk=true;
    if(!xhci_context_begin_config(&dev,&hw,slot))return -1;
    if(!xhci_context_add_endpoint(&dev,&hw,dci,e->ring.phys,in?6:2 /*bulk*/,mps,0))return -1;
    if(!run_configure_ep(slot))return -1;
    e->valid=true;
    return (int)nep++;
}

int xhci_hid3_add_bulk_stream(u8 slot,u8 ep_addr,u16 mps,bool in,u16 stream_id){
    u8 dci=(u8)(((ep_addr&0x0f)<<1)|(in?1:0));
    xhci_hid3_ep_t*e=alloc_ep(slot,dci,mps);
    if(!e)return -1;
    e->bulk=true; e->stream_id=stream_id;
    /* stream context array: 16 primary streams x 16B; only the
     * used stream points at our ring (dequeue | DCS=1) */
    xhci_dma_t sca=xhci_dma_alloc(4096,64);
    if(!sca.virt)return -1;
    xhci_dma_zero(&sca);
    u64 *sc=(u64*)sca.virt;
    /* s112: initialize every SCA entry (QEMU scans the array;
     * zero entries have no valid dequeue). Only stream_id's ring
     * is ever rung; the rest alias it and stay idle. */
    for(u32 i=0;i<64;i++)sc[i*2]=e->ring.phys|3ull; /* DCS=1, SCT=1 primary TR (bits3:1) */
    serial_text("[XHCI] stream ep dci=");serial_hex32(dci);serial_text(" sca=");serial_hex64(sca.phys);serial_text("\r\n");
    if(!xhci_context_begin_config(&dev,&hw,slot))return -1;
    if(!xhci_context_add_endpoint_stream(&dev,&hw,dci,sca.phys,in?6:2,mps,1))return -1;
    if(!run_configure_ep(slot)){serial_text("[XHCI] stream configure FAIL cc=");serial_hex32(cmd.last_cc);serial_text("\r\n");return -1;}
    serial_text("[XHCI] stream ep configured\r\n");
    e->valid=true;
    return (int)nep++;
}
int xhci_hid3_add_bulk_streams(u8 slot,u8 ep_addr,u16 mps,bool in,u32 nstreams,int*idx_out){
    if(!nstreams||nstreams>8||!idx_out)return -1;
    u8 dci=(u8)(((ep_addr&0x0f)<<1)|(in?1:0));
    for(u32 k=0;k<nstreams;k++){
        xhci_hid3_ep_t*e=alloc_ep(slot,dci,mps);
        if(!e)return -1;
        e->bulk=true; e->stream_id=(u16)(k+1);
        idx_out[k]=(int)nep++;
    }
    xhci_dma_t sca=xhci_dma_alloc(4096,64);
    if(!sca.virt)return -1;
    xhci_dma_zero(&sca);
    u64 *sc=(u64*)sca.virt;
    for(u32 i=0;i<64;i++){
        u64 ring=eps[idx_out[0]].ring.phys;
        if(i>=1&&i<=nstreams)ring=eps[idx_out[i-1]].ring.phys;
        sc[i*2]=xhci_sca_entry(ring);
    }
    if(!xhci_context_begin_config(&dev,&hw,slot))return -1;
    if(!xhci_context_add_endpoint_stream(&dev,&hw,dci,sca.phys,in?6:2,mps,
                                         xhci_max_pstreams(nstreams)))return -1;
    if(!run_configure_ep(slot)){serial_text("[XHCI] streams configure FAIL cc=");serial_hex32(cmd.last_cc);serial_text(" dci=");serial_hex32(dci);serial_text("\r\n");return -1;}
    for(u32 k=0;k<nstreams;k++)eps[idx_out[k]].valid=true;
    serial_text("[XHCI] streams ep dci=");serial_hex32(dci);
    serial_text(" n=");serial_hex32(nstreams);serial_text("\r\n");
    return (int)nstreams;
}
int xhci_hid3_add_interrupt(u8 slot,u8 ep_addr,u16 mps,u8 interval,void*buf,u32 buf_len){
    u8 dci=(u8)(((ep_addr&0x0f)<<1)|1);
    xhci_hid3_ep_t*e=alloc_ep(slot,dci,mps);
    if(!e)return -1;
    e->interval=interval;
    e->report=(u8*)buf;e->report_phys=(u64)(uptr)buf;
    e->bt_evt=true;e->trb_len=buf_len;
    if(!xhci_context_begin_config(&dev,&hw,slot))return -1;
    if(!xhci_context_add_endpoint(&dev,&hw,dci,e->ring.phys,7 /*interrupt IN*/,mps,interval))return -1;
    if(!run_configure_ep(slot)){serial_text("[XHCI] intr configure FAIL cc=");serial_hex32(cmd.last_cc);serial_text(" dci=");serial_hex32(dci);serial_text(" mps=");serial_hex32(mps);serial_text(" iv=");serial_hex32(interval);serial_text("\r\n");return -1;}
    e->valid=true;
    return (int)nep++;
}

u32 xhci_hid3_portsc(u32 port){
    if(!hw.op||!port||port>hw.ports)return 0;
    return xhci_rd32(hw.op,0x400+(port-1)*0x10);
}
void xhci_hid3_ep_ctx_dump(int idx){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid)return;
    u32 cs=hw.context_size?hw.context_size:32;
    u32 *epc=(u32*)((u8*)dev.devctx.virt+(u32)(eps[idx].slot-1)*2048+(u32)eps[idx].ep*cs);
    serial_text("[XHCI] epctx dci=");serial_hex32(eps[idx].ep);
    for(u32 i=0;i<5;i++){serial_text(" d");serial_hex32(i);serial_text("=");serial_hex32(epc[i]);}
    u32 *sc=(u32*)((u8*)dev.devctx.virt+(u32)(eps[idx].slot-1)*2048);
    serial_text(" slotctx=");
    for(u32 i=0;i<4;i++){serial_hex32(sc[i]);serial_text("/");}
    serial_text(" mf=");serial_hex32(xhci_rd32(hw.runtime,0));
    for(volatile u32 spin=0;spin<2000000;spin++)__asm__ volatile("pause");
    serial_text(" mf2=");serial_hex32(xhci_rd32(hw.runtime,0));
    serial_text(" usbcmd=");serial_hex32(xhci_rd32(hw.op,0));
    serial_text(" usbsts=");serial_hex32(xhci_rd32(hw.op,4));
    serial_text(" iman=");serial_hex32(xhci_rd32(hw.runtime,0x20));
    serial_text(" ring=");serial_hex64(eps[idx].ring.phys);
    serial_text(" xdone=");serial_hex32(eps[idx].xdone?1:0);
    serial_text("\r\n");
}
bool xhci_hid3_intr_arm(int idx){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid||!eps[idx].bt_evt)return false;
    eps[idx].xdone=false;
    /* s117 usbmon: host keeps exactly one interrupt URB outstanding
     * and resubmits after each completion (bt_poll re-arms). */
    return xhci_hid3_submit(&eps[idx]);
}

int xhci_hid3_intr_status(int idx,u32*resid){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid)return -2;
    if(!eps[idx].xdone)return -1;
    if(resid)*resid=eps[idx].xresid;
    return (int)eps[idx].xcc;
}

/* s115: BT event-endpoint variants (real Intel 8087:0AAA event TRB
 * never advances; 12+ variables falsified in s113/s114). Each helper
 * leaves fresh TRBs armed and prints its command completion codes. */
static bool cmd_wait_cc(void){
    for(u32 spin=0;spin<1000000&&!cmd.complete;spin++){xhci_event_poll(&er,&hw);__asm__ volatile("pause");}
    return cmd.complete&&cmd.last_cc==1;
}
bool xhci_hid3_intr_redoorbell(int idx){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid||!eps[idx].bt_evt)return false;
    if(hw.db)xhci_wr32(hw.db,(u32)eps[idx].slot*4,eps[idx].ep);
    serial_text("[XHCI] intr redoorbell dci=");serial_hex32(eps[idx].ep);serial_text("\r\n");
    return true;
}
bool xhci_hid3_intr_stop_rearm(int idx){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid||!eps[idx].bt_evt)return false;
    xhci_hid3_ep_t*e=&eps[idx];
    xhci_trb_t t={0};
    t.d3=(15u<<10)|((u32)e->slot<<24)|((u32)e->ep<<16); /* Stop Endpoint */
    cmd.complete=false;
    if(!xhci_cmd_submit(&cmd,&hw,&t))return false;
    bool ok1=cmd_wait_cc();
    u64 deq=e->ring.phys+(u64)e->ring.enqueue*16u|(u64)e->ring.cycle;
    xhci_trb_t s={0};
    s.d0=(u32)deq;s.d1=(u32)(deq>>32);
    s.d3=(16u<<10)|((u32)e->slot<<24)|((u32)e->ep<<16); /* Set TR Dequeue */
    cmd.complete=false;
    if(!xhci_cmd_submit(&cmd,&hw,&s))return false;
    bool ok2=cmd_wait_cc();
    serial_text("[XHCI] intr stop-rearm stop=");serial_hex32(ok1?1:0);
    serial_text(" deq=");serial_hex32(ok2?1:0);serial_text("\r\n");
    e->xdone=false;
    return xhci_hid3_intr_arm(idx);
}
bool xhci_hid3_intr_reconfigure(int idx,u8 interval,u8 cerr){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid||!eps[idx].bt_evt)return false;
    xhci_hid3_ep_t*e=&eps[idx];
    u32 cs=hw.context_size?hw.context_size:32;
    /* Step 1: drop the endpoint. */
    if(!xhci_context_begin_config(&dev,&hw,e->slot))return false;
    *(u32*)dev.inputctx.virt|=(1u<<e->ep); /* drop flags dword0 */
    bool ok1=run_configure_ep(e->slot);
    /* Step 2: fresh ring + add back with new interval/CErr. */
    xhci_ring_init(&e->ring,e->ring_mem.virt,e->ring_mem.phys,256);
    xhci_ring_link(&e->ring);
    if(!xhci_context_begin_config(&dev,&hw,e->slot))return false;
    if(!xhci_context_add_endpoint(&dev,&hw,e->ep,e->ring.phys,7,e->max_packet,interval))return false;
    u32*dw1=(u32*)((u8*)dev.inputctx.virt+cs+(u32)e->ep*cs+4);
    *dw1=(*dw1&~6u)|(((u32)cerr&3u)<<1);
    bool ok2=run_configure_ep(e->slot);
    serial_text("[XHCI] intr reconfig drop=");serial_hex32(ok1?1:0);
    serial_text(" add=");serial_hex32(ok2?1:0);
    serial_text(" iv=");serial_hex32(interval);
    serial_text(" cerr=");serial_hex32(cerr);serial_text("\r\n");
    if(!ok2)return false;
    e->xdone=false;
    return xhci_hid3_intr_arm(idx);
}

/* s118: like intr_reconfigure but raw_iv is written verbatim into
 * EP Context DW0 Interval (bits 23:16), bypassing the speed-based
 * bInterval encoding -- single-variable BT event-endpoint probe. */
bool xhci_hid3_intr_reconfigure_raw(int idx,u8 raw_iv,u8 cerr){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid||!eps[idx].bt_evt)return false;
    xhci_hid3_ep_t*e=&eps[idx];
    u32 cs=hw.context_size?hw.context_size:32;
    if(!xhci_context_begin_config(&dev,&hw,e->slot))return false;
    *(u32*)dev.inputctx.virt|=(1u<<e->ep); /* drop flags dword0 */
    bool ok1=run_configure_ep(e->slot);
    xhci_ring_init(&e->ring,e->ring_mem.virt,e->ring_mem.phys,256);
    xhci_ring_link(&e->ring);
    if(!xhci_context_begin_config(&dev,&hw,e->slot))return false;
    if(!xhci_context_add_endpoint(&dev,&hw,e->ep,e->ring.phys,7,e->max_packet,e->interval))return false;
    u32*dw0=(u32*)((u8*)dev.inputctx.virt+cs+(u32)e->ep*cs);
    *dw0=(*dw0&~(0xffu<<16))|(((u32)raw_iv&0xffu)<<16);
    u32*dw1=(u32*)((u8*)dev.inputctx.virt+cs+(u32)e->ep*cs+4);
    *dw1=(*dw1&~6u)|(((u32)cerr&3u)<<1);
    bool ok2=run_configure_ep(e->slot);
    serial_text("[XHCI] intr reconfig-raw drop=");serial_hex32(ok1?1:0);
    serial_text(" add=");serial_hex32(ok2?1:0);
    serial_text(" raw_iv=");serial_hex32(raw_iv);
    serial_text(" cerr=");serial_hex32(cerr);serial_text("\r\n");
    if(!ok2)return false;
    e->xdone=false;
    return xhci_hid3_intr_arm(idx);
}

bool xhci_hid3_bulk_xfer(int idx,void*buf,u32 len,u32*actual){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid||!eps[idx].bulk)return false;
    xhci_hid3_ep_t*e=&eps[idx];
    u8*b=(u8*)buf;
    u32 done_total=0;
    if(len==0){   /* s100: zero-length packet (ECM frame terminator) */
        e->xdone=false;e->xcc=0;e->xresid=0;
        xhci_trb_t t={0};
        t.d0=(u32)(u64)(uptr)b; t.d1=(u32)((u64)(uptr)b>>32);
        t.d2=0; t.d3=(TRB_NORMAL<<10)|TRB_IOC|((u32)e->stream_id<<16);
        if(!xhci_ring_push(&e->ring,&t))return false;
        xhci_wr32(hw.db,(u32)e->slot*4,((u32)e->stream_id<<16)|e->ep); /* s110 stream doorbell */
        for(u32 spin=0;spin<20000000 && !e->xdone;spin++){ xhci_event_poll(&er,&hw); __asm__ volatile("pause"); }
        return e->xdone && e->xcc==1;
    }
    if(actual)*actual=0;
    while(done_total<len){
        u32 chunk=len-done_total;
        if(chunk>32768)chunk=32768;
        e->xdone=false;e->xcc=0;e->xresid=0;
        xhci_trb_t t={0};
        u64 phys=(u64)(uptr)(b+done_total);
        t.d0=(u32)phys;
        t.d1=(u32)(phys>>32);
        t.d2=chunk;
        t.d3=(TRB_NORMAL<<10)|TRB_IOC|((u32)e->stream_id<<16);
        if(!xhci_ring_push(&e->ring,&t))return false;
        xhci_wr32(hw.db,(u32)e->slot*4,((u32)e->stream_id<<16)|e->ep); /* s110 stream doorbell */
        bool finished=false;
        for(u32 spin=0;spin<20000000;spin++){
            xhci_event_poll(&er,&hw);
            if(e->xdone){finished=true;break;}
            __asm__ volatile("pause");
        }
        if(!finished||e->xcc!=1){serial_text("[XHCI] bulk xfer FAIL finished=");serial_hex32(finished?1:0);serial_text(" cc=");serial_hex32(e->xcc);serial_text(" resid=");serial_hex32(e->xresid);serial_text("\r\n");return false;}
        u32 got=chunk-(e->xresid<=chunk?e->xresid:chunk);
        done_total+=got;
        if(actual)*actual=done_total;
        if(got<chunk)break; /* short transfer: let the caller decide */
    }
    return true;
}

bool xhci_hid3_bulk_arm(int idx,void*buf,u32 len){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid||!eps[idx].bulk)return false;
    eps[idx].report=(u8*)buf;eps[idx].report_phys=(u64)(uptr)buf;
    eps[idx].trb_len=len;eps[idx].xdone=false;eps[idx].xcc=0;eps[idx].xresid=0;
    return xhci_hid3_submit(&eps[idx]);
}
int xhci_hid3_bulk_status(int idx,u32*resid){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid)return -2;
    if(!eps[idx].xdone)return -1;
    if(resid)*resid=eps[idx].xresid;
    return (int)eps[idx].xcc;
}
bool xhci_hid3_submit(xhci_hid3_ep_t*e){
    if(!e||!e->valid)return false;
    xhci_trb_t t={0};
    t.d0=(u32)e->report_phys;
    t.d1=(u32)(e->report_phys>>32);
    t.d2=e->trb_len?e->trb_len:e->max_packet;
    /* s113: ISP (bit2) for BT event ep so short packets complete */
    t.d3=(TRB_NORMAL<<10)|TRB_IOC|(e->bt_evt?0x04u:0)|((u32)e->stream_id<<16);
    if(!xhci_ring_push(&e->ring,&t))return false;
    if(hw.db)xhci_wr32(hw.db,(u32)e->slot*4,((u32)e->stream_id<<16)|e->ep); /* s110 stream doorbell */
    return true;
}

int xhci_hid3_add_isoc(u8 slot,u8 ep_addr,u16 mps,u8 interval,bool in){
    u8 dci=(u8)(((ep_addr&0x0f)<<1)|(in?1:0));
    xhci_hid3_ep_t*e=alloc_ep(slot,dci,mps);
    if(!e)return -1;
    e->isoc=true; e->interval=interval;
    if(!xhci_context_begin_config(&dev,&hw,slot))return -1;
    if(!xhci_context_add_endpoint(&dev,&hw,dci,e->ring.phys,in?5:1 /*isoc*/,mps,interval))return -1;
    if(!run_configure_ep(slot))return -1;
    e->valid=true;
    return (int)nep++;
}
u32 xhci_hid3_isoc_xfer(int idx,void*buf,u32 len,u32 pkt){
    if(idx<0||(u32)idx>=nep||!eps[idx].valid||!eps[idx].isoc||!pkt)return 0;
    xhci_hid3_ep_t*e=&eps[idx];
    u8*b=(u8*)buf; u32 npkt=(len+pkt-1)/pkt;
    /* s112: batch in ring-sized groups (tone is 342 pkts at
     * 192B; the old 200-pkt cap returned 0 completions). */
    u32 total_done=0;
    for(u32 base=0;base<npkt;base+=100){
        u32 batch=npkt-base; if(batch>100)batch=100;
        e->xcount=0;
        for(u32 i=0;i<batch;i++){
            u32 off=(base+i)*pkt;
            u32 chunk=len-off; if(chunk>pkt)chunk=pkt;
            xhci_trb_t t={0};
            u64 phys=(u64)(uptr)(b+off);
            t.d0=(u32)phys; t.d1=(u32)(phys>>32);
            t.d2=chunk;   /* TD size 0: single-TRB TD */
            t.d3=(5u<<10)|TRB_IOC|(1u<<31);   /* Isoch TRB, IOC, SIA */
            if(!xhci_ring_push(&e->ring,&t))return total_done+e->xcount;
        }
        xhci_wr32(hw.db,(u32)e->slot*4,((u32)e->stream_id<<16)|e->ep);
        for(u32 spin=0;spin<40000000 && e->xcount<batch;spin++){
            xhci_event_poll(&er,&hw); __asm__ volatile("pause");
        }
        total_done+=e->xcount;
        if(e->xcount<batch)break;
    }
    return total_done;
}
/* s119: per-device claim chain, shared by root-port devices and
 * hub-downstream devices (recursion via usb_hub_attach callback).
 * tier 0 = on a root port; route is this device's route string. */
static bool claim_device(usb_enum_device_t*d,u8 root_port,u32 route,u8 tier){
        bool any=false;
        d36_ok(D36_DEVICE);
        if(usb_hub_attach(d,root_port,route,tier,claim_device))return true;
        if((d->keyboard||d->mouse)&&usb_enum_configure_hid(d)){
            d36_ok(D36_CONFIG);
#ifdef LONGOS_DIAG_INPUT
            diag_hid_devs++;
#endif
            any=true;
        }
        if(usb_braille_attach(d))any=true; /* s143 P7: before generic tablet */
        else if(usb_wacom_attach(d))any=true;   /* s119 P7: before generic tablet */
        else if(!d->keyboard && !d->mouse && d->iface_info.class_code == 3){
            static u8 rdesc[512];
            if(d->hid.report_len > 0 && d->hid.report_len <= 512 &&
               xhci_hid3_control(d->slot,0x81,6,0x2200,d->iface,rdesc,d->hid.report_len,true)){
                hid_tablet_map_t tm;
                bool okp = hid_tablet_parse(rdesc,d->hid.report_len,&tm);
                if(okp && xhci_hid3_configure_tablet(d->slot,d->ep,d->ep_packet,d->interval,&tm)){
                    d36_ok(D36_CONFIG);
                    any=true;
                } else { serial_text("[XHCI] tablet configure FAIL\r\n"); }
            } else { serial_text("[XHCI] tablet rdesc FETCH FAIL\r\n"); }
        }
        if(usb_uas_attach(d))any=true;       /* s110 P7: before BOT/CDC probes */
        if(usb_audio_attach(d))any=true;     /* s110 P7 */
        if(usb_msc_attach(d))any=true;
        if(usb_printer_attach(d))any=true;
        if(usb_ccid_attach(d))any=true;   /* s118 P7 */
        if(usb_mtp_attach(d))any=true;    /* s118 P7 */
        /* s116: net/serial claims are exclusive per device (RNDIS
         * config also scans as CDC-ACM 02/02/FF; ECM would switch
         * configuration under a claimed RNDIS device) */
        if(usb_rndis_attach(d))any=true;
        else if(usb_cdc_ecm_attach(d))any=true;   /* s100 P7 */
        else if(usb_cdc_acm_attach(d))any=true;   /* s114 P7 */
        if(bt_attach(d))any=true;
        return any;
}
bool xhci_hid3_enumerate_and_configure(void){
    if(!hw.op)return false;
    bool any=false;
    usb_enum_init(&hw);
    for(u32 port=1;port<=hw.ports;port++){
        if(!xhci_port_connected(&hw,port))continue;
        serial_text("[XHCI] port ");serial_hex32(port);serial_text(" connected speed=");serial_hex32(xhci_port_speed_code(&hw,(u32)port));serial_text("\r\n");
        usb_enum_device_t d={0};
        if(!usb_enum_run_port((u8)port,&d)){serial_text("[XHCI] enum FAIL port ");serial_hex32(port);serial_text("\r\n");continue;}
        serial_text("[XHCI] device vid=");serial_hex32(d.vid);serial_text(" pid=");serial_hex32(d.pid);
        serial_text(" class=");serial_hex32(d.iface_info.class_code);serial_text("\r\n");
        if(claim_device(&d,(u8)port,0,0))any=true;
    }
    return any;
}

void xhci_hid3_poll(void){
    if(hw.op)xhci_event_poll(&er,&hw);
    usb_wacom_poll(); /* s119: print+rearm wacom reports */
}

/* O29: one-line summary for the System Monitor, e.g.
 * "xHCI: 2 ports, 1 dev (SuperSpeed)". False when no controller. */
bool xhci_summary(char *buf, u32 cap){
    if(!hw.op || cap < 24) return false;
    u32 ndev = 0, first_speed = 0;
    for(u32 p = 1; p <= hw.ports; p++){
        if(xhci_port_connected(&hw, p)){ ndev++; if(!first_speed) first_speed = xhci_port_speed_code(&hw, p); }
    }
    const char *sp = "unknown";
    if(first_speed == 1) sp = "Full-Speed"; else if(first_speed == 2) sp = "Low-Speed";
    else if(first_speed == 3) sp = "High-Speed"; else if(first_speed == 4) sp = "SuperSpeed";
    else if(first_speed == 5) sp = "SuperSpeed+";
    u32 n = 0;
    const char *a = "xHCI: "; while(*a && n + 1 < cap) buf[n++] = *a++;
    char tmp[12]; int t = 0; u32 v = hw.ports; if(!v) tmp[t++] = '0'; while(v){ tmp[t++] = (char)('0' + v % 10); v /= 10; } while(t) buf[n++] = tmp[--t];
    a = " ports, "; while(*a && n + 1 < cap) buf[n++] = *a++;
    t = 0; v = ndev; if(!v) tmp[t++] = '0'; while(v){ tmp[t++] = (char)('0' + v % 10); v /= 10; } while(t) buf[n++] = tmp[--t];
    a = " dev"; while(*a && n + 1 < cap) buf[n++] = *a++;
    if(ndev){ a = " ("; while(*a && n + 1 < cap) buf[n++] = *a++; a = sp; while(*a && n + 1 < cap) buf[n++] = *a++; if(n + 1 < cap) buf[n++] = ')'; }
    buf[n] = 0;
    return true;
}
