#ifndef LONGOS_PCI_TESTDEV_H
#define LONGOS_PCI_TESTDEV_H
#include "types.h"

/* s150 QEMU pci-testdev (1b36:0005): each BAR
   starts with a test header -- +0x00 test
   (write-only byte, starts a test), +0x01 width
   (1/2/4), +0x04 offset u32, +0x08 data byte,
   +0x0C count u32, +0x10 name. Guest writes a
   test number, reads width/offset/data, writes
   data at offset; device marks data 0xFA on
   match, 0xCE on mismatch, count increments.
   (Pre-registered plain test-register round
   trip was falsified by rig diag1: back=0.) */
#define PCI_TESTDEV_VENDOR 0x1B36u
#define PCI_TESTDEV_DEVICE 0x0005u
#define PCI_TESTDEV_HDR_TEST   0x00u
#define PCI_TESTDEV_HDR_WIDTH  0x01u
#define PCI_TESTDEV_HDR_OFFSET 0x04u
#define PCI_TESTDEV_HDR_DATA   0x08u
#define PCI_TESTDEV_HDR_COUNT  0x0Cu
#define PCI_TESTDEV_HDR_NAME   0x10u
#define PCI_TESTDEV_DATAMATCH  0xFAu
#define PCI_TESTDEV_NOMATCH    0xCEu

static inline bool pci_testdev_id_match(u16 vendor, u16 device){
    return vendor == PCI_TESTDEV_VENDOR &&
           device == PCI_TESTDEV_DEVICE;
}
static inline bool pci_testdev_width_ok(u8 w){
    return w == 1u || w == 2u || w == 4u;
}
static inline bool pci_testdev_offset_ok(u32 off){
    return off >= 0x20u && off < 0x1000u;
}
bool pci_testdev_init(void);
#endif
