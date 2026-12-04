#ifndef LONGOS_PCI_MMIO_H
#define LONGOS_PCI_MMIO_H
#include "types.h"
#include "pci.h"
bool pci_bar_get(const pci_device_t*,u8,u64*,u64*,bool*);
#endif
