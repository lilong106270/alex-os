#ifndef LONGOS_SMBUS_H
#define LONGOS_SMBUS_H
#include "types.h"

/* s141 Intel I801 SMBus host (ICH6..PCH): IO BAR4,
   HST_STS 0x00, HST_CNT 0x02, HST_CMD 0x03, XMIT_SLVA
   0x04, HST_D0 0x05, HST_D1 0x06, BLOCK_DATA 0x07.
   Host enable is config 0x40 bit0. Clean implementation
   from the I801 register layout. */
#define SMBUS_REG_STS   0x00u
#define SMBUS_REG_CNT   0x02u
#define SMBUS_REG_CMD   0x03u
#define SMBUS_REG_SLVA  0x04u
#define SMBUS_REG_D0    0x05u
#define SMBUS_REG_D1    0x06u

#define SMBUS_STS_BYTE_DONE 0x80u
#define SMBUS_STS_INUSE     0x40u
#define SMBUS_STS_FAILED    0x10u
#define SMBUS_STS_BUS_ERR   0x08u
#define SMBUS_STS_DEV_ERR   0x04u
#define SMBUS_STS_INTR      0x02u
#define SMBUS_STS_HOST_BUSY 0x01u
#define SMBUS_STS_CLEAR     0xFFu

#define SMBUS_CNT_START     0x40u
#define SMBUS_PROTO_QUICK   0x00u
#define SMBUS_PROTO_BYTE    0x04u
#define SMBUS_PROTO_BYTE_DATA 0x08u
#define SMBUS_PROTO_WORD_DATA 0x0Cu
#define SMBUS_PROTO_BLOCK   0x14u
#define SMBUS_REG_BLOCK     0x07u
#define SMBUS_REG_AUX_CTL   0x0Du
#define SMBUS_AUX_E32B      0x02u
#define SMBUS_BLOCK_MAX     32u

/* Echo probe address: 0x50 is occupied by the q35/PC
   SPD EEPROM (rig diag1: boot2 without i2c-echo still
   ACKed at 0x50), so the selftest slave sits at 0x49. */
#define SMBUS_ECHO_ADDR 0x49u
#define SMBUS_ECHO_VAL  0xA5u
#define SMBUS_ECHO_CMD  0x14u

static inline bool smbus_id_match(u16 vendor, u16 device){
    if(vendor != 0x8086u) return false;
    switch(device){
    case 0x24C3u: /* ICH4 */  case 0x24D3u: /* ICH5 */
    case 0x266Au: /* ICH6 */  case 0x27DAu: /* ICH7 */
    case 0x283Eu: /* ICH8 */  case 0x2930u: /* ICH9 */
    case 0x3A30u: /* ICH10 */ case 0x3A60u:
    case 0x1C22u: /* 6 series */ case 0x1D22u:
    case 0x8C22u: /* 8 series */ case 0x8D22u:
    case 0x9C22u: /* Lynx Point-LP */
    case 0xA123u: /* Sunrise Point */
    case 0x9D23u: /* Sunrise Point-LP */
    case 0xA2A3u: /* Lewisburg */
    case 0xA323u: /* Cannon Lake */
    case 0x02A3u: /* Comet Lake */
    case 0x43A3u: /* Tiger Lake */
    case 0x7AA3u: /* Alder Lake */
    case 0x7A23u: case 0x54A3u:
        return true;
    default:
        return false;
    }
}
static inline u8 smbus_slva(u8 addr, bool read){
    return (u8)((addr << 1) | (read ? 1u : 0u));
}
static inline u8 smbus_cnt(u8 proto){
    return (u8)(SMBUS_CNT_START | proto);
}
static inline bool smbus_sts_ok(u8 sts){
    return (sts & SMBUS_STS_INTR) != 0 &&
           (sts & (SMBUS_STS_FAILED | SMBUS_STS_BUS_ERR |
                   SMBUS_STS_DEV_ERR)) == 0;
}
static inline bool smbus_sts_dev_err(u8 sts){
    return (sts & SMBUS_STS_DEV_ERR) != 0;
}
bool smbus_init(void);
/* s144: shared host + block transfers (IPMI SSIF).
   smbus_host_ensure finds/enables the I801 host once;
   block write/read return final HST_STS (0xFF timeout,
   DEV_ERR bit set when the slave NACKs). */
bool smbus_host_ensure(void);
u8 smbus_block_write(u8 addr, u8 cmd, const u8 *data, u32 n);
u8 smbus_block_read(u8 addr, u8 cmd, u8 *data, u32 *n_io);
/* s148: byte send/receive (DDC EDID ROM). Return
   final HST_STS; DEV_ERR when the slave NACKs. */
u8 smbus_send_byte(u8 addr, u8 val);
u8 smbus_recv_byte(u8 addr, u8 *val);
#endif
