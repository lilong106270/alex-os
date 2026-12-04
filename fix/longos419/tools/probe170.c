/* o135: munmap of a marker-encoded PROT_NONE page must reclaim the
 * frame at munmap time (not at process exit) and clear the PTE.
 * Black-box proof: a second munmap of the same range must return
 * ENOMEM -- with the old code the stale marker PTE counted as
 * coverage and the second munmap wrongly succeeded. memfd-SHARED
 * pages must NOT free the slot frame (re-mmap shows the pattern). */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>

static int fails = 0;
/* Single evaluation: the naive (cond)?PASS:FAIL + if(!(cond)) form
 * runs side-effecting conditions (munmap) twice. */
#define T(name, cond) do { int _c = !!(cond); printf("P170 %s %s\n", name, _c ? "PASS" : "FAIL"); if (!_c) fails++; } while (0)

int main(void){
    /* 1. Double munmap of an anon marker range -> ENOMEM. */
    void *p = mmap(NULL, 8192, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    T("dbl-mmap", p != MAP_FAILED);
    T("dbl-munmap1", munmap(p, 8192) == 0);
    errno = 0;
    int r = munmap(p, 8192);
    T("dbl-munmap2-enomem", r == -1 && errno == ENOMEM);

    /* 2. Partial unmap: remaining marker page still restores. */
    void *q = mmap(NULL, 8192, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    T("part-mmap", q != MAP_FAILED);
    T("part-munmap1", munmap(q, 4096) == 0);
    errno = 0; r = munmap(q, 4096);
    T("part-remap-enomem", r == -1 && errno == ENOMEM);
    T("part-mprotect", mprotect((char*)q + 4096, 4096, PROT_READ) == 0);
    T("part-content", ((volatile unsigned char*)q)[4096] == 0);
    T("part-munmap2", munmap((char*)q + 4096, 4096) == 0);

    /* 3. Churn: VA/VMA recycling under marker churn. */
    int cok = 1;
    for (int i = 0; i < 300; i++) {
        void *c = mmap(NULL, 64 * 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (c == MAP_FAILED) { cok = 0; break; }
        if (munmap(c, 64 * 4096) != 0) { cok = 0; break; }
    }
    T("churn-300x64", cok == 1);
    void *big = mmap(NULL, 64 * 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (big != MAP_FAILED) {
        volatile unsigned char *b = big;
        volatile unsigned char sink = 0;
        for (int i = 0; i < 64 * 4096; i += 4096) sink += b[i];
        T("churn-big-touch", munmap(big, 64 * 4096) == 0 && sink == 0);
    } else T("churn-big-touch", 0);

    /* 4. File-backed marker: double munmap ENOMEM, file content intact. */
    int fd = open("/p170f", O_RDWR | O_CREAT | O_TRUNC, 0644);
    unsigned char fbuf[4096]; memset(fbuf, 0xF1, sizeof fbuf);
    write(fd, fbuf, sizeof fbuf);
    void *fp = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE, fd, 0);
    T("file-mmap", fp != MAP_FAILED);
    T("file-munmap1", munmap(fp, 4096) == 0);
    errno = 0; r = munmap(fp, 4096);
    T("file-munmap2-enomem", r == -1 && errno == ENOMEM);
    void *fr = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
    T("file-remap-content", fr != MAP_FAILED && ((unsigned char*)fr)[0] == 0xF1);

    /* 5. memfd-SHARED marker: slot frame must survive munmap. */
    int mfd = syscall(319, "p170m", 0);
    syscall(77, mfd, 4096);
    unsigned char mbuf[4096]; memset(mbuf, 0xE1, sizeof mbuf);
    write(mfd, mbuf, sizeof mbuf);
    void *mp = mmap(NULL, 4096, PROT_NONE, MAP_SHARED, mfd, 0);
    T("mfd-mmap", mp != MAP_FAILED);
    T("mfd-munmap", munmap(mp, 4096) == 0);
    void *mr = mmap(NULL, 4096, PROT_READ, MAP_SHARED, mfd, 0);
    T("mfd-remap-content", mr != MAP_FAILED && ((unsigned char*)mr)[0] == 0xE1);

    /* 6. Live marker restore control (must be untouched by this fix). */
    void *lp = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    T("live-mmap", lp != MAP_FAILED);
    T("live-restore", mprotect(lp, 4096, PROT_READ) == 0 && ((volatile unsigned char*)lp)[0] == 0);

    printf("P170 DONE fails=%d\n", fails);
    fflush(stdout);
    return 0;
}
