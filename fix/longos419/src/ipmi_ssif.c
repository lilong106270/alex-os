/* ipmi_ssif.c - s144 IPMI SSIF over the I801 SMBus
   host, polled. Get Device ID via single-part block
   write/read. Silent when no BMC answers at 0x10
   (DEV_ERR - the I801 host exists on every q35/Intel
   board, the BMC does not); other failures are loud,
   never fatal. */
#include "ipmi_ssif.h"
#ifndef IPMI_SSIF_HOST_TEST
#include "serial.h"
#include "smbus.h"

bool ipmi_ssif_init(void){
    if(!smbus_host_ensure()) return false;
    u8 req[2];
    u32 rn = ssif_build_get_device_id(req);
    u8 sts = smbus_block_write(SSIF_BMC_ADDR,
                               SSIF_CMD_WRITE, req, rn);
    if(smbus_sts_dev_err(sts))
        return false;   /* no BMC: silent */
    u8 resp[SMBUS_BLOCK_MAX];
    u32 n = 0;
    u8 rsts = 0xFFu;
    for(u32 try = 0; try < 50; try++){
        n = sizeof resp;
        rsts = smbus_block_read(SSIF_BMC_ADDR,
                                SSIF_CMD_READ, resp, &n);
        if(smbus_sts_ok(rsts) && n) break;
        for(u32 d = 0; d < 200000; d++)
            __asm__ volatile("pause");
    }
    bool ok = smbus_sts_ok(sts) && smbus_sts_ok(rsts) &&
              ssif_device_id_ok(resp, n);
    serial_text("[SSIF] sts=");
    serial_hex32(sts);
    serial_text(":");
    serial_hex32(rsts);
    serial_text(" n=");
    serial_hex32(n);
    serial_text(" resp=");
    for(u32 i = 0; i < n && i < 8; i++){
        serial_hex32(resp[i]);
        serial_text(":");
    }
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
