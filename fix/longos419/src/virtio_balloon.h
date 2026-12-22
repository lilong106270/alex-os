#ifndef LONGOS_VIRTIO_BALLOON_H
#define LONGOS_VIRTIO_BALLOON_H
#include "types.h"

/* s125 virtio-balloon (virtio 1.x 5.5). Config: num_pages le32 @0,
   actual le32 @4. Queues: 0 inflate, 1 deflate, 2 stats (when
   F_STATS_VQ negotiated). Inflate/deflate buffers are arrays of
   le32 page frame numbers (4 KiB pages). */
#define VBALLOON_F_STATS_VQ (1u << 1)
#define VBALLOON_PAGES      16

static inline u32 vballoon_pfn(u64 phys){ return (u32)(phys >> 12); }
/* Stats tags (virtio spec 5.5.5): 0 swap-in, 1 swap-out,
   2 major faults, 3 minor faults, 4 free memory, 5 total memory,
   6 available memory, 7 disk caches, 8 hugetlb alloc, 9 hugetlb fail. */
static inline bool vballoon_stat_tag_valid(u16 tag){ return tag <= 9; }
bool virtio_balloon_init(void);
#endif
