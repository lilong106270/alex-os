#ifndef LONGOS_SDHCI_H
#define LONGOS_SDHCI_H
#include "device.h"

/* SDHCI (PCI class 08/05) storage driver, o142: SD card init with an
 * MMC (CMD1) fallback for eMMC, PIO data path, block layer. */
extern driver_t sdhci_driver;
bool sdhci_probe(device_t *d);
bool sdhci_start(device_t *d);
void sdhci_stop(device_t *d);

#endif
