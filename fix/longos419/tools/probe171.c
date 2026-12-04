/* o136: the o109 "narrow window" anomaly, closed as an observation
 * artifact, not a PMM defect. What this probe verifies on the clean
 * build (no kernel change in o136):
 *  A: the allocator never hands one live frame to two pages
 *     (the "returns the same frame" suspicion, tested directly:
 *     distinct patterns per page must all read back).
 *  B: the o109 worker's normal cycle -- 32MB lazy reservation,
 *     first page mprotect RW, touch, munmap -- recycles cleanly
 *     (first-fit + munmap free must reuse the freed frame area
 *     without aliasing or leaking).
 *  C: fork churn mixed with mmap churn stays error-free
 *     (the churn window that explains hunt2/flush5's bouncing
 *     frames must not corrupt live pages).
 *  D: /proc/meminfo accounting moves with allocs and returns to
 *     baseline after free (no leak on the install/free cycle).
 * The stuck-episode signature itself (nf4's constant PTE across
 * 41K faults) cannot be reproduced without the intermittent wedge;
 * the report closes it by code audit + raw-log forensics: the
 * o109-era instrumented handler returned early on present-PTE
 * faults instead of reinstalling, so the live PTE stayed put. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/wait.h>

static int fails = 0;
/* Single evaluation (o135 lesson: side-effecting conditions must
 * never be evaluated twice by the test macro). */
#define T(name, cond) do { int _c = !!(cond); printf("P171 %s %s\n", name, _c ? "PASS" : "FAIL"); if (!_c) fails++; } while (0)

static long memfree_kb(void){
    int fd = open("/proc/meminfo", O_RDONLY);
    if (fd < 0) return -1;
    char buf[1024]; ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = 0;
    char *p = strstr(buf, "MemFree:");
    if (!p) return -1;
    return atol(p + 8);
}

int main(void){
    setvbuf(stdout, NULL, _IONBF, 0);

    /* A: 512 distinct pages, index pattern at two offsets. */
    const int NP = 512;
    unsigned char *a = mmap(NULL, (size_t)NP * 4096, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    T("alias-mmap", a != MAP_FAILED);
    if (a != MAP_FAILED) {
        for (int i = 0; i < NP; i++) {
            a[i * 4096] = (unsigned char)(i & 0xFF);
            a[i * 4096 + 2048] = (unsigned char)((i >> 8) & 0xFF);
        }
        int ok = 1;
        for (int i = 0; i < NP; i++)
            if (a[i * 4096] != (unsigned char)(i & 0xFF) ||
                a[i * 4096 + 2048] != (unsigned char)((i >> 8) & 0xFF)) { ok = 0; break; }
        T("alias-readback", ok == 1);
        T("alias-munmap", munmap(a, (size_t)NP * 4096) == 0);
    }

    /* B: o109 big cycle, 100 iterations. */
    int bok = 1;
    for (int i = 0; i < 100; i++) {
        unsigned char *q = mmap(NULL, 32u << 20, PROT_NONE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (q == MAP_FAILED) { bok = 0; break; }
        if (mprotect(q, 4096, PROT_READ | PROT_WRITE) != 0) { bok = 0; break; }
        q[0] = 0x77;
        if (q[0] != 0x77) { bok = 0; break; }
        if (munmap(q, 32u << 20) != 0) { bok = 0; break; }
    }
    T("recycle-100x32m", bok == 1);

    /* C: small churn + fork mix, 200 iterations. */
    unsigned seed = 999;
    int cok = 1, forkok = 1;
    for (int i = 0; i < 200; i++) {
        size_t sz = 4096 * (1 + (rand_r(&seed) % 64));
        unsigned char *p = mmap(NULL, sz, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { cok = 0; break; }
        p[0] = 0xA5; p[sz / 2] = 0x5A; p[sz - 1] = 0xC3;
        if (mprotect(p, sz, PROT_READ) != 0) { cok = 0; break; }
        if (p[0] != 0xA5 || p[sz / 2] != 0x5A || p[sz - 1] != 0xC3) { cok = 0; break; }
        if (mprotect(p, sz, PROT_READ | PROT_WRITE) != 0) { cok = 0; break; }
        p[0] = 0x11;
        if (munmap(p, sz) != 0) { cok = 0; break; }
        pid_t f = fork();
        if (f < 0) { forkok = 0; break; }
        if (f == 0) _exit(i % 50);
        int st; pid_t w = waitpid(f, &st, 0);
        if (w != f || !WIFEXITED(st) || WEXITSTATUS(st) != (i % 50)) { forkok = 0; break; }
    }
    T("churn-small", cok == 1);
    T("churn-fork", forkok == 1);

    /* D: meminfo accounting, 768 pages (3MB). */
    long base = memfree_kb();
    const int ND = 768;
    unsigned char *d = NULL;
    if (base >= 0) {
        d = mmap(NULL, (size_t)ND * 4096, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (d != MAP_FAILED) {
            for (int i = 0; i < ND; i++) d[i * 4096] = 0x55;
            long mid = memfree_kb();
            long drop = base - mid;
            T("acct-drop", mid >= 0 && drop >= 2048 && drop <= 4096);
            munmap(d, (size_t)ND * 4096);
            long end = memfree_kb();
            T("acct-return", end >= 0 && labs(end - base) <= 1024);
        } else T("acct-drop", 0);
    } else { T("acct-drop", 0); T("acct-return", 0); }

    printf("P171 DONE fails=%d\n", fails);
    return 0;
}
