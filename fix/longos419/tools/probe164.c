/* probe164: o129 write-through hardening — every user-pointer syscall site must
   return -EFAULT on a PROT_NONE buffer (fresh mmap marker encoding AND the
   mprotect bit9 encoding), never fault the kernel. The probe itself surviving
   to print P164 DONE is the liveness proof. */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <sys/signalfd.h>
#include <sys/select.h>
#include <sys/poll.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/sysinfo.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <stdlib.h>

static int fails = 0, total = 0;
static void ck(const char* name, long ret, long want_errno) {
    total++;
    if (ret == -1 && errno == want_errno) { printf("P164 %s PASS\n", name); }
    else { printf("P164 %s FAIL ret=%ld errno=%d\n", name, ret, errno); fails++; }
    fflush(stdout);
}
static void ok(const char* name, long ret) {
    total++;
    if (ret >= 0) { printf("P164 %s PASS\n", name); }
    else { printf("P164 %s FAIL ret=%ld errno=%d\n", name, ret, errno); fails++; }
    fflush(stdout);
}
static void skip(const char* name) { printf("P164 %s SKIP\n", name); fflush(stdout); }

#define EF(name, expr) do { errno = 0; long _r = (long)(expr); ck(name, _r, EFAULT); } while (0)
#define OK(name, expr) do { errno = 0; long _r = (long)(expr); ok(name, _r); } while (0)

