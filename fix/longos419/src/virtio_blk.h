#ifndef LONGOS_VIRTIO_BLK_H
#define LONGOS_VIRTIO_BLK_H
#include "types.h"
#include "device.h"
/* s124 virtio-blk multiqueue pure helpers: VIRTIO_BLK_F_MQ is
 * feature bit 12; num_queues sits at device-config offset 34
 * (capacity 8 + size_max 4 + seg_max 4 + geometry 4 + blk_size 4
 * + physical_block_exp 1 + alignment_offset 1 + min_io_size 2
 * + opt_io_size 4 + writeback 1 + unused 1). */
#define VBLK_F_MQ (1u << 12)
#define VBLK_CFG_NUM_QUEUES 34u
static inline u32 vblk_pick_queue(u32 seq, u32 nqueues){
    return nqueues ? seq % nqueues : 0;
}
bool virtio_blk_probe(device_t*);
bool virtio_blk_start(device_t*);
void virtio_blk_stop(device_t*);
extern driver_t virtio_blk_driver;
#endif
