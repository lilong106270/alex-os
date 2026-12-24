#ifndef LONGOS_PCIE_RP_H
#define LONGOS_PCIE_RP_H
#include "types.h"

/* s149 PCIe root port claim (ioh3420 / generic
   pcie-root-port): PCI-to-PCI bridge class 06/04,
   header type 1, PCIe capability 0x10 in the cap
   chain. Claim + link readback only; hotplug and
   power management stay off. */
#define PCIE_RP_CLASS    0x06u
#define PCIE_RP_SUBCLASS 0x04u
#define PCIE_CAP_ID      0x10u

static inline bool pcie_rp_candidate(u8 class_code, u8 subclass,
                                     u8 header_type){
    return class_code == PCIE_RP_CLASS &&
           subclass == PCIE_RP_SUBCLASS &&
           (header_type & 0x7Fu) == 1u;
}
/* Cap chain walk bound: config space caps live in
   0x40..0xFF, each at least 4 bytes apart. */
static inline bool pcie_rp_cap_off_ok(u8 off){
    return off >= 0x40u && (off & 3u) == 0;
}
/* PCIe cap: +0x02 flags (port type in bits 7:4,
   root port = 4), +0x12 link status. */
static inline bool pcie_rp_is_root_port(u16 flags){
    return ((flags >> 4) & 0xFu) == 4u;
}
static inline u32 pcie_rp_link_speed(u16 link_status){
    return link_status & 0xFu;
}
static inline u32 pcie_rp_link_width(u16 link_status){
    return (link_status >> 4) & 0x3Fu;
}
bool pcie_rp_init(void);
#endif
