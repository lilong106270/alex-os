#ifndef LONGOS_I2C_DDC_H
#define LONGOS_I2C_DDC_H
#include "types.h"

/* s148 DDC EDID ROM over the I801 SMBus host.
   Real displays answer DDC at 0x50; the rig puts
   the QEMU i2c-ddc model at 0x51 to avoid the
   q35 SPD EEPROM at 0x50. EDID base block starts
   with the fixed header 00 FF FF FF FF FF FF 00.
   Clean implementation. */
#define I2C_DDC_ADDR 0x51u
#define I2C_DDC_HDR_LEN 8u

static inline bool i2c_ddc_hdr_ok(const u8 *b, u32 n){
    if(n < I2C_DDC_HDR_LEN) return false;
    if(b[0] != 0x00u || b[7] != 0x00u) return false;
    for(u32 i = 1; i < 7; i++)
        if(b[i] != 0xFFu) return false;
    return true;
}
bool i2c_ddc_init(void);
#endif
