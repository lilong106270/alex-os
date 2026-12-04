/* o132: rt_* sigsetsize validation (must be 8) for rt_sigaction (13),
 * rt_sigprocmask (14), rt_sigsuspend (130). Neighbor guards: rt_sigpending
 * (127) and rt_sigtimedwait (128) were already correct and must stay so. */
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>
#include <sys/syscall.h>

static int fails = 0;
#define T(name, cond) do { printf("P167 %s %s\n", name, (cond) ? "PASS" : "FAIL"); if (!(cond)) fails++; } while (0)
#define EF(name, call, want) do { errno = 0; long _r = (call); T(name, _r == -1 && errno == (want)); } while (0)
#define OK(name, call) do { long _r = (call); T(name, _r == 0); } while (0)

static volatile int h_ran = 0;
static void h(int s){ (void)s; h_ran = 1; }

int main(void){
    /* rt_sigaction: kernel struct = handler, flags, restorer, mask (32B). */
    struct { void *h; unsigned long fl; void *r; unsigned long m; } act;
    act.h = (void*)SIG_IGN; act.fl = 0; act.r = NULL; act.m = 0;
    EF("sigaction-badsize", syscall(13, SIGUSR1, &act, NULL, 16), EINVAL);
    OK("ctl-sigaction", syscall(13, SIGUSR1, &act, NULL, 8));

    /* rt_sigprocmask with an empty set: mask unchanged either way. */
    sigset_t empty; sigemptyset(&empty);
    EF("sigprocmask-badsize", syscall(14, SIG_BLOCK, &empty, NULL, 16), EINVAL);
    OK("ctl-sigprocmask", syscall(14, SIG_BLOCK, &empty, NULL, 8));

    /* rt_sigsuspend: pending SIGUSR1 + mask that unblocks it. Bad size must
       EINVAL immediately (old code would fall through to the wait loop and
       come back EINTR); good size must EINTR via delivery. */
    struct sigaction sa; sa.sa_handler = h; sigemptyset(&sa.sa_mask); sa.sa_flags = 0;
    sigaction(SIGUSR1, &sa, NULL);
    sigset_t blk; sigemptyset(&blk); sigaddset(&blk, SIGUSR1);
    sigprocmask(SIG_BLOCK, &blk, NULL);
    kill(getpid(), SIGUSR1);
    sigset_t unblk; sigemptyset(&unblk);
    EF("sigsuspend-badsize", syscall(130, &unblk, 16), EINVAL);
    errno = 0;
    long r = syscall(130, &unblk, 8);
    T("ctl-sigsuspend-eintr", r == -1 && errno == EINTR && h_ran == 1);

    /* Neighbor guards (already correct in o131, must not move). */
    unsigned char pend[8];
    EF("sigpending-badsize", syscall(127, pend, 16), EINVAL);
    OK("ctl-sigpending", syscall(127, pend, 8));
    EF("sigtimedwait-badsize", syscall(128, &blk, NULL, NULL, 16), EINVAL);

    printf("P167 DONE fails=%d\n", fails);
    fflush(stdout);
    return 0;
}
