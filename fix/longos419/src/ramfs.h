#ifndef LONGOS_RAMFS_H
#define LONGOS_RAMFS_H
#include "types.h"
#define RAMFS_MAX_FILES 32
#define RAMFS_FILE_MAX 16384u   /* per-file cap of the RAM fallback fs (kept small: 32 files x this) */
#define RAMFS_NAME_MAX 48
void ramfs_init(void); u32 ramfs_count(void); const char *ramfs_name(u32); const char *ramfs_data(u32); u64 ramfs_size(u32); bool ramfs_add(const char*, const char*); bool ramfs_write(const char*, const char*); bool ramfs_remove(const char*);
#endif
