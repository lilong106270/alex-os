#include "xhci_hid3.h"
#include "xhci_dma.h"
#include "xhci_trb.h"
#include "usb_input.h"
#include "input_dev.h"
#include "hid_boot36.h"
#include "usb36_diag.h"
#include "usb_enum.h"

static xhci_hw_t hw;
static xhci_event_ring_t er;
static xhci_cmd_t cmd;
static xhci_device_state_t dev;
static xhci_ep0_t ep0;
static xhci_hid3_ep_t eps[4];
static u32 nep;
static bool enum_active;
static u8 reportkbd[8] __attribute__((aligned(64)));
static u8 reportmouse[8] __attribute__((aligned(64)));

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
        if(cc==1){
            for(u32 i=0;i<nep;i++){
                if(!eps[i].valid || eps[i].slot!=slot || eps[i].ep!=ep)continue;
                if(eps[i].keyboard){
                    hid_boot36_keyboard(eps[i].report,eps[i].max_packet);
                    d36_ok(D36_HIDIN);
                }else if(eps[i].mouse){
                    hid_boot36_mouse(eps[i].report,eps[i].max_packet);
                    d36_ok(D36_HIDIN);
                }
                xhci_hid3_submit(&eps[i]);
                return;
            }
        }else{
            d36_fail(D36_HIDIN,cc);
        }
    }
}

bool xhci_hid3_init(u64 mmio){
    xhci_dma_init();
    input_init();
    input_dev_init();
    hid_boot36_init();
    d36_init();
    if(!xhci_hw_attach(&hw,mmio)||!xhci_hw_reset_start(&hw))return false;
    d36_ok(D36_BAR);
    if(!xhci_context_init(&dev))return false;
    if(!xhci_controller_context(&dev,&hw))return false;
    if(!xhci_cmd_init(&cmd,&hw))return false;
    if(!xhci_event_init(&er,&hw,event_cb))return false;
    xhci_cmd_wait_init();
    xhci_cmd_bind_events(&cmd,&er,&hw);
    if(!xhci_hw_run(&hw))return false;
    if(!xhci_ep0_init(&ep0,256))return false;
    /* EP0 Context and EP0 Control Transfer now use the same DMA ring. */
    dev.endpoint=ep0.ring;
    nep=0;
    enum_active=false;
    d36_ok(D36_MMIO);
    return true;
}

bool xhci_hid3_prepare_address(u8 slot,u8 port,u8 speed,u16 ep0_mps){
    if(!slot)return false;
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
    return cmd.complete&&cmd.last_cc==1;
}

bool xhci_hid3_control(u8 slot,u8 bm,u8 req,u16 value,u16 index,void*buf,u16 len,bool in){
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
    return ep0.complete&&ep0.cc==1;
}

bool xhci_hid3_configure_boot(u8 slot,u8 ep,u16 mps,u8 interval,bool keyboard,bool mouse){
    if(nep>=4||!dev.inputctx.virt)return false;
    xhci_hid3_ep_t*e=&eps[nep];
    e->slot=slot;e->ep=ep;e->max_packet=mps;e->interval=interval;
    e->keyboard=keyboard;e->mouse=mouse;
    e->report=keyboard?reportkbd:reportmouse;
    e->report_phys=(u64)(uptr)e->report;
    for(u32 i=0;i<8;i++)e->report[i]=0;
    e->ring_mem=xhci_dma_alloc(4096,64);
    if(!e->ring_mem.virt)return false;
    xhci_dma_zero(&e->ring_mem);
    xhci_ring_init(&e->ring,e->ring_mem.virt,e->ring_mem.phys,256);
    xhci_ring_link(&e->ring);
    if(!xhci_context_prepare_endpoint(&dev,&hw,ep,mps,interval,true))return false;
    xhci_trb_t t={0};
    t.d0=(u32)dev.inputctx.phys;
    t.d1=(u32)(dev.inputctx.phys>>32);
    t.d3=(TRB_CONFIGURE_EP<<10)|((u32)slot<<24);
    if(!xhci_cmd_submit(&cmd,&hw,&t))return false;
    for(u32 spin=0;spin<1000000 && !cmd.complete;spin++){
        xhci_event_poll(&er,&hw);
        __asm__ volatile("pause");
    }
    if(!cmd.complete || cmd.last_cc!=1)return false;
    e->valid=true;
    nep++;
    return xhci_hid3_submit(e);
}

bool xhci_hid3_submit(xhci_hid3_ep_t*e){
    if(!e||!e->valid)return false;
    xhci_trb_t t={0};
    t.d0=(u32)e->report_phys;
    t.d1=(u32)(e->report_phys>>32);
    t.d2=e->max_packet;
    t.d3=(TRB_NORMAL<<10)|TRB_IOC;
    if(!xhci_ring_push(&e->ring,&t))return false;
    if(hw.db)xhci_wr32(hw.db,(u32)e->slot*4,e->ep);
    return true;
}

bool xhci_hid3_enumerate_and_configure(void){
    if(!hw.op)return false;
    usb_enum_device_t d={0};
    usb_enum_init(&hw);
    for(u32 port=1;port<=hw.ports;port++){
        if(!xhci_port_connected(&hw,port))continue;
        if(!usb_enum_run_port((u8)port,&d))continue;
        d36_ok(D36_DEVICE);
        if(!d.keyboard&&!d.mouse)continue;
        d36_ok(D36_HID);
        if(usb_enum_configure_hid(&d)){
            d36_ok(D36_CONFIG);
            return true;
        }
    }
    return false;
}

void xhci_hid3_poll(void){
    if(hw.op)xhci_event_poll(&er,&hw);
}
