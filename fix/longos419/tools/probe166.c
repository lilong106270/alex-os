/* o131: signalfd (282) vs signalfd4 (289) argument semantics.
 * 282's rdx is FLAGS (no sizemask); 289's rdx is sizemask (must be 8).
 * Host-verified: signalfd4 size 4/16/128 -> EINVAL, 8 -> fd; both libc
 * wrappers call 289 with size 8. Discriminating cases vs the old code:
 * 282 flags=0 must SUCCEED (old: EINVAL) and 282 flags=8 must FAIL
 * (old: success, it mistook 8 for a valid size). */
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/syscall.h>

static int fails = 0;
#define T(name, cond) do { printf("P166 %s %s\n", name, (cond) ? "PASS" : "FAIL"); if (!(cond)) fails++; } while (0)

int main(void){
    sigset_t m; sigemptyset(&m); sigaddset(&m, SIGUSR1);
    sigset_t m2; sigemptyset(&m2); sigaddset(&m2, SIGUSR2);

    long a = syscall(282, -1, &m, 0);
    T("sfd282-flags0", a >= 0);
    long b = syscall(282, -1, &m, 0x80000);
    T("sfd282-cloexec", b >= 0);
    if (b >= 0) {
        /* F_GETFD must report FD_CLOEXEC (guest fcntl stores it in cx). */
        T("sfd282-cloexec-getfd", fcntl(b, F_GETFD) == 1);
        close(b);
    }
    errno = 0;
    long c = syscall(282, -1, &m, 8);
    T("sfd282-flags8-einval", c == -1 && errno == EINVAL);
    long d = syscall(289, -1, &m, 8, 0);
    T("sfd289-size8", d >= 0);
    errno = 0;
    long e = syscall(289, -1, &m, 16, 0);
    T("sfd289-size16-einval", e == -1 && errno == EINVAL);
    errno = 0;
    long f = syscall(289, -1, &m, 4, 0);
    T("sfd289-size4-einval", f == -1 && errno == EINVAL);
    if (a >= 0) {
        long u = syscall(282, a, &m2, 0);
        T("sfd282-update", u == a);
    }
    if (d >= 0) {
        errno = 0;
        long u2 = syscall(289, d, &m, 16, 0);
        T("sfd289-update-badsize-einval", u2 == -1 && errno == EINVAL);
    }

    /* Delivery: block SIGUSR1, signalfd it, raise, read -> 128B siginfo. */
    sigset_t blk; sigemptyset(&blk); sigaddset(&blk, SIGUSR1);
    sigprocmask(SIG_BLOCK, &blk, NULL);
    int sfd = syscall(282, -1, &blk, 0);
    T("sfd-delivery-create", sfd >= 0);
    if (sfd >= 0) {
        kill(getpid(), SIGUSR1);
        unsigned char buf[128]; memset(buf, 0, sizeof buf);
        long n = read(sfd, buf, sizeof buf);
        int signo = 0; memcpy(&signo, buf, 4);
        T("sfd-delivery-read", n == 128 && signo == SIGUSR1);
        close(sfd);
    }
    if (a >= 0) close(a);
    if (d >= 0) close(d);
    printf("P166 DONE fails=%d\n", fails);
    fflush(stdout);
    return 0;
}