static void noop_handler(int s) { (void)s; }

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "phase2") == 0) {
        printf("P164 EXECVE PASS\nP164 DONE\n"); fflush(stdout);
        return 0;
    }
    /* Two PROT_NONE pages: fresh mmap (o128 marker encoding) and mprotect (bit9). */
    char* none1 = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    char* rw = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    char* none2 = rw;
    if (none1 == MAP_FAILED || rw == MAP_FAILED) { printf("P164 SETUP FAIL\n"); return 1; }
    if (mprotect(none2, 4096, PROT_NONE) != 0) { printf("P164 SETUP FAIL mprotect\n"); return 1; }

    /* Controls: the harness setup itself must be sane. */
    struct timeval tv; OK("ctl-gettimeofday", syscall(96, &tv, NULL));
    struct sysinfo si; OK("ctl-sysinfo", syscall(99, &si));
    struct utsname un; OK("ctl-uname", syscall(63, &un));

    /* Clock / time family. */
    EF("gettimeofday-none", syscall(96, none1, NULL));
    EF("gettimeofday-none-mp", syscall(96, none2, NULL));
    EF("sysinfo-none", syscall(99, none1));
    struct timespec ts; EF("clock_gettime-none", syscall(228, 0, none1));
    OK("ctl-clock_gettime", syscall(228, 0, &ts));
    EF("nanosleep-req-none", syscall(35, none1, &ts));
    struct timespec rq = {0, 1000000};
    /* Completion never touches rem (Linux parity): a 1ms sleep returns 0. */
    OK("nanosleep-rem-none-ctl", syscall(35, &rq, none1));
    /* Interrupted path: a 50ms SIGALRM cuts a 5s sleep; the rem write must EFAULT.
       Install WITHOUT SA_RESTART (libc signal() sets it, and a restarting
       handler legitimately lets the sleep run to completion, ret=0). */
    struct sigaction sa_alrm; memset(&sa_alrm, 0, sizeof sa_alrm);
    sa_alrm.sa_handler = noop_handler;
    sigaction(SIGALRM, &sa_alrm, NULL);
    struct itimerval alm; memset(&alm, 0, sizeof alm); alm.it_value.tv_usec = 50000;
    struct timespec longrq = {5, 0};
    syscall(38, 0, &alm, NULL);
    EF("nanosleep-rem-none", syscall(35, &longrq, none1));
    memset(&alm, 0, sizeof alm); syscall(38, 0, &alm, NULL);
    EF("clock_nanosleep-req-none", syscall(230, 1, 0, none1, NULL));
    alm.it_value.tv_usec = 50000; syscall(38, 0, &alm, NULL);
    EF("clock_nanosleep-rem-none", syscall(230, 1, 0, &longrq, none1));
    memset(&alm, 0, sizeof alm); syscall(38, 0, &alm, NULL);
    EF("time-none", syscall(201, none1));
    long tloc; OK("ctl-time", syscall(201, &tloc));

    /* ids / limits / rusage / uname. */
    unsigned int a, b, c; EF("getresuid-none", syscall(118, none1, &b, &c));
    OK("ctl-getresuid", syscall(118, &a, &b, &c));
    struct rlimit rl; EF("getrlimit-none", syscall(97, 7, none1));
    OK("ctl-getrlimit", syscall(97, 7, &rl));
    struct rusage ru; EF("getrusage-none", syscall(98, 0, none1));
    OK("ctl-getrusage", syscall(98, 0, &ru));
    EF("uname-none", syscall(63, none1));
    EF("sched_getparam-none", syscall(149, 0, none1));
    OK("ctl-sched_getparam", syscall(149, 0, &a));
    unsigned long mask[1]; EF("sched_getaffinity-none", syscall(204, 0, 64, none1));
    OK("ctl-sched_getaffinity", syscall(204, 0, 64, mask));
    unsigned long fs; EF("arch_prctl-getfs-none", syscall(158, 0x1003, none1));
    OK("ctl-arch_prctl-getfs", syscall(158, 0x1003, &fs));

    /* Signals. */
    sigset_t ss; sigemptyset(&ss); sigaddset(&ss, SIGUSR1);
    EF("sigprocmask-oset-none", syscall(14, 0, &ss, none1, 8));
    EF("sigprocmask-set-none", syscall(14, 0, none1, &ss, 8));
    OK("ctl-sigprocmask", syscall(14, 0, &ss, &ss, 8));
    EF("sigpending-none", syscall(127, none1, 8));
    OK("ctl-sigpending", syscall(127, &ss, 8));
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = noop_handler;
    struct sigaction osa; EF("sigaction-act-none", syscall(13, 10, none1, &osa, 8));
    EF("sigaction-old-none", syscall(13, 10, &sa, none1, 8));
    OK("ctl-sigaction", syscall(13, 10, &sa, &osa, 8));
    siginfo_t info; struct timespec tz = {0, 0};
    EF("sigtimedwait-set-none", syscall(128, none1, &info, &tz, 8));
    /* Pend SIGUSR1 (blocked since the sigprocmask control) so the wait dequeues
       and must write siginfo; a bad info pointer is EFAULT, not EAGAIN. */
    sigset_t swait; sigemptyset(&swait); sigaddset(&swait, SIGUSR1);
    kill(getpid(), SIGUSR1);
    EF("sigtimedwait-info-none", syscall(128, &swait, none1, &tz, 8));
    /* sigaltstack (no signal is delivered, so the installed stack is never used). */
    static char altbuf[8192];
    stack_t alt; alt.ss_sp = altbuf; alt.ss_size = sizeof altbuf; alt.ss_flags = 0;
    stack_t oalt; EF("sigaltstack-ss-none", syscall(131, none1, &oalt));
    EF("sigaltstack-oss-none", syscall(131, &alt, none1));
    OK("ctl-sigaltstack", syscall(131, &alt, &oalt));
    unsigned char cap[24]; EF("capget-none", syscall(125, NULL, none1));
    OK("ctl-capget", syscall(125, NULL, cap));
    /* rt_sigsuspend reads its mask at entry (2e fix); no valid-mask control:
       a valid call would block until a signal arrives. */
    EF("sigsuspend-none", syscall(130, none1, 8));

    /* Timers. */
    int tfd = syscall(283, 1, 0);
    if (tfd >= 0) {
        struct itimerspec its; memset(&its, 0, sizeof its); its.it_value.tv_sec = 3600;
        EF("timerfd_settime-none", syscall(286, tfd, 0, none1, NULL));
        OK("ctl-timerfd_settime", syscall(286, tfd, 0, &its, NULL));
        EF("timerfd_gettime-none", syscall(287, tfd, none1));
        OK("ctl-timerfd_gettime", syscall(287, tfd, &its));
    } else { skip("timerfd_settime-none"); skip("timerfd_gettime-none"); }
    timer_t tid; unsigned char sev[32]; memset(sev, 0, sizeof sev);
    EF("timer_create-sev-none", syscall(222, 0, none1, &tid));
    EF("timer_create-id-none", syscall(222, 0, sev, none1));
    if (syscall(222, 0, sev, &tid) == 0) {
        struct itimerspec its2; memset(&its2, 0, sizeof its2); its2.it_value.tv_sec = 3600;
        EF("timer_settime-none", syscall(223, tid, 0, none1, NULL));
        EF("timer_gettime-none", syscall(224, tid, none1));
        OK("ctl-timer_settime", syscall(223, tid, 0, &its2, NULL));
        OK("ctl-timer_gettime", syscall(224, tid, &its2));
    } else { skip("timer_settime-none"); skip("timer_gettime-none"); }
    struct itimerval itv; EF("getitimer-none", syscall(36, 0, none1));
    OK("ctl-getitimer", syscall(36, 0, &itv));
    struct itimerval nitv; memset(&nitv, 0, sizeof nitv); nitv.it_value.tv_sec = 3600;
    EF("setitimer-new-none", syscall(38, 0, none1, NULL));
    EF("setitimer-old-none", syscall(38, 0, &nitv, none1));

    /* Futex. */
    int word = 0; struct timespec fts = {0, 0};
    EF("futex-word-none", syscall(202, none1, 0, 0, NULL, NULL, 0));
    EF("futex-timeout-none", syscall(202, &word, 0, 0, none1, NULL, 0));
    EF("futex-bitset-timeout-none", syscall(202, &word, 9, 0, none1, NULL, 0xffffffff));

    /* Sockets: pairs, names, options, pipe. */
    int sv[2]; int sv_ok = 0; EF("socketpair-none", syscall(53, 1, 1, 0, none1));
    if (syscall(53, 1, 1, 0, sv) == 0) { sv_ok = 1;
        struct sockaddr_storage addr; socklen_t alen = sizeof addr;
        EF("getsockname-none", syscall(51, sv[0], none1, &alen));
        alen = sizeof addr; EF("getsockname-len-none", syscall(51, sv[0], &addr, none1));
        OK("ctl-getsockname", syscall(51, sv[0], &addr, &alen));
        alen = sizeof addr; EF("getpeername-none", syscall(52, sv[0], none1, &alen));
        OK("ctl-getpeername", syscall(52, sv[0], &addr, &alen));
        unsigned int olen = 4, oval;
        EF("getsockopt-val-none", syscall(55, sv[0], 1, 2, none1, &olen));
        olen = 4; EF("getsockopt-len-none", syscall(55, sv[0], 1, 2, &oval, none1));
        olen = 4; OK("ctl-getsockopt", syscall(55, sv[0], 1, 2, &oval, &olen));
        /* sendto / recvfrom. */
        EF("sendto-none", syscall(44, sv[0], none1, 4, 0, NULL, 0));
        OK("ctl-sendto", syscall(44, sv[0], "hi", 2, 0, NULL, 0));
        char rb[8]; struct sockaddr_storage raddr; socklen_t ralen = sizeof raddr;
        EF("recvfrom-addr-none", syscall(45, sv[1], rb, sizeof rb, 0, none1, &ralen));
        ralen = sizeof raddr; EF("recvfrom-buf-none", syscall(45, sv[1], none1, 4, 0, &raddr, &ralen));
        OK("ctl-recvfrom", syscall(45, sv[1], rb, sizeof rb, 0, &raddr, &ralen));
        /* sendmsg / recvmsg. */
        struct msghdr mh; memset(&mh, 0, sizeof mh);
        EF("sendmsg-hdr-none", syscall(46, sv[0], none1, 0));
        struct iovec iov; iov.iov_base = none1; iov.iov_len = 4;
        mh.msg_iov = &iov; mh.msg_iovlen = 1;
        EF("sendmsg-iov-none", syscall(46, sv[0], &mh, 0));
        iov.iov_base = (void*)"yo"; iov.iov_len = 2;
        mh.msg_name = none1; mh.msg_namelen = 110;
        EF("sendmsg-name-none", syscall(46, sv[0], &mh, 0));
        mh.msg_name = NULL; mh.msg_namelen = 0;
        OK("ctl-sendmsg", syscall(46, sv[0], &mh, 0));
        memset(&mh, 0, sizeof mh);
        EF("recvmsg-hdr-none", syscall(47, sv[1], none1, 0));
        iov.iov_base = none1; iov.iov_len = 4; mh.msg_iov = &iov; mh.msg_iovlen = 1;
        EF("recvmsg-iov-none", syscall(47, sv[1], &mh, 0));
        char mrb[8]; iov.iov_base = mrb; iov.iov_len = sizeof mrb;
        OK("ctl-recvmsg", syscall(47, sv[1], &mh, 0));
        /* recvmsg with a none name pointer (2d fix): guard fires before dequeue. */
        iov.iov_base = (void*)"yo"; iov.iov_len = 2;
        OK("ctl-sendmsg2", syscall(46, sv[0], &mh, 0));
        struct msghdr mh2; memset(&mh2, 0, sizeof mh2);
        mh2.msg_name = none1; mh2.msg_namelen = 110;
        iov.iov_base = mrb; iov.iov_len = sizeof mrb;
        mh2.msg_iov = &iov; mh2.msg_iovlen = 1;
        EF("recvmsg-name-none", syscall(47, sv[1], &mh2, 0));
        OK("ctl-recvmsg2", syscall(47, sv[1], &mh, 0));
        /* AF_UNIX bind with a none address. */
        int bs = syscall(41, 1, 1, 0);
        if (bs >= 0) {
            EF("bind-none", syscall(49, bs, none1, 110));
            struct sockaddr_un un2; memset(&un2, 0, sizeof un2); un2.sun_family = 1;
            strcpy(un2.sun_path, "/p164sock");
            syscall(87, "/p164sock");
            OK("ctl-bind", syscall(49, bs, &un2, sizeof un2));
            /* listen + connect + accept with a none address. */
            if (syscall(50, bs, 1) == 0) {
                int cs = syscall(41, 1, 1, 0);
                if (cs >= 0 && syscall(42, cs, &un2, sizeof un2) == 0) {
                    struct sockaddr_storage aaddr; socklen_t aalen = sizeof aaddr;
                    EF("accept-none", syscall(43, bs, none1, &aalen));
                    OK("ctl-accept", syscall(43, bs, &aaddr, &aalen));
                    close(cs);
                } else skip("accept-none");
            } else skip("accept-none");
            close(bs); syscall(87, "/p164sock");
        } else skip("bind-none");
        /* TCP connect with a none address (only if AF_INET sockets exist). */
        int tc = syscall(41, 2, 1, 0);
        if (tc >= 0) { EF("connect-tcp-none", syscall(42, tc, none1, 16)); close(tc); }
        else skip("connect-tcp-none");
    } else { skip("socketpair-none"); }

    /* pipe + readv/writev. */
    int pf[2]; EF("pipe-none", syscall(22, none1));
    if (syscall(22, pf) == 0) {
        struct iovec vi; EF("writev-iov-none", syscall(20, pf[1], none1, 1));
        vi.iov_base = none1; vi.iov_len = 4;
        EF("writev-base-none", syscall(20, pf[1], &vi, 1));
        OK("ctl-write", syscall(1, pf[1], "abcd", 4));
        EF("readv-iov-none", syscall(19, pf[0], none1, 1));
        vi.iov_base = none1; vi.iov_len = 4;
        EF("readv-base-none", syscall(19, pf[0], &vi, 1));
        char prb[8]; OK("ctl-read", syscall(0, pf[0], prb, 4));
    }

    /* fcntl owner-ex structs (2e fix): SETOWN_EX reads, GETOWN_EX writes. */
    if (sv_ok) {
        EF("fcntl-setown_ex-none", syscall(72, sv[0], 15, none1));
        EF("fcntl-getown_ex-none", syscall(72, sv[0], 16, none1));
        int ownex[2]; OK("ctl-fcntl-getown_ex", syscall(72, sv[0], 16, ownex));
    } else { skip("fcntl-setown_ex-none"); skip("fcntl-getown_ex-none"); }

    /* Files: pread/pwrite, getdents64, stat family, futimens/utimensat, readlink. */
    int fd = syscall(2, "/p164tmp", 0102 | 01000 | 02, 0644);
    if (fd < 0) fd = syscall(2, "/p164tmp", 02, 0644);
    if (fd >= 0) {
        OK("ctl-pwrite", syscall(18, fd, "abcd", 4, 0));
        EF("pread-none", syscall(17, fd, none1, 4, 0));
        EF("pwrite-none", syscall(18, fd, none1, 4, 0));
        char sb[144]; EF("fstat-none", syscall(5, fd, none1));
        OK("ctl-fstat", syscall(5, fd, sb));
        EF("stat-none", syscall(4, "/p164tmp", none1));
        OK("ctl-stat", syscall(4, "/p164tmp", sb));
        unsigned char sx[256]; EF("statx-none", syscall(332, -100, "/p164tmp", 0, 0xfff, none1));
        OK("ctl-statx", syscall(332, -100, "/p164tmp", 0, 0xfff, sx));
        struct timespec tms[2]; tms[0].tv_sec = 1700000000; tms[0].tv_nsec = 0; tms[1] = tms[0];
        EF("futimens-none", syscall(261, fd, none1));
        OK("ctl-futimens", syscall(261, fd, tms));
        EF("utimensat-none", syscall(280, -100, "/p164tmp", none1, 0));
        OK("ctl-utimensat", syscall(280, -100, "/p164tmp", tms, 0));
        close(fd);
    }
    EF("open-none", syscall(2, none1, 0));
    unsigned char how[24]; memset(how, 0, sizeof how);
    EF("openat2-none", syscall(437, -100, "/p164tmp", none1, 24, 0));
    OK("ctl-openat2", syscall(437, -100, "/p164tmp", how, 24, 0));
    int dfd = syscall(2, "/", 0 | 0100000);
    if (dfd >= 0) { EF("getdents64-none", syscall(217, dfd, none1, 4096)); close(dfd); }
    else skip("getdents64-none");
    syscall(88, "/p164tmp", "/p164link");
    EF("readlink-none", syscall(89, "/p164link", none1, 64));
    char lb[64]; OK("ctl-readlink", syscall(89, "/p164link", lb, sizeof lb));
    /* statfs family + getcwd + getrandom (2e fix). */
    unsigned char sfb[120]; EF("statfs-none", syscall(137, "/p164tmp", none1));
    OK("ctl-statfs", syscall(137, "/p164tmp", sfb));
    int fd2 = syscall(2, "/p164tmp", 02);
    if (fd2 >= 0) {
        EF("fstatfs-none", syscall(138, fd2, none1));
        OK("ctl-fstatfs", syscall(138, fd2, sfb));
        close(fd2);
    } else skip("fstatfs-none");
    char cwd[4096]; EF("getcwd-none", syscall(79, none1, 4096));
    OK("ctl-getcwd", syscall(79, cwd, sizeof cwd));
    char rnd[16]; EF("getrandom-none", syscall(318, none1, 16, 0));
    OK("ctl-getrandom", syscall(318, rnd, sizeof rnd, 0));

    /* ioctl on a pty master. */
    int mfd = syscall(2, "/dev/ptmx", 02);
    if (mfd >= 0) {
        EF("ioctl-tiocgptn-none", syscall(16, mfd, 0x80045430, none1));
        EF("ioctl-tiocgwinsz-none", syscall(16, mfd, 0x5413, none1));
        EF("ioctl-tcgets-none", syscall(16, mfd, 0x5401, none1));
        close(mfd);
    } else { skip("ioctl-tiocgptn-none"); skip("ioctl-tiocgwinsz-none"); skip("ioctl-tcgets-none"); }

    /* epoll / poll / select / ppoll. */
    int efd = syscall(291, 0);
    if (efd >= 0) {
        struct epoll_event ev; ev.events = 1; ev.data.u64 = 0;
        int p2[2]; if (syscall(22, p2) == 0) {
            EF("epoll_ctl-none", syscall(233, efd, 1, p2[0], none1));
            OK("ctl-epoll_ctl", syscall(233, efd, 1, p2[0], &ev));
            EF("epoll_wait-none", syscall(232, efd, none1, 1, 0));
            OK("ctl-epoll_wait", syscall(232, efd, &ev, 1, 0));
        } else skip("epoll_ctl-none");
    } else skip("epoll_ctl-none");
    EF("poll-none", syscall(7, none1, 1, 0));
    EF("ppoll-none", syscall(271, NULL, 0, none1, NULL));
    EF("select-none", syscall(23, 1, none1, NULL, NULL, NULL));

    /* wait4 (status / rusage). */
    pid_t c1 = syscall(57);
    if (c1 == 0) _exit(0);
    if (c1 > 0) { int wst; EF("wait4-status-none", syscall(61, c1, none1, 0, NULL)); }
    pid_t c2 = syscall(57);
    if (c2 == 0) _exit(0);
    if (c2 > 0) { int wst; struct rusage cru; EF("wait4-rusage-none", syscall(61, c2, &wst, 0, none1)); }
    pid_t c3 = syscall(57);
    if (c3 == 0) _exit(0);
    if (c3 > 0) { int wst; OK("ctl-wait4", syscall(61, c3, &wst, 0, NULL)); }

    /* signalfd (fresh mask: ss was overwritten by the sigpending control long ago).
       o131 fixed the 282/289 split: 282's rdx is flags (0 here), 289's is size. */
    sigset_t sfdmask; sigemptyset(&sfdmask); sigaddset(&sfdmask, SIGUSR1);
    int sfd = syscall(282, -1, &sfdmask, 0);
    if (sfd >= 0) { EF("signalfd-none", syscall(282, sfd, none1, 0)); close(sfd); }
    else skip("signalfd-none");

    /* clone3: null args + tail-crossing args. */
    EF("clone3-none", syscall(435, none1, 88));
    {
        char* two = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (two != MAP_FAILED) {
            if (mprotect(two + 4096, 4096, PROT_NONE) == 0) {
                unsigned long* args = (unsigned long*)(two + 4096 - 88);
                memset(args, 0, 88);
                EF("clone3-tail-none", syscall(435, args, 4096));
            } else skip("clone3-tail-none");
        } else skip("clone3-tail-none");
    }

    /* execve path + argv-array crossing (LAST: re-execs into phase2). */
    EF("execve-path-none", syscall(59, none1, NULL, NULL));
    {
        char* two = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (two != MAP_FAILED && mprotect(two + 4096, 4096, PROT_NONE) == 0) {
            unsigned long* av = (unsigned long*)(two + 4096 - 16);
            av[0] = (unsigned long)"/p164"; av[1] = (unsigned long)"phase2";
            /* av[2] would land in the PROT_NONE page: the array walk must stop. */
            fflush(stdout);
            syscall(59, "/p164", av, NULL);
            printf("P164 EXECVE FAIL no-reexec errno=%d\n", errno); fflush(stdout);
            fails++; total++;
        } else { printf("P164 EXECVE SKIP\n"); fflush(stdout); }
    }

    printf("P164 DONE fails=%d total=%d\n", fails, total); fflush(stdout);
    return fails ? 1 : 0;
}
