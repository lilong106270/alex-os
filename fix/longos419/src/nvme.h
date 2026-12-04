#ifndef LONGOS_NVME_H
#define LONGOS_NVME_H
#include "device.h"
bool nvme_probe(device_t*);
bool nvme_start(device_t*);
void nvme_stop(device_t*);
extern driver_t nvme_driver;
bool nvme_ready(void);
const char *nvme_status(void);
u32 nvme_irq_count(void);
#endif
