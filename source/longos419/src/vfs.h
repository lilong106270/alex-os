#ifndef LONGOS_VFS_H
#define LONGOS_VFS_H
#include "types.h"

#define VFS_PATH_MAX 256
#define VFS_NAME_MAX 64
#define VFS_MAX_FD 64
#define VFS_MAX_NODES 128
#define VFS_CACHE_BLOCKS 64
#define VFS_JOURNAL_ENTRIES 64

#define VFS_O_RDONLY 0x0000
#define VFS_O_WRONLY 0x0001
#define VFS_O_RDWR   0x0002
#define VFS_O_CREAT  0x0040
#define VFS_O_TRUNC  0x0200
#define VFS_O_APPEND 0x0400
#define VFS_O_DIRECTORY 0x10000

#define VFS_SEEK_SET 0
#define VFS_SEEK_CUR 1
#define VFS_SEEK_END 2

#define VFS_S_IFREG 0100000u
#define VFS_S_IFDIR 0040000u

typedef struct { const char *name; const char *data; u64 size; } vfs_file_t;
typedef struct { u32 mode; u64 size; u64 ino; bool is_dir; } vfs_stat_t;

typedef struct {
    bool valid, dirty;
    u64 block_no;
    u8 data[512];
    u32 refs;
    u64 age;
} vfs_cache_entry_t;

typedef struct {
    bool valid, committed;
    u32 op;
    u64 txid;
    u64 arg0, arg1;
    u32 checksum;
} vfs_journal_entry_t;

void vfs_init(void);
int vfs_open(const char *path, int flags, u32 mode);
long vfs_read(int fd, void *buf, u64 count);
long vfs_write(int fd, const void *buf, u64 count);
long vfs_lseek(int fd, long off, int whence);
int vfs_close(int fd);
int vfs_stat(const char *path, vfs_stat_t *st);
int vfs_mkdir(const char *path, u32 mode);
int vfs_unlink(const char *path);
int vfs_rename(const char *oldpath, const char *newpath);
int vfs_chdir(const char *path);
const char *vfs_getcwd(void);
int vfs_sync(void);
int vfs_fsync(int fd);

u32 vfs_count(void);
const vfs_file_t *vfs_get(u32 i);
const vfs_file_t *vfs_find(const char *name);
const vfs_cache_entry_t *vfs_cache(void);
u32 vfs_cache_count(void);
u32 vfs_journal_count(void);
const char *vfs_last_error(void);

#endif
