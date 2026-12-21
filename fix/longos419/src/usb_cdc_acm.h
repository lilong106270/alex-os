/* usb_cdc_acm.h - s114 P7: USB CDC-ACM serial + CH340 recognition.
 * CDC-ACM (class 02 subclass 02 + data iface 0A) is guest-verifiable
 * with QEMU usb-serial. CH340/CH341 (1a86:7523/5523/7522) has no
 * QEMU model: descriptor recognition + divisor encoding are
 * host-tested, claim/init NOT verified on hardware (stated). */
#ifndef LONGOS_USB_CDC_ACM_H
#define LONGOS_USB_CDC_ACM_H
#include "types.h"
#include "usb_enum.h"

typedef struct {
    bool found; u8 ctrl_iface; u8 data_iface;
    u8 in_addr, out_addr, intr_addr;
    u16 in_mps, out_mps, intr_mps; u8 intr_iv;
} cdc_acm_info_t;

/* Pure descriptor scan (host-testable). */
static inline bool cdc_acm_scan_config(const u8 *p, u32 n, cdc_acm_info_t *o){
    if(!p||!o)return false;
    for(u32 i=0;i<sizeof(*o);i++)((u8*)o)[i]=0;
    int cur=-1; bool ctrl=false,data=false;
    u32 off=0;
    while(off+2<=n){
        u8 len=p[off],type=p[off+1];
        if(len<2||off+len>n)break;
        if(type==4&&len>=9){
            cur=p[off+2];
            if(p[off+5]==0x02&&p[off+6]==0x02){ctrl=true;o->ctrl_iface=(u8)cur;}
            else if(p[off+5]==0x0A){data=true;o->data_iface=(u8)cur;}
            else cur=-2;
        }else if(type==5&&len>=7&&cur>=0){
            u8 addr=p[off+2],attr=p[off+3]&3;
            u16 mps=(u16)(p[off+4]|(p[off+5]<<8));
            if(attr==3&&(addr&0x80)){o->intr_addr=addr;o->intr_mps=mps;o->intr_iv=p[off+6];}
            else if(attr==2&&(addr&0x80)){o->in_addr=addr;o->in_mps=mps;}
            else if(attr==2){o->out_addr=addr;o->out_mps=mps;}
        }
        off+=len;
    }
    o->found=ctrl&&data&&o->in_addr&&o->out_addr;
    return o->found;
}

/* CDC line coding: dwDTERate LE, bCharFormat, bParityType, bDataBits. */
static inline void cdc_acm_line_coding(u8 out[7],u32 baud){
    out[0]=(u8)baud;out[1]=(u8)(baud>>8);out[2]=(u8)(baud>>16);out[3]=(u8)(baud>>24);
    out[4]=0;out[5]=0;out[6]=8;
}

/* CH340 divisor: baud = 1532620800 / (divisor<<ps) style encoding
 * used by ch341.c (host-tested constants, hardware unverified).
 * Returns packed factor for common rates, 0 if unsupported. */
static inline u32 ch340_baud_factor(u32 baud){
    switch(baud){
        case 9600: return 0xB202; case 19200: return 0xD902;
        case 38400: return 0x6403; case 57600: return 0x9803;
        case 115200: return 0xCC03; case 230400: return 0xE603;
        case 460800: return 0xF303; case 921600: return 0xF903; /* s117: was 0xF703, formula says F903 */
        default: return 0;
    }
}
static inline bool ch340_is_device(u16 vid,u16 pid){
    return vid==0x1A86&&(pid==0x7523||pid==0x5523||pid==0x7522||pid==0x7584);
}
/* s117 CH340 claim: vendor request numbers (ch341 protocol,
 * clean-room constants; hardware unverified, stated). */
#define CH340_REQ_VERSION 0x5F
#define CH340_REQ_READ_REG 0x95
#define CH340_REQ_WRITE_REG 0x9A
#define CH340_REQ_SERIAL_INIT 0xA1
#define CH340_REQ_MODEM_CTRL 0xA4
#define CH340_LCR_8N1 0xC3   /* RX|TX enable, 8 data bits */
/* Baud register pair: write reg 0x1312=index a, reg 0x0F2C=index b.
 * factor=1532620800/baud, divisor 3, negated into a/b. */
static inline bool ch340_baud_regs(u32 baud,u16*a,u16*b){
    if(!baud||!a||!b)return false;
    u32 factor=1532620800u/baud; u32 divisor=3;
    while(factor>0xFFF0u&&divisor){factor>>=3;divisor--;}
    if(factor>0xFFF0u)return false;
    u32 neg=0x10000u-factor;
    *a=(u16)((neg&0xFF00u)|divisor); *b=(u16)(neg&0xFFu);
    return true;
}
/* Modem control wValue: inverted RTS(1<<6)|DTR(1<<5). */
static inline u16 ch340_modem_value(bool rts,bool dtr){
    u32 c=(rts?0x40u:0)|(dtr?0x20u:0);
    return (u16)(~c);
}
/* First bulk IN/OUT endpoint pair in a config blob (pure). */
static inline bool usb_bulk_scan_config(const u8*p,u32 n,u8*in_addr,u8*out_addr,
                                        u16*in_mps,u16*out_mps){
    if(!p||!in_addr||!out_addr||!in_mps||!out_mps)return false;
    *in_addr=0;*out_addr=0;*in_mps=64;*out_mps=64;
    u32 off=0;
    while(off+2<=n){
        u8 len=p[off],type=p[off+1];
        if(len<2||off+len>n)break;
        if(type==5&&len>=7&&(p[off+3]&3)==2){
            u8 a=p[off+2];
            u16 m=(u16)(p[off+4]|(p[off+5]<<8));
            if((a&0x80)&&!*in_addr){*in_addr=a;*in_mps=m;}
            else if(!(a&0x80)&&!*out_addr){*out_addr=a;*out_mps=m;}
        }
        off+=len;
    }
    return *in_addr&&*out_addr;
}

bool usb_cdc_acm_attach(usb_enum_device_t *d);
bool usb_cdc_acm_present(void);
#endif

/* s114 FTDI (QEMU usb-serial is FT232 0403:6001, guest-verifiable).
 * Baud divisor encoding (ftdi_sio): 3MHz base, fractional bits. */
static inline bool ftdi_is_device(u16 vid,u16 pid){
    return vid==0x0403&&(pid==0x6001||pid==0x6010||pid==0x6011||pid==0x6014||pid==0x6015);
}
static inline u16 ftdi_baud_divisor(u32 baud){
    switch(baud){
        case 9600: return 0x4138; case 19200: return 0x809C;
        case 38400: return 0xC04E; case 57600: return 0x0034;
        case 115200: return 0x001A; case 230400: return 0x000D;
        case 460800: return 0x4006; case 921600: return 0x8003;
        default: return 0;
    }
}
/* FTDI RX packets carry 2 status bytes per 64-byte packet. */
static inline u32 ftdi_strip_status(const u8 *in,u32 n,u8 *out){
    u32 o=0;
    for(u32 off=0;off<n;off+=64){
        u32 chunk=n-off>64?64:n-off;
        for(u32 i=2;i<chunk;i++)out[o++]=in[off+i];
    }
    return o;
}
