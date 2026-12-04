#ifndef LONGOS_FAT32_H
#define LONGOS_FAT32_H
#include "types.h"
#include "block.h"
#include "wal.h"
#define FAT32_MAX_FILES 128
typedef struct {u16 bytes_per_sector;u8 sectors_per_cluster;u16 reserved;u16 fsinfo_sector;u16 backup_boot_sector;u8 fats;u32 sectors_per_fat;u32 root_cluster;u32 total_sectors;u32 fat_lba;u32 data_lba;u32 root_dir_cluster_count;} fat32_info_t;
typedef struct {char name[64];u32 size;u8 attr;} fat32_dirent_t;
bool fat32_read_sector(block_device_t*,u64,void*); bool fat32_mount(block_device_t*,fat32_info_t*); bool fat32_read_file(block_device_t*,const fat32_info_t*,const char*,void*,u64,u64*);
bool fat32_list(block_device_t*,const fat32_info_t*,u32,fat32_dirent_t*); u32 fat32_file_count(block_device_t*,const fat32_info_t*);
void fat32_set_wal(wal_t*);
bool fat32_write_file(block_device_t*,const fat32_info_t*,const char*,const void*,u64);
/* Atomically creates an 8.3 short-name regular file and its initial contents. */
bool fat32_create_file(block_device_t*,const fat32_info_t*,const char*,const void*,u64);
/* WAL-atomic directory creation and deletion (empty directories only). */
bool fat32_mkdir(block_device_t*,const fat32_info_t*,const char*);
bool fat32_unlink(block_device_t*,const fat32_info_t*,const char*);
bool fat32_rename(block_device_t*,const fat32_info_t*,const char*,const char*);
bool fat32_path_info(block_device_t*,const fat32_info_t*,const char*,bool*,u32*);
#endif
