#ifndef LONGOS_EXFAT_H
#define LONGOS_EXFAT_H
#include "types.h"
#include "block.h"
#include "wal.h"
/* exFAT volume geometry, parsed from the boot sector. All LBA fields
 * are partition-relative, exactly like fat32_info_t. Phase 1 (o56):
 * read-only - mount, directory traversal, u64 file sizes and ranged
 * reads, for both FAT-chained and contiguous (NoFatChain) files. */
typedef struct {
 u32 bytes_per_sector;      /* must be 512 (block layer granularity) */
 u32 sectors_per_cluster;
 u32 fat_lba;                /* first FAT */
 u32 fat_sectors;
 u32 heap_lba;               /* cluster heap (cluster 2) */
 u32 cluster_count;          /* valid clusters: 2 .. cluster_count+1 */
 u32 root_cluster;
 u64 total_sectors;          /* volume length in sectors */
 u8  num_fats;
} exfat_info_t;
/* Listing entry: same shape as fat32_dirent_t but with a u64 size -
 * the entire point of the format. fs.c truncates into fat32_dirent_t
 * for legacy display callers and serves exact sizes via path_info64. */
typedef struct { char name[128]; u64 size; u64 valid_len; u8 attr; u32 first_cluster; bool nofat; } exfat_dirent_t;
bool exfat_mount(block_device_t*, exfat_info_t*);
bool exfat_read_file(block_device_t*, const exfat_info_t*, const char*, void*, u64, u64*);
bool exfat_read_range(block_device_t*, const exfat_info_t*, const char*, u64, void*, u64, u64*);
bool exfat_list(block_device_t*, const exfat_info_t*, u32, exfat_dirent_t*);
bool exfat_list_dir(block_device_t*, const exfat_info_t*, const char*, u32, exfat_dirent_t*);
u32  exfat_file_count(block_device_t*, const exfat_info_t*);
bool exfat_path_info(block_device_t*, const exfat_info_t*, const char*, bool*, u64*);
bool exfat_path_attr(block_device_t*, const exfat_info_t*, const char*, u8*);
/* Phase 2a (o56b): direct writes - bitmap allocation, entry-set
 * creation, FAT chain management. No journaling yet (2b adds the
 * /ALEXWAL log); write order is data -> FAT/bitmap -> directory so a
 * crash loses the newest change rather than corrupting old data. */
bool exfat_create_file(block_device_t*, const exfat_info_t*, const char*, const void*, u64);
bool exfat_write_file(block_device_t*, const exfat_info_t*, const char*, const void*, u64);
bool exfat_write_range(block_device_t*, const exfat_info_t*, const char*, u64, const void*, u64);
bool exfat_mkdir(block_device_t*, const exfat_info_t*, const char*);
bool exfat_unlink(block_device_t*, const exfat_info_t*, const char*);
bool exfat_rename(block_device_t*, const exfat_info_t*, const char*, const char*);
bool exfat_set_attr(block_device_t*, const exfat_info_t*, const char*, u8);
/* Phase 2b (o56c): /ALEXWAL journal. When a wal_t over the ALEXWAL
 * file's sectors is mounted and handed over via exfat_set_wal, all
 * staged writes commit through it; the volume is only writable in
 * that state (fs.c enforces). */
void exfat_set_wal(wal_t*);
wal_t* exfat_get_wal(void);
bool exfat_format(block_device_t*, u32 serial);
bool exfat_locate_alexwal(block_device_t*, const exfat_info_t*, u32*, u64*, bool*);
bool exfat_provision_wal(block_device_t*, const exfat_info_t*, u32*);
#endif
