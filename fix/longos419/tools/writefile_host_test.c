/* Large-file whole-write host test: fat32_write_file above the
 * single-transaction footprint (phases A-D with batched linking).
 * The crash harness only writes <=600-byte files and the bigfile
 * test writes through the vfs range path, so this phased path had
 * no host coverage before O9. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#define LONGOS_TYPES_TEST
#include "../src/types.h"
#include "../src/block.h"
#include "../src/wal.h"
#include "../src/fat32.h"
#include "../src/fs.h"
#include "../src/vfs.h"

#define NSECT 69632
static unsigned char disk[NSECT][512];
static bool rd(block_device_t *s, u64 l, u32 n, void *b) { (void)s; if (l + n > NSECT) return false; memcpy(b, disk[l], (size_t)n * 512); return true; }
static bool wr(block_device_t *s, u64 l, u32 n, const void *b) { (void)s; if (l + n > NSECT) return false; memcpy(disk[l], b, (size_t)n * 512); return true; }
static bool fl(void *c) { (void)c; return true; }

int main(void) {
    block_device_t d = {1, 512, NSECT, rd, wr, 0, fl};
    memset(disk, 0, sizeof(disk));
    if (!fat32_format(&d, "REPRO      ", 1, 0xEEu)) { puts("FORMAT FAIL"); return 1; }
    wal_t w;
    if (!wal_format(&w, &d, 12, WAL_REGION_SECTORS)) { puts("WAL FAIL"); return 1; }
    if (!fs_mount_fat32(&d)) { puts("MOUNT FAIL"); return 1; }
    vfs_init();
    int fd = vfs_open("/BIG.EFI", VFS_O_CREAT | VFS_O_RDWR, 0644);
    if (fd < 0) { puts("CREATE FAIL"); return 1; }
    vfs_close(fd);
    const int SZ = 325120;
    unsigned char *p = malloc(SZ), *q = malloc(SZ);
    for (int k = 0; k < SZ; k++) p[k] = (unsigned char)((k * 31 + 7) ^ (k >> 6));
    if (!fs_write_file("/BIG.EFI", p, SZ)) { puts("WRITE_FILE FAIL"); return 1; }
    u64 n = 0;
    if (!fs_read_file("/BIG.EFI", q, SZ, &n)) { printf("READ_FILE FAIL n=%llu\n", (unsigned long long)n); return 1; }
    if (n != (u64)SZ || memcmp(p, q, SZ)) {
        int bad = -1; for (int k = 0; k < SZ; k++) if (p[k] != q[k]) { bad = k; break; }
        printf("MISMATCH n=%llu first_bad=%d (cluster %d, sector %d)\n", (unsigned long long)n, bad, bad / 512, bad / 512);
        return 1;
    }
    puts("WRITEFILE HOST TEST: PASS (325,120-byte fat32_write_file, phased path, byte-exact)");
    return 0;
}
