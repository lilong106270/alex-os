/* o134: SIGSEGV/async delivery slots must survive handlers that escape
 * via siglongjmp (the o133 probe168 first version died on its 5th
 * fault: sigsp<4, slots never popped). Single process, no fork
 * workaround: 40 fault deliveries, genuine nesting, 20 async
 * deliveries -- all must run. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <setjmp.h>
#include <unistd.h>
#include <sys/mman.h>

static int fails = 0;
#define T(name, cond) do { printf("P169 %s %s\n", name, (cond) ? "PASS" : "FAIL"); if (!(cond)) fails++; } while (0)

/* --- Test A: 40 fault deliveries in one process --- */
static sigjmp_buf ja;
static volatile int fa_count = 0;
static void segv_a(int sig, siginfo_t *si, void *uc){ (void)sig; (void)si; (void)uc; fa_count++; siglongjmp(ja, 1); }

/* --- Test B: genuine nesting; handlers return via restorer. Each
 * handler mprotects its faulting page READ before returning, so the
 * re-executed load succeeds instead of re-faulting forever. --- */
static volatile unsigned char *nest_p1, *nest_p2;
static volatile int nest_depth = 0;
static void segv_b(int sig, siginfo_t *si, void *uc){
    (void)sig; (void)si; (void)uc;
    nest_depth++;
    if (nest_depth == 1) {
        mprotect((void*)nest_p1, 4096, PROT_READ);
        (void)*nest_p2;
    } else {
        mprotect((void*)nest_p2, 4096, PROT_READ);
    }
}

/* --- Test C: 20 async SIGUSR1 deliveries, handler escapes via longjmp --- */
static sigjmp_buf jc;
static volatile int usr_ran = 0;
static void usr_c(int sig){ (void)sig; usr_ran = 1; siglongjmp(jc, 1); }

static void install(int sig, void *h, int info){
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    if (info) { sa.sa_sigaction = h; sa.sa_flags = SA_SIGINFO; }
    else sa.sa_handler = h;
    sigaction(sig, &sa, NULL);
}

int main(void){
    /* A: 20 rounds x (read fault + write fault) on one PROT_NONE page. */
    install(SIGSEGV, segv_a, 1);
    volatile unsigned char *pg = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pg == MAP_FAILED) { printf("P169 A-mmap FAIL\n"); return 1; }
    for (int i = 0; i < 20; i++) {
        if (sigsetjmp(ja, 1) == 0) (void)*pg;
        if (sigsetjmp(ja, 1) == 0) *pg = 0xAA;
    }
    T("A-40-deliveries", fa_count == 40);
    int mr = mprotect((void*)pg, 4096, PROT_READ);
    T("A-sane-after", mr == 0 && pg[0] == 0);

    /* B: nested delivery, both handlers return normally. */
    install(SIGSEGV, segv_b, 1);
    nest_p1 = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    nest_p2 = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (nest_p1 == MAP_FAILED || nest_p2 == MAP_FAILED) { printf("P169 B-mmap FAIL\n"); return 1; }
    volatile unsigned char v = *nest_p1;
    T("B-nest-depth-2", nest_depth == 2);
    T("B-pages-readable", v == 0 && *nest_p2 == 0);

    /* C: 20 async deliveries. */
    install(SIGUSR1, usr_c, 0);
    int cok = 1;
    for (int i = 0; i < 20; i++) {
        usr_ran = 0;
        if (sigsetjmp(jc, 1) == 0) {
            kill(getpid(), SIGUSR1);
            getpid();
        }
        if (!usr_ran) cok = 0;
        getpid();
    }
    T("C-20-async", cok == 1);

    printf("P169 DONE fails=%d\n", fails);
    fflush(stdout);
    return 0;
}
