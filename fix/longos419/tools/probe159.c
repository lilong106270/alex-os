/* probe159 (o128): hardware truth about a fresh PROT_NONE page -
 * can the process itself read/write it? Does the kernel's fcntl
 * copy-in see it? SIGSEGV handler + sigsetjmp to survive faults. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>

static sigjmp_buf jb;
static void segv(int sig, siginfo_t *si, void *uc) {
    (void)sig; (void)si; (void)uc;
    siglongjmp(jb, 1);
}

int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = segv; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);

    volatile unsigned char *pg = mmap(NULL, 4096, PROT_NONE,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    printf("pg=%p\n", (void *)pg); fflush(stdout);
    if (pg == MAP_FAILED) { printf("P159 MMAP-FAIL\n"); return 1; }

    if (sigsetjmp(jb, 1) == 0) {
        unsigned char v = pg[0];
        printf("user READ ok: %u\n", v); fflush(stdout);
    } else printf("user READ faulted (SIGSEGV)\n"); fflush(stdout);

    if (sigsetjmp(jb, 1) == 0) {
        pg[0] = 7;
        printf("user WRITE ok\n"); fflush(stdout);
    } else printf("user WRITE faulted (SIGSEGV)\n"); fflush(stdout);

    int tfd = open("p159file", O_RDWR | O_CREAT, 0644);
    errno = 0;
    long rc = fcntl(tfd, F_SETLK, (struct flock *)pg);
    printf("fcntl SETLK badptr -> %ld (errno=%d)\n", rc, errno); fflush(stdout);

    printf("P159 DONE\n");
    return 0;
}
