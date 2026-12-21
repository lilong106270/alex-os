#include "xhci_control.h"
#include "xhci_dma.h"
#include "usb_control.h"
#define TRB_SETUP 2u
#define TRB_DATA 3u
#define TRB_STATUS 4u
static xhci_ep0_t *active;
static u32 lo32(u64 x){return (u32)x;} static u32 hi32(u64 x){return (u32)(x>>32);}
bool xhci_ep0_init(xhci_ep0_t*e,u32 n){
    if(!e)return false;
    e->mem=xhci_dma_alloc(n*16,64); if(!e->mem.virt)return false;
    xhci_dma_zero(&e->mem);
    xhci_ring_init(&e->ring,e->mem.virt,e->mem.phys,n); xhci_ring_link(&e->ring);
    e->data=0;e->data_phys=0;e->data_len=0;e->complete=false;e->cc=0;return true;
}
bool xhci_ep0_control(xhci_ep0_t*e,xhci_hw_t*h,u8 slot,u8 bm,u8 req,u16 value,u16 index,void*buf,u16 len,bool in){
    if(!e||!h||!e->ring.trbs)return false;
    usb_setup_t s={bm,req,(u8)value,(u8)(value>>8),(u8)index,(u8)(index>>8),(u8)len,(u8)(len>>8)};
    e->data=(u8*)buf;e->data_len=len;e->data_phys=(u64)(uptr)buf;e->complete=false;e->cc=0;active=e;

    /* Setup Stage carries the 8-byte USB setup packet inline (IDT=1), not as a DMA pointer. */
    xhci_trb_t st={0};
    st.d0=(u32)s.bmRequestType | ((u32)s.bRequest<<8) | ((u32)s.wValueLo<<16) | ((u32)s.wValueHi<<24);
    st.d1=(u32)s.wIndexLo | ((u32)s.wIndexHi<<8) | ((u32)s.wLengthLo<<16) | ((u32)s.wLengthHi<<24);
    st.d2=8u;
    u32 trt=(len==0)?0u:(in?3u:2u); /* 3=IN Data Stage, 2=OUT Data Stage */
    /* s113: control TD chain bits: setup+data chained (bit4),
     * status last. Without chain the OUT data stage uses DATA0
     * toggle and the device ACKs but discards it. */
    st.d3=(TRB_SETUP<<10)|(trt<<16)|(1u<<6)|TRB_C;
    if(!xhci_ring_push(&e->ring,&st))return false;

    if(len){
        xhci_trb_t dt={0};dt.d0=(u32)e->data_phys;dt.d1=(u32)(e->data_phys>>32);
        dt.d2=len;dt.d3=(TRB_DATA<<10)|((in?1u:0u)<<16)|0x10u;
        if(!xhci_ring_push(&e->ring,&dt))return false;
    }
    xhci_trb_t ss={0};
    /* Status direction is opposite the data stage; no-data control transfers use IN status. */
    u32 status_in=(len==0)?1u:(in?0u:1u);
    ss.d3=(TRB_STATUS<<10)|(status_in<<16)|TRB_IOC;
    if(!xhci_ring_push(&e->ring,&ss))return false;
    if(h->db)xhci_wr32(h->db,(u32)slot*4,1);
    return true;
}
void xhci_ep0_event(xhci_ep0_t*e,const xhci_trb_t*t){
    if(!e||!t)return;
    e->cc=(u8)XHCI_COMPLETION_CODE(*t);e->complete=true;
}
