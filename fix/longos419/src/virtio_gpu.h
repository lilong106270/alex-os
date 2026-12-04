#ifndef VIRTIO_GPU_H
#define VIRTIO_GPU_H
#include "types.h"
/* O36: virtio-gpu (1AF4:1050) over the MODERN virtio PCI transport
   (capability-based MMIO; the legacy I/O transport in virtio.c does
   not exist on this device). 2D path only: one scanout backed by a
   guest framebuffer that console_init() is repointed to, presented
   with TRANSFER_TO_HOST_2D + RESOURCE_FLUSH on virtio_gpu_flush()
   (called from the desktop tick). Absent device: everything no-ops
   and the GOP path is untouched. */
bool virtio_gpu_init(void);
bool virtio_gpu_present(void);
bool virtio_gpu_virgl(void); /* VIRTIO_GPU_F_VIRGL was negotiated */
bool virtio_gpu_virgl_probe(void); /* o159 */
void virtio_gpu_flush(void);
u32 virtio_gpu_irq_count(void);
#endif
