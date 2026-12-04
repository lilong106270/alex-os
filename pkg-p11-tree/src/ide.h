#ifndef LONGOS_IDE_H
#define LONGOS_IDE_H
#include "device.h"
bool ide_probe(device_t*);
bool ide_start(device_t*);
void ide_stop(device_t*);
extern driver_t ide_driver;
#endif
