#ifndef VIRTIO_RNG_H
#define VIRTIO_RNG_H
#include "types.h"
/* Legacy virtio entropy device (1AF4:1005) — O36. Polled like the
   other virtio drivers. virtio_rng_init() runs once after the PCI
   scan; rng.c prefers it over RDRAND and the xorshift fallback. */
bool virtio_rng_init(void);
bool virtio_rng_present(void);
/* Fill out[0..n) with device entropy; bytes filled (0 = absent/stall). */
int virtio_rng_read(u8 *out, u32 n);
#endif
