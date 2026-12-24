#ifndef LONGOS_IPMI_SSIF_H
#define LONGOS_IPMI_SSIF_H
#include "types.h"

/* s144 IPMI SSIF (SMBus System Interface): BMC slave
   (default 0x10), single-part write is an SMBus block
   write with command 0x02, read is a block read with
   command 0x03; payload is [netfn<<2|lun, cmd, data..]
   and the response [netfn+1<<2|lun, cmd, cc, data..].
   Clean implementation from the SSIF framing. */
#define SSIF_BMC_ADDR   0x10u
#define SSIF_CMD_WRITE  0x02u
#define SSIF_CMD_READ   0x03u
#define SSIF_NETFN_APP  0x06u
#define SSIF_CMD_GET_DEVICE_ID 0x01u

static inline u32 ssif_build_get_device_id(u8 *out){
    out[0] = (u8)(SSIF_NETFN_APP << 2);
    out[1] = SSIF_CMD_GET_DEVICE_ID;
    return 2;
}
/* Validate a Get Device ID response payload. */
static inline bool ssif_device_id_ok(const u8 *r, u32 n){
    return n >= 4 &&
           r[0] == (u8)((SSIF_NETFN_APP + 1u) << 2) &&
           r[1] == SSIF_CMD_GET_DEVICE_ID &&
           r[2] == 0;   /* completion code */
}
bool ipmi_ssif_init(void);
#endif
