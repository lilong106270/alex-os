#ifndef LONGOS_VIRTIO_CONSOLE_H
#define LONGOS_VIRTIO_CONSOLE_H
#include "types.h"

/* s126 virtio-console (virtio 1.x 5.3). Without F_MULTIPORT there is
   a single port: queue 0 = receiveq, queue 1 = transmitq, no control
   queues. Transitional device id 0x1003, modern 0x1043. */
#define VCON_F_MULTIPORT (1u << 1)
#define VCON_RXQ 0
#define VCON_TXQ 1

static inline bool vcon_id_match(u16 vendor, u16 device){
    return vendor == 0x1AF4 && (device == 0x1003 || device == 0x1043);
}
/* Exact byte match of a received buffer against an expected string. */
static inline bool vcon_match(const u8 *buf, u32 len, const char *want){
    u32 n = 0; while(want[n]) n++;
    if(len != n) return false;
    for(u32 i = 0; i < n; i++) if(buf[i] != (u8)want[i]) return false;
    return true;
}
bool virtio_console_init(void);
#endif
