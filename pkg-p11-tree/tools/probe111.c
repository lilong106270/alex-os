/* o104 probe 2: convict the stale-vfd MAP_SHARED flush.
 * V5: mmap a file, CLOSE its fd (mapping stays), let an append
 *     target recycle the freed vfd number, then munmap -> the
 *     teardown/msync flush writes through the bare stored vfd.
 *     If R's head comes back as the checkpoint page, convicted.
 * V6: control - the fd is kept open until after munmap; R must
 *     stay byte-exact. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>

static int lines_written;
static void r_append(const char *path, int n) {
    int fd = open(path, O_WRONLY | O_APPEND);   /* fresh open like bash >> */
    if (fd < 0) { perror("open R"); exit(2); }
    char buf[64];
    for (int i = 0; i < n; i++) {
        int len = snprintf(buf, sizeof buf, "RLINE %06d abcdefghij\n", lines_written++);
        if (write(fd, buf, len) != len) { perror("write R"); exit(2); }
    }
    close(fd);
}
static int r_verify(const char *path, char *head4) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    char buf[8192], expect[64];
    int idx = 0, eoff = 0, elen = 0, bad = 0;
    ssize_t n; long total = 0;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        if (total == 0 && n >= 4) memcpy(head4, buf, 4);
        total += n;
        for (ssize_t i = 0; i < n && !bad; i++) {
            if (eoff == elen) { elen = snprintf(expect, sizeof expect, "RLINE %06d abcdefghij\n", idx++); eoff = 0; }
            if (buf[i] != expect[eoff]) bad = 1;
            eoff++;
        }
        if (bad) break;
    }
    close(fd);
    if (idx != lines_written) bad = 1;
    return bad;
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    mkdir("/tmp/p111", 0755);
    char *maps[64];

    /* ---- V5: close-after-mmap ---- */
    unlink("/tmp/p111/R5");
    int cfd = open("/tmp/p111/R5", O_CREAT | O_WRONLY, 0644); close(cfd);
    lines_written = 0;
    r_append("/tmp/p111/R5", 200);              /* R has 200 lines (~5KB) */
    for (int i = 0; i < 32; i++) {
        char path[128]; snprintf(path, sizeof path, "/tmp/p111/ck%d", i);
        int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
        ftruncate(fd, 4096);
        char *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED) { perror("mmap"); exit(2); }
        memcpy(p, "LTPM", 4); memset(p + 16, 0x41 + i, 128);
        maps[i] = p;
        close(fd);                              /* <-- the fatal close */
        unlink(path);
    }
    int hold = open("/tmp/p111/R5", O_WRONLY | O_APPEND);  /* recycle the number */
    if (hold < 0) { perror("hold"); exit(2); }
    for (int i = 0; i < 32; i++) munmap(maps[i], 4096);    /* flushes fire here */
    close(hold);
    char head[5] = {0};
    int bad5 = r_verify("/tmp/p111/R5", head);
    printf("P111 V5 %s head=%c%c%c%c\n", bad5 ? "BAD" : "OK", head[0], head[1], head[2], head[3]);

    /* ---- V6: control, fd kept open ---- */
    unlink("/tmp/p111/R6");
    cfd = open("/tmp/p111/R6", O_CREAT | O_WRONLY, 0644); close(cfd);
    lines_written = 0;
    r_append("/tmp/p111/R6", 200);
    int keep[32];
    for (int i = 0; i < 32; i++) {
        char path[128]; snprintf(path, sizeof path, "/tmp/p111/c6_%d", i);
        int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
        ftruncate(fd, 4096);
        char *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED) { perror("mmap6"); exit(2); }
        memcpy(p, "LTPM", 4); memset(p + 16, 0x61 + i, 128);
        maps[i] = p; keep[i] = fd;
        unlink(path);
    }
    for (int i = 0; i < 32; i++) { munmap(maps[i], 4096); close(keep[i]); }
    char head6[5] = {0};
    int bad6 = r_verify("/tmp/p111/R6", head6);
    printf("P111 V6 %s\n", bad6 ? "BAD" : "OK");
    printf("P111 DONE\n");
    return 0;
}
