#ifndef LONGOS_WAL_H
#define LONGOS_WAL_H
#include "block.h"
#define WAL_SECTOR_SIZE 512u
#define WAL_MAX_SECTORS 8u
#define WAL_REGION_SECTORS (WAL_MAX_SECTORS+2u)
typedef struct { block_device_t *dev; u64 start_lba; u32 region_sectors; u64 sequence; bool mounted; } wal_t;
/* Explicitly reserves exactly WAL_REGION_SECTORS sectors at caller-selected LBA. */
bool wal_format(wal_t*, block_device_t*, u64 start_lba, u32 region_sectors);
bool wal_mount(wal_t*, block_device_t*, u64 start_lba, u32 region_sectors);
bool wal_recover(wal_t*);
/* Atomic redo transaction over up to eight whole sectors; targets must be outside WAL region. */
bool wal_commit(wal_t*, const u64 *targets, const void *sector_images, u32 count);
#endif
