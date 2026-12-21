#include "usb_desc.h"
static u16 le16(const u8*p){return (u16)p[0]|((u16)p[1]<<8);}
static bool valid(const u8*p,u32 n){return p&&n>=2&&p[0]>=2&&p[0]<=n;}
bool usb_parse_device(const u8*p,u32 n,usb_device_desc_info_t*out){
    if(!p||n<18||p[0]<18||p[1]!=USB_DT_DEVICE||!out)return false;
    out->vid_lo=p[8];out->vid_hi=p[9];out->pid_lo=p[10];out->pid_hi=p[11];
    out->address=0;out->max_packet0=p[7];out->configuration=p[17];return true;
}
bool usb_parse_config(const u8*p,u32 n,usb_interface_info_t*i,usb_hid_info_t*h,usb_endpoint_info_t*e,u32*ec){
    if(!p||n<9||p[1]!=USB_DT_CONFIG||!i||!h||!e||!ec)return false;
    bool got_i=false,got_h=false,got_e=false;u32 pos=0;*ec=0;
    /* s112: zero outputs; IN endpoint is optional (UAC1 usb-audio
     * exposes only an isoc OUT endpoint, got_e stayed false and
     * enumeration died at parse). HID callers gate on class+attrs. */
    for(u32 k=0;k<sizeof(*i);k++)((u8*)i)[k]=0;
    for(u32 k=0;k<sizeof(*h);k++)((u8*)h)[k]=0;
    for(u32 k=0;k<sizeof(*e);k++)((u8*)e)[k]=0;
    while(pos+2<=n){
        u8 l=p[pos],t=p[pos+1];if(!valid(p+pos,n-pos))break;
        if(t==USB_DT_INTERFACE&&l>=9&&!got_i){i->number=p[pos+2];i->alt=p[pos+3];i->class_code=p[pos+5];i->subclass=p[pos+6];i->protocol=p[pos+7];i->ep_count=p[pos+4];got_i=true;}
        else if(t==USB_DT_HID&&l>=9&&!got_h){h->hid_version=le16(p+pos+2);h->country=p[pos+4];h->num_desc=p[pos+5];h->report_type=p[pos+6];h->report_len=le16(p+pos+7);got_h=true;}
        else if(t==USB_DT_ENDPOINT&&l>=7&&got_i&&((p[pos+2]&USB_EP_IN)!=0)&&!got_e){e->address=p[pos+2];e->attributes=p[pos+3];e->max_packet=le16(p+pos+4)&0x7ff;e->interval=p[pos+6];got_e=true;*ec=1;}
        pos+=l;
    }
    (void)got_h;
    return got_i; /* s112: endpoint optional, see above */
}

/* o141: first bulk IN and first bulk OUT endpoint of a config
 * (usb_parse_config above only surfaces the first IN endpoint,
 * which the HID paths depend on; this is a separate scanner). */
bool usb_parse_bulk_eps(const u8*p,u32 n,usb_endpoint_info_t*ein,usb_endpoint_info_t*eout){
    if(!p||!ein||!eout)return false;
    bool gi=false,go=false;u32 pos=0;
    while(pos+2<=n){
        u8 l=p[pos],t=p[pos+1];if(!valid(p+pos,n-pos))break;
        if(t==USB_DT_ENDPOINT&&l>=7&&(p[pos+3]&3)==2){
            if((p[pos+2]&USB_EP_IN)&&!gi){ein->address=p[pos+2];ein->attributes=p[pos+3];ein->max_packet=le16(p+pos+4)&0x7ff;ein->interval=p[pos+6];gi=true;}
            else if(!(p[pos+2]&USB_EP_IN)&&!go){eout->address=p[pos+2];eout->attributes=p[pos+3];eout->max_packet=le16(p+pos+4)&0x7ff;eout->interval=p[pos+6];go=true;}
        }
        pos+=l;
    }
    return gi&&go;
}
