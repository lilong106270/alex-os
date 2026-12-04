#include "usb_hid_hw.h"
#include "xhci_event_dispatch.h"
#include "usb_input.h"
static u8 *buf; static u32 blen, gslot, gep;
static void rearm(void){ /* 3.2 ring re-arm hook; hardware ring owner is supplied by xHCI layer */ }
bool usb_hid_hw_start(u32 slot,u32 ep_in,u8*report_dma,u32 report_len){
    buf=report_dma;blen=report_len;gslot=slot;gep=ep_in;
    xhci_event_dispatch_set_xfer(usb_hid_hw_transfer_event); rearm(); return true;
}
void usb_hid_hw_transfer_event(u32 cc,u32 slot,u32 ep,u64 ptr,u32 residual){
    if(cc!=1 || slot!=gslot || ep!=gep)return;
    if(buf && blen){
        u32 used=blen; if(residual<used) used-=residual;
        if(used>=8) input_keyboard(buf,used);
        else if(used>=3) input_mouse(buf,used);
    }
    rearm();
}
