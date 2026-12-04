#ifndef LONGOS_AHCI_H
#define LONGOS_AHCI_H
#include "device.h"
bool ahci_probe(device_t*);
bool ahci_start(device_t*);
void ahci_stop(device_t*);
extern driver_t ahci_driver;
#endif
