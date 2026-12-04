#include "usb_msc.h"
#include "xhci_hid3.h"
#include "block.h"
#include "serial.h"

/* USB Mass Storage: Bulk-Only Transport with the SCSI transparent command
   set (INQUIRY / TEST UNIT READY / READ CAPACITY(10) / READ(10) / WRITE(10)
   / SYNCHRONIZE CACHE(10)). One device is supported, attached to the same
   xHCI controller instance as HID (xhci_hid3 plumbing). */

typedef struct {
    bool ready;
    u8 slot, iface, in_addr, out_addr;
    int in_idx, out_idx;
    u32 tag;
    u64 blocks;
    u32 block_size;
} msc_t;

static msc_t msc;
static u8 cbw_buf[31] __attribute__((aligned(64)));
static u8 csw_buf[13] __attribute__((aligned(64)));
static u8 sense_buf[18] __attribute__((aligned(64)));
static u8 inq_buf[36] __attribute__((aligned(64)));
static u8 cap_buf[8] __attribute__((aligned(64)));

static u32 be32(const u8*p){return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3];}
static void put_be32(u8*p,u32 v){p[0]=(u8)(v>>24);p[1]=(u8)(v>>16);p[2]=(u8)(v>>8);p[3]=(u8)v;}
static void put_be16(u8*p,u16 v){p[0]=(u8)(v>>8);p[1]=(u8)v;}
static void put_le32(u8*p,u32 v){p[0]=(u8)v;p[1]=(u8)(v>>8);p[2]=(u8)(v>>16);p[3]=(u8)(v>>24);}

static void msc_recover(void){
    /* Bulk-Only Mass Storage Reset + ClearFeature(HALT) on both endpoints. */
    xhci_hid3_control(msc.slot,0x21,0xFF,0,msc.iface,0,0,false);
    xhci_hid3_control(msc.slot,0x02,0x01,0,msc.in_addr,0,0,false);
    xhci_hid3_control(msc.slot,0x02,0x01,0,msc.out_addr,0,0,false);
}

/* Run one BOT command. Returns true when the CSW reports status 0 (or, for
   commands where the caller tolerates check condition, see bot_status). */
static bool bot(const u8*cdb,u8 cdb_len,void*data,u32 len,bool in,u32*data_actual){
    u32 tag=++msc.tag;
    for(u32 i=0;i<31;i++)cbw_buf[i]=0;
    put_le32(cbw_buf+0,0x43425355u); /* "USBC" */
    put_le32(cbw_buf+4,tag);
    put_le32(cbw_buf+8,len);
    cbw_buf[12]=in?0x80:0x00;
    cbw_buf[13]=0; /* LUN 0 */
    cbw_buf[14]=cdb_len;
    for(u32 i=0;i<cdb_len&&i<16;i++)cbw_buf[15+i]=cdb[i];

    u32 act=0;
    if(!xhci_hid3_bulk_xfer(msc.out_idx,cbw_buf,31,&act)||act!=31){serial_text("[USB MSC] bot: cbw xfer FAIL act=");serial_hex32(act);serial_text("\r\n");goto fail;}
    u32 dact=0;
    if(len){
        if(!xhci_hid3_bulk_xfer(in?msc.in_idx:msc.out_idx,data,len,&dact)){serial_text("[USB MSC] bot: data xfer FAIL\r\n");goto fail;}
        if(!in&&dact!=len)goto fail;
    }
    if(data_actual)*data_actual=dact;
    act=0;
    if(!xhci_hid3_bulk_xfer(msc.in_idx,csw_buf,13,&act)||act!=13){serial_text("[USB MSC] bot: csw xfer FAIL act=");serial_hex32(act);serial_text("\r\n");goto fail;}
    {
        u32 sig=(u32)csw_buf[0]|((u32)csw_buf[1]<<8)|((u32)csw_buf[2]<<16)|((u32)csw_buf[3]<<24);
        u32 ctag=(u32)csw_buf[4]|((u32)csw_buf[5]<<8)|((u32)csw_buf[6]<<16)|((u32)csw_buf[7]<<24);
        if(sig!=0x53425355u||ctag!=tag)goto fail; /* dCSWSignature 0x53425355, stored LE */
    }
    return csw_buf[12]==0;
fail:
    msc_recover();
    return false;
}

static bool scsi_tur(void){
    u8 cdb[6]={0x00,0,0,0,0,0};
    return bot(cdb,6,0,0,false,0);
}
static bool scsi_sense(void){
    u8 cdb[6]={0x03,0,0,0,18,0};
    u32 act=0;
    return bot(cdb,6,sense_buf,18,true,&act);
}

static bool msc_block_io(bool write, u64 lba, u32 count, void*buf){
    u8*b=(u8*)buf;
    while(count){
        u32 chunk=count>128?128:count;
        u8 cdb[10]={0};
        cdb[0]=write?0x2A:0x28;
        put_be32(cdb+2,(u32)lba);
        put_be16(cdb+7,(u16)chunk);
        u32 bytes=chunk*msc.block_size;
        if(!bot(cdb,10,b,bytes,!write,0))return false;
        b+=bytes;
        lba+=chunk;
        count-=chunk;
    }
    return true;
}

