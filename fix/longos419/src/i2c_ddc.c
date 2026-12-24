/* i2c_ddc.c - s148 DDC EDID ROM claim via the
   shared I801 SMBus host: send-byte sets the ROM
   offset, receive-byte reads sequentially. Reads
   the 8-byte EDID header and prints it. Silent
   when the slave NACKs (DEV_ERR, no device);
   present but wrong header is loud, never fatal. */
#include "i2c_ddc.h"
#ifndef I2C_DDC_HOST_TEST
#include "smbus.h"
#include "serial.h"

bool i2c_ddc_init(void){
    if(!smbus_host_ensure()) return false;
    u8 hdr[I2C_DDC_HDR_LEN];
    u8 sts0 = smbus_send_byte(I2C_DDC_ADDR, 0);
    if(smbus_sts_dev_err(sts0))
        return false;   /* no DDC slave: silent */
    u8 sts = sts0;
    bool io_ok = smbus_sts_ok(sts0);
    for(u32 i = 0; i < I2C_DDC_HDR_LEN && io_ok; i++){
        sts = smbus_recv_byte(I2C_DDC_ADDR, &hdr[i]);
        io_ok = smbus_sts_ok(sts);
    }
    bool ok = io_ok && i2c_ddc_hdr_ok(hdr, I2C_DDC_HDR_LEN);
    serial_text("[I2C-DDC] addr=");
    serial_hex32(I2C_DDC_ADDR);
    serial_text(" sts=");
    serial_hex32(sts0);
    serial_text(":");
    serial_hex32(sts);
    serial_text(" hdr=");
    for(u32 i = 0; i < I2C_DDC_HDR_LEN; i++){
        serial_hex32(hdr[i]);
        serial_text(i + 1 == I2C_DDC_HDR_LEN ? "" : ":");
    }
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
