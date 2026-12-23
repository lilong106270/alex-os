#ifndef LONGOS_VMMOUSE_H
#define LONGOS_VMMOUSE_H
#include "types.h"

/* s142 VMware backdoor absolute pointer: IO port
   0x5658, eax = magic 0x564D5868 ('VMXh'), ecx =
   command, ebx = argument; results in eax/ebx/ecx/
   edx. GETVERSION answers ebx == magic. ABSPOINTER
   commands enable/disable the absolute pointer and
   report queued packets. Clean implementation from
   the backdoor register protocol. */
#define VMMOUSE_PORT  0x5658u
#define VMMOUSE_MAGIC 0x564D5868u

#define VMMOUSE_CMD_GETVERSION       10u
#define VMMOUSE_CMD_ABSPOINTER_DATA  39u
#define VMMOUSE_CMD_ABSPOINTER_STATUS 40u
#define VMMOUSE_CMD_ABSPOINTER_COMMAND 41u

#define VMMOUSE_ABS_ENABLE  0x45414552u /* 'REAE' */
#define VMMOUSE_ABS_DISABLE 0xF5u

static inline bool vmmouse_version_ok(u32 eax, u32 ebx){
    return ebx == VMMOUSE_MAGIC && eax != 0 &&
           eax != 0xFFFFFFFFu;
}
static inline u32 vmmouse_status_words(u32 status){
    return status & 0xFFFFu;
}
static inline bool vmmouse_status_sane(u32 status){
    /* Low half is queued word count; a freshly enabled
       pointer queues at most a few packets. */
    return vmmouse_status_words(status) < 0x1000u;
}
bool vmmouse_init(void);
#endif
