#ifndef LONGOS_VIRTIO_CONSOLE_H
#define LONGOS_VIRTIO_CONSOLE_H
#include "types.h"

/* s126 virtio-console (virtio 1.x 5.3), s127 MULTIPORT extension.
   Without F_MULTIPORT there is a single port: queue 0 = receiveq,
   queue 1 = transmitq, no control queues. With F_MULTIPORT queues
   2/3 are the control receive/transmit queues and port p (p>=1)
   uses queues 4+2(p-1) (receive) and 5+2(p-1) (transmit); port 0
   keeps queues 0/1. Transitional device id 0x1003, modern 0x1043. */
#define VCON_F_MULTIPORT (1u << 1)
#define VCON_RXQ 0
#define VCON_TXQ 1
#define VCON_CTRL_RXQ 2
#define VCON_CTRL_TXQ 3

/* Control events (virtio_console_control). */
#define VCON_EV_DEVICE_READY  0
#define VCON_EV_DEVICE_ADD    1
#define VCON_EV_DEVICE_REMOVE 2
#define VCON_EV_PORT_READY    3
#define VCON_EV_CONSOLE_PORT  4
#define VCON_EV_RESIZE        5
#define VCON_EV_PORT_OPEN     6
#define VCON_EV_PORT_NAME     7

static inline bool vcon_id_match(u16 vendor, u16 device){
    return vendor == 0x1AF4 && (device == 0x1003 || device == 0x1043);
}
static inline u16 vcon_port_rxq(u32 port){
    return port == 0 ? VCON_RXQ : (u16)(4 + 2 * (port - 1));
}
static inline u16 vcon_port_txq(u32 port){
    return port == 0 ? VCON_TXQ : (u16)(5 + 2 * (port - 1));
}
static inline bool vcon_ev_is_add(u16 ev){ return ev == VCON_EV_DEVICE_ADD; }
static inline bool vcon_ev_is_open(u16 ev){ return ev == VCON_EV_PORT_OPEN; }
/* Exact byte match of a received buffer against an expected string. */
static inline bool vcon_match(const u8 *buf, u32 len, const char *want){
    u32 n = 0; while(want[n]) n++;
    if(len != n) return false;
    for(u32 i = 0; i < n; i++) if(buf[i] != (u8)want[i]) return false;
    return true;
}
bool virtio_console_init(void);
#endif
