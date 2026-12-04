#ifndef LONGOS_FS_H
#define LONGOS_FS_H
#include "types.h"
#include "block.h"
#include "fat32.h"
#define FS_NAME_MAX 32
#define FS_PATH_MAX 128
typedef struct fs_node fs_node_t;
typedef struct { const char *name; bool readonly; u64 total_bytes; u64 free_bytes; } fs_info_t;
void fs_init(void); bool fs_mount_ramfs(void); bool fs_mount_fat32(block_device_t*); bool fs_mount_disk(block_device_t*);
const fs_info_t *fs_info(void); const char *fs_type(void); bool fs_is_mounted(void); bool fs_is_disk(void); bool fs_is_disk_writable(void); bool fs_write_file(const char*,const void*,u64); bool fs_create_file(const char*,const void*,u64); bool fs_mkdir(const char*); bool fs_unlink(const char*); bool fs_rename(const char*,const char*); bool fs_path_info(const char*,bool*,u32*);
u32 fs_file_count(void); bool fs_file_info(u32,fat32_dirent_t*); bool fs_read_file(const char*,void*,u64,u64*);
#endif
