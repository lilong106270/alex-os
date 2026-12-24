#ifndef LONGOS_PVPANIC_ISA_H
#define LONGOS_PVPANIC_ISA_H
#include "types.h"

/* s158 QEMU pvpanic ISA device: pvpanic.c (s129)
   claims the PCI variant 1b36:0011 only; the ISA
   face was uncovered. The ISA device publishes
   its event I/O port (default 0x0505) as the
   fw_cfg file etc/pvpanic-port, a 2-byte port
   value whose bytes are palindromic at 0x0505 so
   endianness cannot confuse the claim. Claim
   only: writing a panic event byte to the port
   would trigger the hypervisor panic action, so
   this driver never writes it. Absent file (no
   device / real hardware) is silent. */
#define PVPANIC_ISA_PORT_DEFAULT 0x0505u
#define PVPANIC_ISA_FWCFG_NAME "etc/pvpanic-port"

static inline u16 pvpanic_isa_port_le(const u8 *p){
    return (u16)(p[0] | ((u16)p[1] << 8));
}
static inline bool pvpanic_isa_port_ok(u16 port){
    return port != 0u && port < 0x1000u;
}
static inline bool pvpanic_isa_size_ok(u32 size){
    return size >= 2u && size <= 64u;
}
bool pvpanic_isa_init(void);
#endif
