/* Big-file host test (O8): the vfs whole-file staging cap was raised
 * from 16 KiB to 256 KiB (VFS_FILE_MAX). This exercises the REAL stack
 * (vfs -> fs -> fat32 phased WAL writer) on a 4 MiB RAM disk:
 *   - a 200,000-byte file written in 8 KiB appends (each vfs_write
 *     re-stages the whole file and the FAT layer commits it through
 *     its multi-transaction phased path),
 *   - a second 200,000-byte file written in ONE vfs_write call,
 *   - byte-exact readback of both, before and after a remount.
 * 200,000 is deliberately not a multiple of 512 or 8192 (tail cases).
 */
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

#define NSECT 69632   /* FAT32 needs >= 65525 clusters at spc=1 */
static unsigned char disk[NSECT][512];
static bool rd(block_device_t *self, u64 l, u32 n, void *b) {
    (void)self; if (l + n > NSECT || !b) return false;
    memcpy(b, disk[l], (size_t)n * 512); return true;
}
static long wr_count = 0, fail_at = -1;
static bool wr(block_device_t *self, u64 l, u32 n, const void *b) {
    (void)self; if (l + n > NSECT || !b) return false;
    long wi = wr_count++;
    if (fail_at >= 0 && wi == fail_at) return false; /* torn write */
    memcpy(disk[l], b, (size_t)n * 512); return true;
}
static unsigned char snap[NSECT][512];
static bool fl(void *ctx) { (void)ctx; return true; }

#define BIGSZ 200000
static unsigned char pat(unsigned long i) { return (unsigned char)((i * 7u + 13u) ^ (i >> 8)); }

static int verify_file(const char *path) {
    int fd = vfs_open(path, VFS_O_RDONLY, 0);
    if (fd < 0) { printf("open %s FAIL\n", path); return 1; }
    unsigned char buf[8192];
    unsigned long off = 0;
    for (;;) {
        long n = vfs_read(fd, buf, sizeof(buf));
        if (n < 0) { printf("read %s FAIL at %lu\n", path, off); return 1; }
        if (n == 0) break;
        for (long k = 0; k < n; k++)
            if (buf[k] != pat(off + (unsigned long)k)) {
                printf("byte mismatch %s at %lu\n", path, off + (unsigned long)k);
                return 1;
            }
        off += (unsigned long)n;
    }
    vfs_close(fd);
    if (off != BIGSZ) { printf("size %s = %lu, want %d\n", path, off, BIGSZ); return 1; }
    return 0;
}

