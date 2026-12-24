#ifndef LONGOS_ROCKER_H
#define LONGOS_ROCKER_H
#include "types.h"

/* s146 Rocker OpenFlow switch (PCI, QEMU model).
   BAR0 MMIO register map from the Rocker register
   layout: +0x00 TEST_REG (scratch, write/read),
   +0x04 TEST_IRQ, +0x08 PORT_PHYS_COUNT,
   +0x10 DMA_DESC_ADDR, +0x18 DMA_DESC_SIZE,
   +0x1C DMA_DESC_CREDITS, +0x20 DMA_CMD.
   Clean implementation; claim + test register and
   port count only, no DMA rings yet. */
#define ROCKER_VENDOR 0x1B36u
#define ROCKER_DEVICE 0x0006u
#define ROCKER_CLASS  0x02u
#define ROCKER_REG_TEST       0x00u
#define ROCKER_REG_TEST_IRQ   0x04u
#define ROCKER_REG_PORT_COUNT 0x08u
#define ROCKER_TEST_PATTERN   0xA146C0DEu
#define ROCKER_PORTS_MAX      64u

static inline bool rocker_id_match(u16 vendor, u16 device,
                                   u8 class_code){
    return vendor == ROCKER_VENDOR &&
           device == ROCKER_DEVICE &&
           class_code == ROCKER_CLASS;
}
/* Unknown 1b36 network function (not a virtio NIC):
   worth one diag line to convict the real id. */
static inline bool rocker_diag_candidate(u16 vendor, u16 device,
                                         u8 class_code){
    return vendor == ROCKER_VENDOR &&
           class_code == ROCKER_CLASS &&
           device != 0x1000u && device != 0x1041u &&
           device != ROCKER_DEVICE;
}
static inline bool rocker_ports_ok(u32 ports){
    return ports <= ROCKER_PORTS_MAX;
}
bool rocker_init(void);
#endif
