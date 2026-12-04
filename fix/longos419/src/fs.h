#ifndef LONGOS_FS_H
#define LONGOS_FS_H
#include "types.h"
#include "block.h"
#include "fat32.h"
#include "exfat.h"
#include "ext2.h"
#define FS_NAME_MAX 32
#define FS_PATH_MAX 128
typedef struct fs_node fs_node_t;
typedef struct { const char *name; bool readonly; u64 total_bytes; u64 free_bytes; } fs_info_t;
void fs_init(void); bool fs_mount_ramfs(void); bool fs_mount_fat32(block_device_t*); bool fs_mount_disk(block_device_t*);
const fs_info_t *fs_info(void); const char *fs_type(void); bool fs_is_mounted(void);
u32 fs_mounted_disk_id(void); bool fs_is_disk(void); bool fs_is_disk_writable(void); bool fs_write_file(const char*,const void*,u64); bool fs_write_range(const char*,u64,const void*,u64); bool fs_read_range(const char*,u64,void*,u64,u64*); bool fs_recover(void); bool fs_exfat_provision_wal(void); bool fs_create_file(const char*,const void*,u64); bool fs_mkdir(const char*); bool fs_unlink(const char*); bool fs_rename(const char*,const char*); bool fs_path_info(const char*,bool*,u32*);
u32 fs_file_count(void); bool fs_file_info(u32,fat32_dirent_t*); bool fs_list(const char*,u32,fat32_dirent_t*); bool fs_list_scan(const char*,u32,void*,bool (*)(void*,const fat32_dirent_t*,u32)); bool fs_read_file(const char*,void*,u64,u64*);
bool fs_path_attr(const char*,u8*); bool fs_set_attr(const char*,u8);
/* P1 inotify: event routing implemented in the lx layer (process.c); the
 * fs/vfs layers report path-level events here. ev uses inotify masks. */
void lx_notify_file(u32 ev, const char* path);
void lx_notify_dir_ev(u32 ev, const char* fullpath, u32 cookie);
void lx_notify_delete_self(const char* path);
void lx_notify_rename(const char* oldp, const char* newp);
bool fs_path_info64(const char*,bool*,u64*); bool fs_is_exfat(void); bool fs_is_ext2(void);
u64 fs_part_sectors(void);   /* o122: partition size in 512-byte sectors (for /sys/class/block) */
bool fs_path_stat(const char*,bool,u64*,u32*,u64*,u32*,bool*,u64*,u64*,u64*,u32*,u32*,int*); bool fs_readlink(const char*,char*,u32,u32*); bool fs_readlink_e(const char*,char*,u32,u32*,int*); bool fs_symlink(const char*,const char*); bool fs_create_sock(const char*); bool fs_create_fifo(const char*, u32); bool fs_link(const char*,const char*); bool fs_chmod_mode(const char*,u32); bool fs_utimens(const char*,bool,u64,u64); bool fs_chown_owner(const char*,bool,u32,u32); bool fs_truncate_file(const char*,u64);
#endif
