#ifndef LONGOS_PCI_H
#define LONGOS_PCI_H
#include "types.h"

#define PCI_CONFIG_ADDR 0xCF8
#define PCI_CONFIG_DATA 0xCFC

typedef struct {
    u8 bus, dev, func;
    u16 vendor, device;
    u8 class_code, subclass, prog_if, revision;
    u8 header_type;
    u64 bars[6];
    u8 bar_is_io[6];
    u8 bar_is_64[6];
} pci_device_t;

void pci_init(void);
u32 pci_read32(u8 bus, u8 dev, u8 func, u8 off);
u16 pci_read16(u8 bus, u8 dev, u8 func, u8 off);
u8 pci_read8(u8 bus, u8 dev, u8 func, u8 off);
void pci_write32(u8 bus, u8 dev, u8 func, u8 off, u32 v);
void pci_write16(u8 bus, u8 dev, u8 func, u8 off, u16 v);
u32 pci_count(void);
u32 pci_overflow(void); /* s98: functions dropped past PCI_MAX_DEVS */
const pci_device_t *pci_device(u32 i);

#endif
