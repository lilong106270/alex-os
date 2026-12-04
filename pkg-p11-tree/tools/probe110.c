/* o104 probe: convict the b4 results-file block aliasing (an LTP
 * checkpoint page, magic "LTPM", overwrote block 0 of a long-lived
 * append target). Four variants isolate the mechanism:
 *   V1 single process: R appends + mmap-file churn (msync+munmap)
 *   V2 forked children create+mmap+exit WITHOUT munmap (teardown flush)
 *   V3 like V2 but the child closes the ckpt fd and opens other files
 *      first (fd-number recycling vs the inherited flush table)
 *   V4 no mmap: plain create/write/unlink churn while parent appends
 * R's content is a numbered line stream; final verification replays
 * the exact expected bytes. Any foreign or missing byte = BAD. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>

static int lines_written;
static void r_append(int rfd, int n) {
    char buf[64];
    for (int i = 0; i < n; i++) {
        int len = snprintf(buf, sizeof buf, "RLINE %06d abcdefghij\n", lines_written);
        if (write(rfd, buf, len) != len) { perror("write R"); exit(2); }
        lines_written++;
    }
}
static int r_verify(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    char expect[64], buf[8192];
    int idx = 0, eoff = 0, elen = 0;
    ssize_t n;
    int bad = 0;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (eoff == elen) { elen = snprintf(expect, sizeof expect, "RLINE %06d abcdefghij\n", idx++); eoff = 0; }
            if (buf[i] != expect[eoff]) { bad = 1; break; }
            eoff++;
        }
        if (bad) break;
    }
    close(fd);
    if (idx != lines_written) bad = 1;
    return bad ? 1 : 0;
}
static void ckpt_once(const char *dir, int id, int do_munmap) {
    char path[128];
    snprintf(path, sizeof path, "%s/ckpt%d", dir, id);
    int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
    if (fd < 0) { perror("ckpt open"); exit(2); }
    if (ftruncate(fd, 4096) != 0) { perror("ftruncate"); exit(2); }
    char *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { perror("mmap"); exit(2); }
    memcpy(p, "LTPM", 4);
    memset(p + 16, (id & 0x7f) + 1, 256);
    if (do_munmap) {
        msync(p, 4096, MS_SYNC);
        munmap(p, 4096);
        close(fd);
    }
    /* !do_munmap: leave mapping + fd open; exit path flushes */
    unlink(path);
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    mkdir("/tmp/p110", 0755);

    /* ---- V1: single process churn ---- */
    unlink("/tmp/p110/R1");
    lines_written = 0;
    int r1 = open("/tmp/p110/R1", O_CREAT | O_WRONLY | O_APPEND, 0644);
    for (int i = 0; i < 200; i++) { ckpt_once("/tmp/p110", i, 1); r_append(r1, 3); }
    close(r1);
    printf("P110 V1 %s\n", r_verify("/tmp/p110/R1") ? "BAD" : "OK");

    /* ---- V2: children exit with the mapping live ---- */
    unlink("/tmp/p110/R2");
    lines_written = 0;
    int r2 = open("/tmp/p110/R2", O_CREAT | O_WRONLY | O_APPEND, 0644);
    for (int i = 0; i < 200; i++) {
        r_append(r2, 3);
        pid_t c = fork();
        if (c == 0) { ckpt_once("/tmp/p110", i, 0); _exit(0); }
        int st; waitpid(c, &st, 0);
    }
    close(r2);
    printf("P110 V2 %s\n", r_verify("/tmp/p110/R2") ? "BAD" : "OK");

    /* ---- V3: child recycles fds before exiting ---- */
    unlink("/tmp/p110/R3");
    lines_written = 0;
    int r3 = open("/tmp/p110/R3", O_CREAT | O_WRONLY | O_APPEND, 0644);
    for (int i = 0; i < 200; i++) {
        r_append(r3, 3);
        pid_t c = fork();
        if (c == 0) {
            char path[128];
            snprintf(path, sizeof path, "/tmp/p110/ckpt%d", i);
            int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
            ftruncate(fd, 4096);
            char *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            memcpy(p, "LTPM", 4); memset(p + 16, 0x5a, 256);
            close(fd);                       /* recycle the number */
            int a = open("/tmp/p110/R3", O_RDONLY);      /* likely reuses it */
            int b = open("/etc/passwd", O_RDONLY);
            (void)a; (void)b;
            _exit(0);                        /* teardown flush: which file? */
        }
        int st; waitpid(c, &st, 0);
    }
    close(r3);
    printf("P110 V3 %s\n", r_verify("/tmp/p110/R3") ? "BAD" : "OK");

    /* ---- V4: plain file churn, no mmap ---- */
    unlink("/tmp/p110/R4");
    lines_written = 0;
    int r4 = open("/tmp/p110/R4", O_CREAT | O_WRONLY | O_APPEND, 0644);
    char block[4096]; memset(block, 'Z', sizeof block);
    for (int i = 0; i < 500; i++) {
        r_append(r4, 3);
        char path[128]; snprintf(path, sizeof path, "/tmp/p110/f%d", i);
        int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (fd >= 0) { write(fd, block, sizeof block); close(fd); }
        unlink(path);
    }
    close(r4);
    printf("P110 V4 %s\n", r_verify("/tmp/p110/R4") ? "BAD" : "OK");
    printf("P110 DONE\n");
    return 0;
}
