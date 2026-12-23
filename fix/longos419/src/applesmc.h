#ifndef LONGOS_APPLESMC_H
#define LONGOS_APPLESMC_H
#include "types.h"

/* s142 Apple SMC: data port 0x300, command/status port
   0x304. Write a command to the command port, then the
   4-byte key name and a length byte to the data port;
   read commands then return that many data bytes.
   Keys: "#KEY" u32 key count, "OSK0"/"OSK1" 32-byte
   OSK halves, "REV " firmware revision. Clean
   implementation from the SMC port protocol. */
#define APPLESMC_DATA_PORT 0x300u
#define APPLESMC_CMD_PORT  0x304u

#define APPLESMC_CMD_READ          0x10u
#define APPLESMC_CMD_WRITE         0x11u
#define APPLESMC_CMD_GET_KEY_INDEX 0x12u
#define APPLESMC_CMD_GET_KEY_TYPE  0x13u

#define APPLESMC_KEY_LEN   4u
#define APPLESMC_OSK_LEN   32u
#define APPLESMC_MAX_LEN   32u

static inline bool applesmc_status_present(u8 status){
    return status != 0xFFu;
}
static inline u32 applesmc_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | (u32)p[3];
}
static inline bool applesmc_key_count_sane(u32 count){
    return count > 0 && count < 100000u;
}
static inline bool applesmc_osk_prefix_ok(const u8 *p){
    /* QEMU default OSK starts "ourhardwork..."; a real
       SMC returns its own OSK0, so this is a model
       check, printed either way. */
    return p[0] == 'o' && p[1] == 'u' &&
           p[2] == 'r' && p[3] == 'h';
}
bool applesmc_init(void);
#endif
