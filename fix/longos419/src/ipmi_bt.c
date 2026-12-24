/* ipmi_bt.c - s147 PCI IPMI BT, polled Get Device
   ID over BAR0 (control +0, data +1, intmask +2).
   BT control bits toggle on write; sequence follows
   the BT state table: reset flags, drain, write
   [len][seq][netfn][cmd], H2B_ATN, wait B2H_ATN,
   clear B2H, read [len][seq][netfn][cmd][cc]...
   Silent when no class 0C/07 prog-if 2 function
   exists; present but failing is loud, never fatal. */
#include "ipmi_bt.h"
#ifndef IPMI_BT_HOST_TEST
#include "ipmi_kcs.h"
#include "pci.h"
#include "serial.h"

#define BT_H_BUSY 0x40u
#define BT_SEQ    0xA7u

static u16 bt_io_base;
static volatile u8 *bt_mmio;
static u8 bt_in(u32 off){
    if(bt_mmio) return bt_mmio[off];
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v)
                     : "Nd"((u16)(bt_io_base + off)));
    return v;
}
static void bt_out(u32 off, u8 v){
    if(bt_mmio){ bt_mmio[off] = v; return; }
    __asm__ volatile("outb %0,%1" :: "a"(v),
                     "Nd"((u16)(bt_io_base + off)));
}
static u8 bt_status(void){ return bt_in(0); }
static void bt_ctrl(u8 v){ bt_out(0, v); }

bool ipmi_bt_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !ipmi_bt_match(dv->class_code,
                                 dv->subclass, dv->prog_if))
            continue;
        bt_io_base = 0;
        bt_mmio = 0;
        for(u32 b = 0; b < 6; b++){
            if(!dv->bars[b]) continue;
            if(dv->bar_is_io[b])
                bt_io_base = (u16)dv->bars[b];
            else
                bt_mmio = (volatile u8 *)(uptr)dv->bars[b];
            break;
        }
        if(!bt_io_base && !bt_mmio){
            serial_text("[IPMI-BT] FAIL no BAR id=");
            serial_hex32(dv->vendor);
            serial_text(":");
            serial_hex32(dv->device);
            serial_text("\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0003u));
        u8 st0 = bt_status();
        u8 resp[32];
        u32 rlen = 0;
        u8 ctrl = 0, st1 = 0;
        u32 variant = 0;
        bool ok = false;
        for(variant = 0; variant < 1 && !ok; variant++){
            u8 cmd_byte = IPMI_CMD_GET_DEVICE_ID;
            if(bt_status() & BT_H_BUSY) bt_ctrl(BT_H_BUSY);
            bt_ctrl(IPMI_BT_CLR_WR_PTR);
            bt_ctrl(IPMI_BT_SMS_ATN);
            if(bt_status() & IPMI_BT_B2H_ATN){
                bt_ctrl(BT_H_BUSY);
                bt_ctrl(IPMI_BT_B2H_ATN);
                u8 dlen = bt_in(1);
                for(u32 n = 0; n < dlen && n < 64; n++)
                    (void)bt_in(1);
                bt_ctrl(IPMI_BT_CLR_RD_PTR);
                if(bt_status() & BT_H_BUSY) bt_ctrl(BT_H_BUSY);
                bt_ctrl(IPMI_BT_CLR_WR_PTR);
            }
            st1 = bt_status();
            bt_out(1, ipmi_bt_msg_len(3));
            bt_out(1, ipmi_req_byte0(IPMI_NETFN_APP, 0));
            bt_out(1, BT_SEQ);
            bt_out(1, cmd_byte);
            bt_ctrl(IPMI_BT_H2B_ATN);
            bool ready = false;
            for(u32 t = 0; t < 200000u; t++){
                ctrl = bt_status();
                if(ctrl & IPMI_BT_B2H_ATN){ ready = true; break; }
                __asm__ volatile("pause");
            }
            rlen = 0;
            if(!ready) continue;
            bt_ctrl(BT_H_BUSY);
            bt_ctrl(IPMI_BT_B2H_ATN);
            u8 len = bt_in(1);
            if(ipmi_bt_len_ok(len, 32)){
                for(u32 n = 0; n < len; n++){
                    u8 b = bt_in(1);
                    if(rlen < sizeof(resp)) resp[rlen++] = b;
                }
                ok = rlen >= 5 &&
                     resp[0] == ipmi_req_byte0(IPMI_NETFN_APP + 1, 0) &&
                     resp[1] == BT_SEQ && resp[2] == cmd_byte &&
                     resp[3] == 0;
            }
            bt_ctrl(IPMI_BT_CLR_RD_PTR);
            if(bt_status() & BT_H_BUSY) bt_ctrl(BT_H_BUSY);
        }
        variant--;
        serial_text("[IPMI-BT] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" io="); serial_hex32(bt_io_base);
        serial_text(" st0="); serial_hex32(st0);
        serial_text(" st1="); serial_hex32(st1);
        serial_text(" ctrl="); serial_hex32(ctrl);
        serial_text(" var="); serial_hex32(variant);
        serial_text(" rlen="); serial_hex32(rlen);
        serial_text(" resp=");
        for(u32 n = 0; n < rlen && n < 8; n++){
            serial_hex32(resp[n]);
            serial_text(n == 7 || n + 1 == rlen ? "" : ":");
        }
        if(ok){
            serial_text(" cc="); serial_hex32(resp[3]);
            serial_text(" PASS (unverified on real hw)\r\n");
            return true;
        }
        serial_text(" FAIL\r\n");
        return false;
    }
    return false;   /* absent: silent */
}
#endif
