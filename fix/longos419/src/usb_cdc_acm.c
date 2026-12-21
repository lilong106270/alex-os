/* usb_cdc_acm.c - s114 P7 CDC-ACM serial (QEMU usb-serial verified)
 * + CH340 recognition (hardware unverified, stated). */
#include "types.h"
#include "usb_cdc_acm.h"
#include "usb_enum.h"
#include "xhci_hid3.h"
#include "serial.h"

/* s117: up to 4 serial devices, per-device RX buffer (the single
 * shared buffer/present flag made a second serial device
 * unclaimable and would have aliased armed bulk-IN TRBs). */
#define ACM_MAX_DEVS 4
static u32 present_count;
static u8 rx_bufs[ACM_MAX_DEVS][512] __attribute__((aligned(64)));

bool usb_cdc_acm_present(void){return present_count>0;}

bool usb_cdc_acm_attach(usb_enum_device_t *d){
    if(!d||!d->configured||present_count>=ACM_MAX_DEVS)return false;
    u8 *rx_buf=rx_bufs[present_count];
    if(ch340_is_device(d->vid,d->pid)){
        /* s117 claim+init (ch341 protocol sequence; no QEMU model,
         * hardware unverified -- PASS only on echo). */
        u8 in_addr=0,out_addr=0;u16 in_mps=64,out_mps=64;
        if(!usb_bulk_scan_config(d->config_raw,d->config_len,
                                 &in_addr,&out_addr,&in_mps,&out_mps)){
            serial_text("[CH340] no bulk eps\r\n");return false;
        }
        serial_text("[CH340] claim vid=");serial_hex32(d->vid);
        serial_text(" pid=");serial_hex32(d->pid);
        serial_text(" in=");serial_hex32(in_addr);
        serial_text(" out=");serial_hex32(out_addr);serial_text("\r\n");
        static u8 reg[2] __attribute__((aligned(64)));
        u32 stage=0;
        if(xhci_hid3_control(d->slot,0xC0,CH340_REQ_VERSION,0,0,reg,2,true))stage|=1;
        serial_text("[CH340] version=");serial_hex32(reg[0]|(reg[1]<<8));serial_text("\r\n");
        if(xhci_hid3_control(d->slot,0x40,CH340_REQ_SERIAL_INIT,0,0,0,0,false))stage|=2;
        if(xhci_hid3_control(d->slot,0xC0,CH340_REQ_READ_REG,0x2518,0,reg,2,true))stage|=4;
        if(xhci_hid3_control(d->slot,0x40,CH340_REQ_WRITE_REG,0x2518,0x0050,0,0,false))stage|=8;
        if(xhci_hid3_control(d->slot,0xC0,CH340_REQ_READ_REG,0x0706,0,reg,2,true))stage|=16;
        if(xhci_hid3_control(d->slot,0x40,CH340_REQ_SERIAL_INIT,0x501F,0xD90A,0,0,false))stage|=32;
        if(xhci_hid3_control(d->slot,0x40,CH340_REQ_MODEM_CTRL,
                             ch340_modem_value(true,true),0,0,0,false))stage|=64;
        u16 ba=0,bb=0; ch340_baud_regs(115200,&ba,&bb);
        if(xhci_hid3_control(d->slot,0x40,CH340_REQ_WRITE_REG,0x1312,ba,0,0,false))stage|=128;
        if(xhci_hid3_control(d->slot,0x40,CH340_REQ_WRITE_REG,0x0F2C,bb,0,0,false))stage|=256;
        if(xhci_hid3_control(d->slot,0x40,CH340_REQ_WRITE_REG,0x0018,CH340_LCR_8N1,0,0,false))stage|=512;
        serial_text("[CH340] init stage=");serial_hex32(stage);
        serial_text(" baud_a=");serial_hex32(ba);
        serial_text(" baud_b=");serial_hex32(bb);serial_text("\r\n");
        int bi=xhci_hid3_add_bulk(d->slot,in_addr,in_mps,true);
        int bo=xhci_hid3_add_bulk(d->slot,out_addr,out_mps,false);
        if(bi<0||bo<0){serial_text("[CH340] FAIL bulk setup\r\n");return false;}
        present_count++;
        if(!xhci_hid3_bulk_arm(bi,rx_buf,512)){
            serial_text("[CH340] FAIL rx arm\r\n");return false;
        }
        static const char ping[]="ALEX-CH340-PING\n";
        u32 actual=0;
        if(!xhci_hid3_bulk_xfer(bo,(void*)ping,sizeof ping-1,&actual)){
            serial_text("[CH340] FAIL tx\r\n");return false;
        }
        serial_text("[CH340] tx ping bytes=");serial_hex32(actual);serial_text("\r\n");
        for(u32 spin=0;spin<60000000;spin++){
            xhci_hid3_poll();
            u32 resid=0;int cc=xhci_hid3_bulk_status(bi,&resid);
            if(cc>=0){
                u32 got=resid<=512?512-resid:0;
                serial_text("[CH340] rx cc=");serial_hex32((u32)cc);
                serial_text(" bytes=");serial_hex32(got);serial_text("\r\n");
                if(got>=4){serial_text("[CH340] PASS echo\r\n");return true;}
                break;
            }
            __asm__ volatile("pause");
        }
        serial_text("[CH340] claimed, no echo within bound (unverified hw)\r\n");
        return true;
    }
    if(ftdi_is_device(d->vid,d->pid)){
        /* scan bulk endpoints generically */
        u8 in_addr=0,out_addr=0;u16 in_mps=64,out_mps=64;
        u32 off=0;
        while(off+2<=(u32)d->config_len){
            u8 len=d->config_raw[off],type=d->config_raw[off+1];
            if(len<2||off+len>(u32)d->config_len)break;
            if(type==5&&len>=7&&(d->config_raw[off+3]&3)==2){
                u8 a=d->config_raw[off+2];
                u16 m=(u16)(d->config_raw[off+4]|(d->config_raw[off+5]<<8));
                if(a&0x80){in_addr=a;in_mps=m;}else{out_addr=a;out_mps=m;}
            }
            off+=len;
        }
        if(!in_addr||!out_addr){serial_text("[FTDI] no bulk eps\r\n");return false;}
        serial_text("[FTDI] claim vid=");serial_hex32(d->vid);
        serial_text(" pid=");serial_hex32(d->pid);
        serial_text(" in=");serial_hex32(in_addr);
        serial_text(" out=");serial_hex32(out_addr);serial_text("\r\n");
        /* vendor: reset, set baud 115200, 8N1, DTR|RTS (wIndex=0;
         * QEMU FTDI model does not complete wIndex=1 vendor reqs) */
        serial_text("[FTDI] vendor reset=");serial_hex32(xhci_hid3_control(d->slot,0x40,0x00,0,0,0,0,false)?1:0);serial_text("\r\n");
        serial_text("[FTDI] vendor baud=");serial_hex32(xhci_hid3_control(d->slot,0x40,0x03,ftdi_baud_divisor(115200),0,0,0,false)?1:0);serial_text("\r\n");
        xhci_hid3_control(d->slot,0x40,0x04,0x0008,0,0,0,false);
        xhci_hid3_control(d->slot,0x40,0x01,0x0303,0,0,0,false);
        int bi=xhci_hid3_add_bulk(d->slot,in_addr,in_mps,true);
        int bo=xhci_hid3_add_bulk(d->slot,out_addr,out_mps,false);
        if(bi<0||bo<0){serial_text("[FTDI] FAIL bulk setup\r\n");return false;}
        present_count++;
        if(!xhci_hid3_bulk_arm(bi,rx_buf,512)){
            serial_text("[FTDI] FAIL rx arm\r\n");return false;}
        static const char ping[]="ALEX-FTDI-PING\n";
        u32 actual=0;
        if(!xhci_hid3_bulk_xfer(bo,(void*)ping,sizeof ping-1,&actual)){
            serial_text("[FTDI] FAIL tx\r\n");return false;}
        serial_text("[FTDI] tx ping bytes=");serial_hex32(actual);serial_text("\r\n");
        for(u32 spin=0;spin<60000000;spin++){
            xhci_hid3_poll();
            u32 resid=0;int cc=xhci_hid3_bulk_status(bi,&resid);
            if(cc>=0){
                u32 got=resid<=512?512-resid:0;
                static u8 clean[512];
                u32 cl=ftdi_strip_status(rx_buf,got,clean);
                serial_text("[FTDI] rx cc=");serial_hex32((u32)cc);
                serial_text(" bytes=");serial_hex32(got);
                serial_text(" clean=");serial_hex32(cl);serial_text(" data=");
                for(u32 i=0;i<cl&&i<32;i++){
                    char c=(char)clean[i];
                    if(c>=32&&c<127){char t[2]={c,0};serial_text(t);}
                }
                serial_text("\r\n");
                if(cl>=4){serial_text("[FTDI] PASS echo\r\n");return true;}
                break;
            }
            __asm__ volatile("pause");
        }
        serial_text("[FTDI] claimed, no echo within bound\r\n");
        return true;
    }
    cdc_acm_info_t info;
    if(!cdc_acm_scan_config(d->config_raw,d->config_len,&info))return false;
    serial_text("[CDC-ACM] ctrl=");serial_hex32(info.ctrl_iface);
    serial_text(" data=");serial_hex32(info.data_iface);
    serial_text(" in=");serial_hex32(info.in_addr);
    serial_text(" out=");serial_hex32(info.out_addr);serial_text("\r\n");
    u8 lc[7]; cdc_acm_line_coding(lc,115200);
    /* SET_LINE_CODING 0x20, SET_CONTROL_LINE_STATE 0x22 DTR|RTS */
    if(!xhci_hid3_control(d->slot,0x21,0x20,0,info.ctrl_iface,lc,7,false))
        serial_text("[CDC-ACM] set-line-coding refused (continuing)\r\n");
    if(!xhci_hid3_control(d->slot,0x21,0x22,0x0003,info.ctrl_iface,0,0,false))
        serial_text("[CDC-ACM] set-control-line refused (continuing)\r\n");
    int bi=xhci_hid3_add_bulk(d->slot,info.in_addr,info.in_mps,true);
    int bo=xhci_hid3_add_bulk(d->slot,info.out_addr,info.out_mps,false);
    if(bi<0||bo<0){serial_text("[CDC-ACM] FAIL bulk setup\r\n");return false;}
    present_count++;
    if(!xhci_hid3_bulk_arm(bi,rx_buf,512)){
        serial_text("[CDC-ACM] FAIL rx arm\r\n");return false;}
    static const char ping[]="ALEX-ACM-PING\n";
    u32 actual=0;
    if(!xhci_hid3_bulk_xfer(bo,(void*)ping,sizeof ping-1,&actual)){
        serial_text("[CDC-ACM] FAIL tx\r\n");return false;}
    serial_text("[CDC-ACM] tx ping bytes=");serial_hex32(actual);serial_text("\r\n");
    /* wait for peer echo/PONG (rig echoes), bounded */
    for(u32 spin=0;spin<60000000;spin++){
        xhci_hid3_poll();
        u32 resid=0; int cc=xhci_hid3_bulk_status(bi,&resid);
        if(cc>=0){
            u32 got=resid<=512?512-resid:0;
            serial_text("[CDC-ACM] rx cc=");serial_hex32((u32)cc);
            serial_text(" bytes=");serial_hex32(got);serial_text(" data=");
            for(u32 i=0;i<got&&i<32;i++){
                char c=(char)rx_buf[i];
                if(c>=32&&c<127){char s[2]={c,0};serial_text(s);}
            }
            serial_text("\r\n");
            if(got>=4){serial_text("[CDC-ACM] PASS echo\r\n");return true;}
            break;
        }
        __asm__ volatile("pause");
    }
    serial_text("[CDC-ACM] claimed, no echo within bound\r\n");
    return true;
}
