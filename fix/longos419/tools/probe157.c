/* probe157 (o127): clock_gettime/getres validation + CPU-time
 * semantics. Discriminating checks: invalid ids EINVAL (before
 * EFAULT), getres NULL legal, time64 twins live, THREAD_CPUTIME
 * stands still while sleeping and advances while busy (it used
 * to be wall time in disguise). */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/mman.h>

static int fails;
static void ckr(int cond, const char *what){
    printf("%s: %s\n", cond ? "ok" : "FAIL", what);
    if(!cond) fails++;
    fflush(stdout);
}

static long gt(int clk, struct timespec *ts){ return syscall(228, clk, ts); }
static long gr(int clk, struct timespec *ts){ return syscall(229, clk, ts); }
static int64_t ns_of(struct timespec *t){ return (int64_t)t->tv_sec * 1000000000LL + t->tv_nsec; }

int main(void){
    struct timespec ts;
    static const int bad_ids[] = {16, 17, 12, 100, -1};
    for(unsigned i = 0; i < sizeof bad_ids / sizeof bad_ids[0]; i++){
        char what[64];
        errno = 0; long r = gt(bad_ids[i], &ts);
        snprintf(what, sizeof what, "gettime id %d -> EINVAL", bad_ids[i]);
        ckr(r == -1 && errno == EINVAL, what);
        errno = 0; r = gr(bad_ids[i], &ts);
        snprintf(what, sizeof what, "getres id %d -> EINVAL", bad_ids[i]);
        ckr(r == -1 && errno == EINVAL, what);
    }
    static const int good_ids[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11};
    int all_ok = 1;
    for(unsigned i = 0; i < sizeof good_ids / sizeof good_ids[0]; i++)
        if(gt(good_ids[i], &ts) != 0) all_ok = 0;
    ckr(all_ok, "all valid static ids 0..9,11 return time");
    /* EINVAL precedes EFAULT (kernel check order) */
    errno = 0; long r = gt(16, (struct timespec *)0xdead000);
    ckr(r == -1 && errno == EINVAL, "bad id + bad ptr -> EINVAL first");
    errno = 0; r = gt(0, (struct timespec *)0xdead000);
    ckr(r == -1 && errno == EFAULT, "good id + bad ptr -> EFAULT");
    /* PROT_NONE page inside the arena: numerically in range, must
       still EFAULT - and the process must survive to say so. */
    void *np = mmap(0, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if(np != MAP_FAILED){
        errno = 0; r = gt(0, (struct timespec *)np);
        ckr(r == -1 && errno == EFAULT, "good id + PROT_NONE ptr -> EFAULT, no kernel halt");
    }
    /* getres: NULL target is legal */
    ckr(gr(1, 0) == 0, "getres MONOTONIC with NULL ts -> 0");
    ckr(gr(1, &ts) == 0 && ts.tv_sec == 0 && ts.tv_nsec == 10000000, "getres MONOTONIC == 10ms tick");
    /* time64 twins share the layout */
    struct timespec a, b;
    ckr(syscall(403, 1, &a) == 0, "clock_gettime64 MONOTONIC ok");
    gt(1, &b);
    int64_t d = ns_of(&a) - ns_of(&b); if(d < 0) d = -d;
    ckr(d < 1000000000LL, "time64 result matches 228 within 1s");
    ckr(syscall(404, 1, &ts) == 0 && ts.tv_nsec == 10000000, "clock_getres64 == 10ms");

    /* CPU-time semantics */
    struct timespec c0, c1, m0, m1;
    gt(3, &c0); gt(1, &m0);
    struct timespec nap = {0, 300000000};
    nanosleep(&nap, 0);
    gt(3, &c1); gt(1, &m1);
    int64_t cpu_sleep = ns_of(&c1) - ns_of(&c0);
    int64_t mono_sleep = ns_of(&m1) - ns_of(&m0);
    printf("info: during 300ms sleep: thread-cpu +%lldms mono +%lldms\n",
           (long long)(cpu_sleep / 1000000), (long long)(mono_sleep / 1000000));
    fflush(stdout);
    ckr(mono_sleep > 250000000LL, "MONOTONIC advanced ~300ms in sleep");
    ckr(cpu_sleep < 100000000LL, "THREAD_CPUTIME ~stood still in sleep");
    gt(3, &c0); gt(1, &m0);
    volatile uint64_t sink = 0;
    for(;;){
        for(int i = 0; i < 100000; i++) sink += (uint64_t)i;
        gt(1, &m1);
        if(ns_of(&m1) - ns_of(&m0) > 300000000LL) break;
    }
    gt(3, &c1);
    int64_t cpu_busy = ns_of(&c1) - ns_of(&c0);
    printf("info: during 300ms busy: thread-cpu +%lldms\n", (long long)(cpu_busy / 1000000));
    fflush(stdout);
    ckr(cpu_busy > 150000000LL, "THREAD_CPUTIME advanced while busy");
    /* process cpu >= thread cpu (single-threaded: roughly equal) */
    struct timespec p1;
    gt(2, &p1); gt(3, &c1);
    ckr(ns_of(&p1) >= ns_of(&c1) - 20000000LL, "PROCESS_CPUTIME >= THREAD_CPUTIME");

    printf("P157 %s (fails=%d)\n", fails ? "FAIL" : "PASS", fails);
    fflush(stdout);
    return fails ? 1 : 0;
}
