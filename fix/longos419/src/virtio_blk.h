#ifndef LONGOS_VIRTIO_BLK_H
#define LONGOS_VIRTIO_BLK_H
#include "device.h"
bool virtio_blk_probe(device_t*);
bool virtio_blk_start(device_t*);
void virtio_blk_stop(device_t*);
extern driver_t virtio_blk_driver;
#endif