static bool msc_read(block_device_t*dev,u64 lba,u32 count,void*buf){
    msc_t*m=(msc_t*)dev->ctx;
    if(!m||!m->ready)return false;
    return msc_block_io(false,lba,count,buf);
}
static bool msc_write(block_device_t*dev,u64 lba,u32 count,const void*buf){
    msc_t*m=(msc_t*)dev->ctx;
    if(!m||!m->ready)return false;
    return msc_block_io(true,lba,count,(void*)buf);
}
static bool msc_flush(void*ctx){
    msc_t*m=(msc_t*)ctx;
    if(!m||!m->ready)return false;
    u8 cdb[10]={0x35,0,0,0,0,0,0,0,0,0};
    return bot(cdb,10,0,0,false,0);
}

/* Scan the raw configuration descriptor for a BOT/SCSI mass-storage
   interface and its bulk endpoints. */
static bool scan_config(usb_enum_device_t*d,u8*iface,u8*in_addr,u16*in_mps,u8*out_addr,u16*out_mps){
    const u8*p=d->config_raw;
    u32 n=d->config_len;
    bool in_msc=false;
    bool have_in=false,have_out=false;
    for(u32 pos=0;pos+2<=n;){
        u8 l=p[pos],t=p[pos+1];
        if(l<2||pos+l>n)break;
        if(t==4&&l>=9){
            if(p[pos+5]==0x08&&p[pos+6]==0x06&&p[pos+7]==0x50){
                in_msc=true;*iface=p[pos+2];
            }else if(in_msc){
                break; /* next interface: stop */
            }
        }else if(t==5&&l>=7&&in_msc){
            u8 addr=p[pos+2];
            u8 attr=p[pos+3]&0x03;
            u16 mps=(u16)(p[pos+4]|((p[pos+5]&0x07)<<8));
            if(attr==2){
                if(addr&0x80){*in_addr=addr;*in_mps=mps;have_in=true;}
                else{*out_addr=addr;*out_mps=mps;have_out=true;}
            }
        }
        pos+=l;
    }
    return in_msc&&have_in&&have_out;
}

bool usb_msc_attach(usb_enum_device_t*d){
    if(!d||!d->configured||msc.ready)return false;
    u8 iface=0,in_addr=0,out_addr=0;
    u16 in_mps=0,out_mps=0;
    if(!scan_config(d,&iface,&in_addr,&in_mps,&out_addr,&out_mps))return false;

    msc.slot=d->slot;msc.iface=iface;msc.in_addr=in_addr;msc.out_addr=out_addr;msc.tag=0;
    serial_text("[USB MSC] eps: in=");serial_hex32(in_addr);serial_text("/");serial_hex32(in_mps);
    serial_text(" out=");serial_hex32(out_addr);serial_text("/");serial_hex32(out_mps);serial_text("\r\n");
    msc.out_idx=xhci_hid3_add_bulk(d->slot,out_addr,out_mps,false);
    if(msc.out_idx<0){serial_text("[USB MSC] FAIL bulk OUT setup\r\n");return false;}
    msc.in_idx=xhci_hid3_add_bulk(d->slot,in_addr,in_mps,true);
    if(msc.in_idx<0){serial_text("[USB MSC] FAIL bulk IN setup\r\n");return false;}

    /* INQUIRY (also flushes out power-on check conditions on many sticks). */
    {
        u8 cdb[6]={0x12,0,0,0,36,0};
        u32 act=0;
        if(!bot(cdb,6,inq_buf,36,true,&act)||act<8){
            serial_text("[USB MSC] FAIL inquiry\r\n");
            return false;
        }
    }
    if(!scsi_tur()){
        scsi_sense();
        if(!scsi_tur()){
            serial_text("[USB MSC] FAIL not ready\r\n");
            return false;
        }
    }
    {
        u8 cdb[10]={0x25,0,0,0,0,0,0,0,0,0};
        u32 act=0;
        if(!bot(cdb,10,cap_buf,8,true,&act)||act!=8){
            serial_text("[USB MSC] FAIL read capacity\r\n");
            return false;
        }
    }
    msc.blocks=(u64)be32(cap_buf)+1;
    msc.block_size=be32(cap_buf+4);
    if(msc.block_size!=512||msc.blocks==0){
        serial_text("[USB MSC] FAIL unsupported block size=\r\n");
        serial_hex32(msc.block_size);
        serial_text("\r\n");
        return false;
    }
    msc.ready=true;
    block_device_t bd={0};
    bd.block_size=msc.block_size;
    bd.block_count=msc.blocks;
    bd.read=msc_read;
    bd.write=msc_write;
    bd.flush=msc_flush;
    bd.ctx=&msc;
    if(!block_register(&bd)){
        msc.ready=false;
        serial_text("[USB MSC] FAIL block registry full\r\n");
        return false;
    }
    serial_text("[USB MSC] PASS sectors=");
    serial_hex64(msc.blocks);
    serial_text("\r\n");
    return true;
}
