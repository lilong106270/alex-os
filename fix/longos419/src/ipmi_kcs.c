/* ipmi_kcs.c - s140 IPMI KCS, polled Get Device ID.
   Silent when the status port reads 0xFF (no BMC);
   present but failing is loud, never fatal. */
#include "ipmi_kcs.h"
#ifndef IPMI_KCS_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

static bool kcs_wait_ibf_clear(void){
    for(u32 t = 0; t < 2000000u; t++){
        if(!(inb(IPMI_KCS_STATUS_PORT) & IPMI_KCS_IBF)) return true;
        __asm__ volatile("pause");
    }
    return false;
}
static bool kcs_wait_obf_set(u8 *status_out){
    for(u32 t = 0; t < 2000000u; t++){
        u8 st = inb(IPMI_KCS_STATUS_PORT);
        if(st & IPMI_KCS_OBF){ *status_out = st; return true; }
        __asm__ volatile("pause");
    }
    return false;
}

bool ipmi_kcs_init(void){
    u8 st0 = inb(IPMI_KCS_STATUS_PORT);
    if(ipmi_kcs_absent(st0)) return false;   /* absent: silent */
    u8 resp[32];
    u32 rlen = 0;
    u8 diag_st[8], diag_b[8];
    u32 diag_n = 0;
    bool ok = false;
    /* Write phase: 0x61, netfn byte, 0x62, command byte. */
    if(!kcs_wait_ibf_clear()) goto out;
    outb(IPMI_KCS_STATUS_PORT, IPMI_KCS_WRITE_START);
    if(!kcs_wait_ibf_clear()) goto out;
    outb(IPMI_KCS_DATA_PORT,
         ipmi_req_byte0(IPMI_NETFN_APP, 0));
    if(!kcs_wait_ibf_clear()) goto out;
    outb(IPMI_KCS_STATUS_PORT, IPMI_KCS_WRITE_END);
    if(!kcs_wait_ibf_clear()) goto out;
    outb(IPMI_KCS_DATA_PORT, IPMI_CMD_GET_DEVICE_ID);
    /* Read phase: OBF byte, 0x68 for next, idle ends. */
    for(u32 i = 0; i < 64; i++){
        u8 st;
        if(!kcs_wait_obf_set(&st)) goto out;
        u8 b = inb(IPMI_KCS_DATA_PORT);
        if(diag_n < 8){ diag_st[diag_n] = st; diag_b[diag_n] = b; diag_n++; }
        u8 state = ipmi_kcs_state(st);
        if(state == IPMI_KCS_STATE_ERROR){
            serial_text("[IPMI-KCS] error status=");
            serial_hex32(b); serial_text("\r\n");
            goto out;
        }
        if(rlen < sizeof(resp)) resp[rlen++] = b;
        if(state == IPMI_KCS_STATE_IDLE){ ok = true; break; }
        if(!kcs_wait_ibf_clear()) goto out;
        /* READ_BYTE control code goes to the data-in
           register, unlike WRITE_START/END which go to
           the command register (rig diag2: command-port
           0x68 drove the BMC into ERROR state). */
        outb(IPMI_KCS_DATA_PORT, IPMI_KCS_READ_BYTE);
        if(!kcs_wait_ibf_clear()) goto out;
    }
out:
    serial_text("[IPMI-KCS] st0=");
    serial_hex32(st0);
    serial_text(" rlen=");
    serial_hex32(rlen);
    if(ok && ipmi_devid_resp_ok(resp, rlen)){
        serial_text(" devid=");
        serial_hex32(resp[3]);
        serial_text(" PASS (unverified on real hw)\r\n");
        return true;
    }
    serial_text(" FAIL diag=");
    for(u32 i = 0; i < diag_n; i++){
        serial_hex32(diag_st[i]); serial_text(":");
        serial_hex32(diag_b[i]); serial_text(" ");
    }
    serial_text("\r\n");
    return false;
}
#endif
