#ifndef LONGOS_EXT2_H
#define LONGOS_EXT2_H
#include "types.h"
#include "block.h"
#include "fat32.h"   /* fat32_dirent_t: the shared listing shape fs.c serves */
/* ext2 volume geometry, parsed from the superblock (partition-relative
 * LBAs like the other drivers). P2 step 1 (o78): READ-ONLY - mount,
 * path walk, directory listing, ranged reads of regular files via
 * direct + single/double indirect blocks. No symlink following yet
 * (the P2 rootfs images are built with dereferenced files); write
 * support lands in o79. */
typedef struct {
 u32 block_size;          /* 1024 << s_log_block_size (<= 4096) */
 u32 blocks_count;
 u32 inodes_count;
 u32 blocks_per_group;
 u32 inodes_per_group;
 u32 inode_size;          /* 128 (rev 0) or s_inode_size (rev >= 1) */
 u32 groups;
 u32 gd_first_block;      /* block holding the group descriptor table */
 u32 first_ino;           /* s_first_ino (rev >= 1), else 11 */
 u32 incompat;            /* s_feature_incompat; bit 0x2 = dir filetype */
} ext2_info_t;
bool ext2_mount(block_device_t*, ext2_info_t*);
bool ext2_read_file(block_device_t*, const ext2_info_t*, const char*, void*, u64, u64*);
bool ext2_read_range(block_device_t*, const ext2_info_t*, const char*, u64, void*, u64, u64*);
bool ext2_list(block_device_t*, const ext2_info_t*, u32, fat32_dirent_t*);
bool ext2_list_dir(block_device_t*, const ext2_info_t*, const char*, u32, fat32_dirent_t*);
bool ext2_list_scan(block_device_t*, const ext2_info_t*, const char*, u32, void*, bool (*)(void*, const fat32_dirent_t*, u32));   /* o96: single-pass scan, emit per entry from skip; true = reached EOF */
u32  ext2_file_count(block_device_t*, const ext2_info_t*);
bool ext2_path_info(block_device_t*, const ext2_info_t*, const char*, bool*, u64*);
bool ext2_path_attr(block_device_t*, const ext2_info_t*, const char*, u8*);
/* P2 step 2 (o79): write path - allocation, create, write, mkdir,
 * unlink, truncate. Guest writes are verified host-side with e2fsck. */
bool ext2_write_file(block_device_t*, const ext2_info_t*, const char*, const void*, u64);
bool ext2_write_range(block_device_t*, const ext2_info_t*, const char*, u64, const void*, u64);
bool ext2_create_file(block_device_t*, const ext2_info_t*, const char*, const void*, u64);
bool ext2_create_sock(block_device_t*, const ext2_info_t*, const char*);
bool ext2_create_fifo(block_device_t*, const ext2_info_t*, const char*, u32);
bool ext2_mkdir(block_device_t*, const ext2_info_t*, const char*);
bool ext2_unlink(block_device_t*, const ext2_info_t*, const char*);
bool ext2_truncate_file(block_device_t*, const ext2_info_t*, const char*, u64);
/* P2 step 3 (o80): semantics - stat detail, symlinks, hard links,
 * rename (preserves the inode), chmod, utimens. utimens uses
 * (u64)-1 as the UTIME_OMIT sentinel per timestamp. */
bool ext2_path_stat(block_device_t*, const ext2_info_t*, const char*, bool, u64*, u32*, u64*, u32*, bool*, u64*, u64*, u64*, u32*, u32*, int*);
bool ext2_readlink(block_device_t*, const ext2_info_t*, const char*, char*, u32, u32*);
bool ext2_readlink_e(block_device_t*, const ext2_info_t*, const char*, char*, u32, u32*, int*);
bool ext2_symlink(block_device_t*, const ext2_info_t*, const char*, const char*);
bool ext2_link(block_device_t*, const ext2_info_t*, const char*, const char*);
bool ext2_rename(block_device_t*, const ext2_info_t*, const char*, const char*);
bool ext2_chmod(block_device_t*, const ext2_info_t*, const char*, u32);
bool ext2_chown(block_device_t*, const ext2_info_t*, const char*, bool, u32, u32);
bool ext2_utimens(block_device_t*, const ext2_info_t*, const char*, bool, u64, u64);
/* o81: minimal ext2 formatter for installer data volumes. */
bool ext2_format(block_device_t*, u32);
/* P7/o119: mount-time consistency pass (see ext2.c). */
typedef struct { u32 ref_fixed, leaks_freed, dbl_ref, orphans_freed, orphans_held, ino_fixed, gd_fixed, drift_inodes, inodes_scanned; } ext2_fsck_t;
bool ext2_fsck_lite(block_device_t*, const ext2_info_t*, bool, ext2_fsck_t*);
#endif
