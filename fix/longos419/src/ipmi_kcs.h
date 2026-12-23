#ifndef LONGOS_IPMI_KCS_H
#define LONGOS_IPMI_KCS_H
#include "types.h"

/* s140 IPMI KCS host interface (ISA, data 0xCA2 /
   status+command 0xCA3): control codes WRITE_START 0x61,
   WRITE_END 0x62, READ_BYTE 0x68, GET_STATUS_ABORT 0x60;
   status bits OBF 0x01, IBF 0x02, SMS_ATN 0x04, state in
   bits 7:6 (0 idle, 1 read, 2 write, 3 error). Request
   byte 0 is netfn<<2|lun, byte 1 the command. Clean
   implementation from the IPMI KCS interface layout. */
#define IPMI_KCS_DATA_PORT   0xCA2u
#define IPMI_KCS_STATUS_PORT 0xCA3u
#define IPMI_KCS_ABORT       0x60u
#define IPMI_KCS_WRITE_START 0x61u
#define IPMI_KCS_WRITE_END   0x62u
#define IPMI_KCS_READ_BYTE   0x68u
#define IPMI_KCS_OBF 0x01u
#define IPMI_KCS_IBF 0x02u
#define IPMI_KCS_STATE_IDLE  0u
#define IPMI_KCS_STATE_READ  1u
#define IPMI_KCS_STATE_WRITE 2u
#define IPMI_KCS_STATE_ERROR 3u
#define IPMI_NETFN_APP 0x06u
#define IPMI_CMD_GET_DEVICE_ID 0x01u
static inline u8 ipmi_kcs_state(u8 status){
    return (u8)((status >> 6) & 0x03u);
}
static inline bool ipmi_kcs_absent(u8 status){
    return status == 0xFFu;   /* unclaimed ISA port */
}
static inline u8 ipmi_req_byte0(u8 netfn, u8 lun){
    return (u8)((netfn << 2) | (lun & 0x03u));
}
/* Get Device ID response: netfn+1, cmd, cc, device_id... */
static inline bool ipmi_devid_resp_ok(const u8 *r, u32 len){
    return len >= 8 &&
           r[0] == ipmi_req_byte0(IPMI_NETFN_APP + 1, 0) &&
           r[1] == IPMI_CMD_GET_DEVICE_ID && r[2] == 0;
}
bool ipmi_kcs_init(void);
#endif
