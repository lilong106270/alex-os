#ifndef LONGOS_MSI_H
#define LONGOS_MSI_H
#include "types.h"
#include "pci.h"
int pci_msi_enable(pci_device_t *d,u8 vector,u8 dest);
int pci_msix_enable(pci_device_t *d,u8 vector,u8 dest);
#endif
