/* ipmi_isa_bt.c - s148 ISA IPMI BT, polled Get
   Device ID over IO 0xE4 (control +0, data +1).
   BT control bits toggle on write; sequence mirrors
   s147 PCI BT: reset flags, drain, write
   [len][netfn][seq][cmd], H2B_ATN, wait B2H_ATN,
   clear B2H, read [len][netfn][seq][cmd][cc]...
   Silent when control reads 0xFF (no device);
   present but failing is loud, never fatal. */
#include "ipmi_isa_bt.h"
#ifndef IPMI_ISA_BT_HOST_TEST
#include "ipmi_kcs.h"
#include "serial.h"

#define BT_H_BUSY 0x40u

static u8 bt_in(u32 off){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v)
                     : "Nd"((u16)(IPMI_ISA_BT_BASE + off)));
    return v;
}
static void bt_out(u32 off, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v),
                     "Nd"((u16)(IPMI_ISA_BT_BASE + off)));
}

bool ipmi_isa_bt_init(void){
    u8 st0 = bt_in(0);
    if(!ipmi_isa_bt_present(st0))
        return false;   /* absent: silent */
    u8 resp[32];
    u32 rlen = 0;
    u8 ctrl = 0, st1 = 0;
    bool ok = false;
    u8 cmd_byte = IPMI_CMD_GET_DEVICE_ID;
    if(bt_in(0) & BT_H_BUSY) bt_out(0, BT_H_BUSY);
    bt_out(0, IPMI_BT_CLR_WR_PTR);
    bt_out(0, IPMI_BT_SMS_ATN);
    if(bt_in(0) & IPMI_BT_B2H_ATN){
        bt_out(0, BT_H_BUSY);
        bt_out(0, IPMI_BT_B2H_ATN);
        u8 dlen = bt_in(1);
        for(u32 n = 0; n < dlen && n < 64; n++)
            (void)bt_in(1);
        bt_out(0, IPMI_BT_CLR_RD_PTR);
        if(bt_in(0) & BT_H_BUSY) bt_out(0, BT_H_BUSY);
        bt_out(0, IPMI_BT_CLR_WR_PTR);
    }
    st1 = bt_in(0);
    bt_out(1, ipmi_bt_msg_len(3));
    bt_out(1, ipmi_req_byte0(IPMI_NETFN_APP, 0));
    bt_out(1, IPMI_ISA_BT_SEQ);
    bt_out(1, cmd_byte);
    bt_out(0, IPMI_BT_H2B_ATN);
    bool ready = false;
    for(u32 t = 0; t < 200000u; t++){
        ctrl = bt_in(0);
        if(ctrl & IPMI_BT_B2H_ATN){ ready = true; break; }
        __asm__ volatile("pause");
    }
    if(ready){
        bt_out(0, BT_H_BUSY);
        bt_out(0, IPMI_BT_B2H_ATN);
        u8 len = bt_in(1);
        if(ipmi_bt_len_ok(len, 32)){
            for(u32 n = 0; n < len; n++){
                u8 b = bt_in(1);
                if(rlen < sizeof(resp)) resp[rlen++] = b;
            }
            ok = rlen >= 5 &&
                 resp[0] == ipmi_req_byte0(IPMI_NETFN_APP + 1, 0) &&
                 resp[1] == IPMI_ISA_BT_SEQ &&
                 resp[2] == cmd_byte &&
                 resp[3] == 0;
        }
        bt_out(0, IPMI_BT_CLR_RD_PTR);
        if(bt_in(0) & BT_H_BUSY) bt_out(0, BT_H_BUSY);
    }
    serial_text("[IPMI-ISA-BT] io=");
    serial_hex32(IPMI_ISA_BT_BASE);
    serial_text(" st0="); serial_hex32(st0);
    serial_text(" st1="); serial_hex32(st1);
    serial_text(" ctrl="); serial_hex32(ctrl);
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
#endif