int main(void) {
    block_device_t d = {1, 512, NSECT, rd, wr, 0, fl};
    memset(disk, 0, sizeof(disk));
    if (!fat32_format(&d, "BIGTEST    ", 1, 0xB16000u)) { puts("FORMAT FAIL"); return 1; }
    wal_t w;
    if (!wal_format(&w, &d, 12, WAL_REGION_SECTORS)) { puts("WAL FORMAT FAIL"); return 1; }
    if (!fs_mount_fat32(&d)) { puts("MOUNT FAIL"); return 1; }
    vfs_init();

    unsigned char chunk[8192];
    /* file 1: chunked appends */
    int fd = vfs_open("/BIG1.BIN", VFS_O_CREAT | VFS_O_RDWR, 0644);
    if (fd < 0) { puts("CREATE1 FAIL"); return 1; }
    unsigned long off = 0;
    while (off < BIGSZ) {
        unsigned long n = BIGSZ - off; if (n > sizeof(chunk)) n = sizeof(chunk);
        for (unsigned long k = 0; k < n; k++) chunk[k] = pat(off + k);
        if (vfs_write(fd, chunk, n) != (long)n) { printf("WRITE1 FAIL at %lu\n", off); return 1; }
        off += n;
    }
    vfs_close(fd);
    /* file 2: one single write call */
    unsigned char *whole = malloc(BIGSZ);
    if (!whole) { puts("OOM"); return 1; }
    for (unsigned long k = 0; k < BIGSZ; k++) whole[k] = pat(k);
    fd = vfs_open("/BIG2.BIN", VFS_O_CREAT | VFS_O_RDWR, 0644);
    if (fd < 0) { puts("CREATE2 FAIL"); return 1; }
    if (vfs_write(fd, whole, BIGSZ) != BIGSZ) { puts("WRITE2 FAIL"); return 1; }
    vfs_close(fd);
    free(whole);

    if (verify_file("/BIG1.BIN")) return 1;
    if (verify_file("/BIG2.BIN")) return 1;

    /* remount and verify again (persistence through the WAL volume) */
    if (!fs_mount_fat32(&d)) { puts("REMOUNT FAIL"); return 1; }
    vfs_init();
    if (verify_file("/BIG1.BIN")) return 1;
    if (verify_file("/BIG2.BIN")) return 1;

    /* ---- O9 ranged writes ------------------------------------------
     * Expected content of BIG1 is tracked in `model`: start from pat(),
     * then apply each mutation to the model as it is applied to disk. */
    static unsigned char model[262144];
    for (unsigned long k = 0; k < BIGSZ; k++) model[k] = pat(k);
    unsigned long msize = BIGSZ;
    int fd2 = vfs_open("/BIG1.BIN", VFS_O_RDWR, 0);
    if (fd2 < 0) { puts("ROPEN FAIL"); return 1; }
    /* interior patch + pos semantics: after writing 10 bytes at 5000
     * the next write must continue at 5010 (not jump to EOF) */
    if (vfs_lseek(fd2, 5000, VFS_SEEK_SET) != 5000) { puts("RSEEK FAIL"); return 1; }
    if (vfs_write(fd2, "0123456789", 10) != 10) { puts("RPATCH FAIL"); return 1; }
    if (vfs_write(fd2, "X", 1) != 1) { puts("RCONT FAIL"); return 1; }
    memcpy(model + 5000, "0123456789X", 11);
    /* append-extend across cluster boundaries */
    if (vfs_lseek(fd2, 0, VFS_SEEK_END) != (long)msize) { puts("REND FAIL"); return 1; }
    {
        unsigned char tail[5000];
        for (unsigned long k = 0; k < sizeof(tail); k++) tail[k] = pat(msize + k);
        if (vfs_write(fd2, tail, sizeof(tail)) != (long)sizeof(tail)) { puts("REXT FAIL"); return 1; }
        memcpy(model + msize, tail, sizeof(tail)); msize += sizeof(tail);
    }
    /* gap write: bytes between EOF and the patch must read as zeros */
    if (vfs_lseek(fd2, 210000, VFS_SEEK_SET) != 210000) { puts("RGAPSEEK FAIL"); return 1; }
    if (vfs_write(fd2, "GAPGAPGAP!", 10) != 10) { puts("RGAP FAIL"); return 1; }
    memset(model + msize, 0, 210000 - msize);
    memcpy(model + 210000, "GAPGAPGAP!", 10); msize = 210010;
    vfs_close(fd2);
    /* full readback against the model (exercises ranged reads too) */
    fd2 = vfs_open("/BIG1.BIN", VFS_O_RDONLY, 0);
    if (fd2 < 0) { puts("RROPEN FAIL"); return 1; }
    {
        unsigned char buf[3000]; unsigned long off = 0; long n;
        while ((n = vfs_read(fd2, buf, sizeof(buf))) > 0) {
            if (off + (unsigned long)n > msize || memcmp(buf, model + off, (size_t)n)) {
                printf("RMODEL mismatch at %lu\n", off); return 1;
            }
            off += (unsigned long)n;
        }
        if (n < 0 || off != msize) { printf("RMODEL size %lu want %lu\n", off, msize); return 1; }
    }
    vfs_close(fd2);

    /* ---- single-transaction patch atomicity -------------------------
     * A 64-byte patch at 1000 spans 2 data sectors and changes
     * nothing else -> one WAL commit. Tear the device write at every
     * index: after recovery the range must be all-old or all-new. */
    memcpy(snap, disk, sizeof(disk));
    for (long cut = 0; cut < 32; cut++) {
        memcpy(disk, snap, sizeof(disk));
        if (!fs_mount_fat32(&d)) { puts("SWEEP MOUNT FAIL"); return 1; }
        vfs_init();
        int sfd = vfs_open("/BIG1.BIN", VFS_O_RDWR, 0);
        if (sfd < 0) { puts("SWEEP OPEN FAIL"); return 1; }
        vfs_lseek(sfd, 1000, VFS_SEEK_SET);
        unsigned char patch[64]; memset(patch, 0x51, sizeof(patch));
        wr_count = 0; fail_at = cut;
        (void)vfs_write(sfd, patch, sizeof(patch));
        vfs_close(sfd);
        fail_at = -1;
        if (!fs_mount_fat32(&d)) { printf("SWEEP REMOUNT FAIL cut=%ld\n", cut); return 1; }
        vfs_init();
        sfd = vfs_open("/BIG1.BIN", VFS_O_RDONLY, 0);
        if (sfd < 0) { puts("SWEEP ROPEN FAIL"); return 1; }
        unsigned char got[64];
        vfs_lseek(sfd, 1000, VFS_SEEK_SET);
        if (vfs_read(sfd, got, sizeof(got)) != (long)sizeof(got)) { puts("SWEEP READ FAIL"); return 1; }
        vfs_close(sfd);
        int all_old = 1, all_new = 1;
        for (int k = 0; k < 64; k++) {
            if (got[k] != model[1000 + k]) all_old = 0;
            if (got[k] != 0x51) all_new = 0;
        }
        if (!all_old && !all_new) { printf("SWEEP TORN cut=%ld\n", cut); return 1; }
    }

    puts("BIGFILE HOST TEST: PASS");
    return 0;
}
