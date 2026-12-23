#ifndef LONGOS_CTUCAN_H
#define LONGOS_CTUCAN_H
#include "types.h"

/* s143 CTU CAN FD PCI card (1760:ff00): BAR0 is the PCI
   bridge window (first dword: 0xC0000000 | core count),
   BAR1 holds the CAN FD cores (64KiB, one 32KiB window
   per core). Core register 0 is DEVICE_ID: low 16 bits
   0xCAFD, high 16 bits core version (major<<8|minor).
   Clean implementation from the CTU CAN FD register
   layout; frames are not sent by this claim path. */
#define CTUCAN_VENDOR   0x1760u
#define CTUCAN_DEVICE   0xFF00u
#define CTUCAN_BRIDGE_ID_MASK 0xFF000000u
#define CTUCAN_BRIDGE_ID      0xC0000000u
#define CTUCAN_CORE_STRIDE    0x8000u
#define CTUCAN_REG_DEVICE_ID  0x00u
#define CTUCAN_ID_VALUE       0xCAFDu
static inline bool ctucan_id_match(u16 vendor, u16 device){
    return vendor == CTUCAN_VENDOR && device == CTUCAN_DEVICE;
}
static inline u32 ctucan_bridge_cores(u32 bridge_id){
    if((bridge_id & CTUCAN_BRIDGE_ID_MASK) != CTUCAN_BRIDGE_ID)
        return 0;
    return bridge_id & 0xFFu;
}
static inline bool ctucan_device_id_ok(u32 reg){
    return (reg & 0xFFFFu) == 0xCAFDu &&
           (reg >> 16) != 0 && (reg >> 16) != 0xFFFFu;
}
static inline u32 ctucan_version_major(u32 reg){
    return (reg >> 24) & 0xFFu;
}
static inline u32 ctucan_version_minor(u32 reg){
    return (reg >> 16) & 0xFFu;
}
bool ctucan_init(void);
#endif
