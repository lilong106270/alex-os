/* O30: Bluetooth over a USB HCI dongle (BR/EDR).
 * Transport rides the xHCI stack: HCI commands via EP0 class control
 * transfers, HCI events via the dongle's interrupt-IN endpoint.
 * Scope: controller init (reset / BD_ADDR / version / event mask) and
 * device inquiry with a result list. No pairing, no ACL, no LE. */
#ifndef LONGOS_BT_H
#define LONGOS_BT_H
#include "types.h"
#include "usb_enum.h"

#define BT_MAX_DEV 8

/* s113: pure HCI event header parse (host-tested). Handles
 * Command Complete (0x0E) and Command Status (0x0F); other
 * events return true with opcode=0. */
typedef struct { u8 code; u16 opcode; u8 status;
                 const u8 *params; u32 params_len; } bt_evt_t;
static inline bool bt_parse_event(const u8 *buf,u32 len,bt_evt_t *out){
    if(!buf||!out||len<2)return false;
    u32 plen=buf[1]; if(plen+2>len)plen=len-2;
    out->code=buf[0]; out->opcode=0; out->status=0xFF;
    out->params=buf+2; out->params_len=plen;
    if(buf[0]==0x0E&&plen>=3){
        out->opcode=(u16)(buf[3]|(buf[4]<<8));
        out->status=plen>=4?buf[5]:0xFF;
        out->params=buf+6; out->params_len=plen>4?plen-4:0;
    }else if(buf[0]==0x0F&&plen>=4){
        out->status=buf[2];
        out->opcode=(u16)(buf[4]|(buf[5]<<8));
        out->params=buf+6; out->params_len=0;
    }
    return true;
}

/* s114: Intel Read Version TLV helpers (host-tested against the
 * usbmon capture; restored s119 after a sync clobbered them).
 * Params are TLVs (type,len,value...) with the status byte already
 * stripped. img_type TLV 0x1C: 1=bootloader, 3=operational. */
static inline bool bt_intel_tlv_find(const u8 *p,u32 n,u8 type,
                                     const u8 **val,u32 *vlen){
    if(!p||!val||!vlen)return false;
    u32 off=0;
    while(off+2<=n){
        u8 t=p[off],l=p[off+1];
        if(off+2u+l>n)return false;
        if(t==type){*val=p+off+2;*vlen=l;return true;}
        off+=2u+l;
    }
    return false;
}
static inline int bt_intel_img_type(const u8 *p,u32 n){
    const u8 *v; u32 vl;
    if(!bt_intel_tlv_find(p,n,0x1C,&v,&vl)||vl<1)return -1;
    return v[0];
}
/* .sfi firmware image plausibility: header+signature floor. */
static inline bool bt_sfi_plausible(u32 len){return len>=644;}

bool bt_attach(usb_enum_device_t *d);   /* claims an E0/01/01 device */
void bt_poll(void);                     /* consume pending HCI events */
bool bt_present(void);
void bt_addr_str(char *buf);            /* "52:54:00:12:34:56" */
u8   bt_hci_version(void);
bool bt_scanning(void);
bool bt_start_inquiry(void);
u32  bt_dev_count(void);
void bt_dev_str(u32 i, char *buf);      /* "AA:BB:CC:DD:EE:FF  CoD 1F020C" */
void bt_summary(char *buf, u32 cap);

#endif
