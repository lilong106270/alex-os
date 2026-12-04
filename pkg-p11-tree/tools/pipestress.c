/* Residual-race stress probe v2: run the toybox pipeline
   (echo hello | tr a-z A-Z) N times via fork/exec/dup2 and count
   outcomes. Per-iteration markers make a wedge visible; an alarm
   converts a hung iteration into a counted "wedge" instead of
   stalling the whole run. Exit 127 in a child is the BoringSSL
   FIPS signature of a corrupted image page. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>

static volatile int alarmed;
static void on_alrm(int s) { (void)s; alarmed = 1; }

static pid_t cur_a = -1, cur_b = -1;

/* returns 0 ok, 1 bad output, 2 child died (FIPS), 4 wedged */
static int run_one(int idx) {
    int p1[2], p2[2];
    if (pipe(p1) || pipe(p2)) return 3;
    printf("PS-STEP %d pipes\n", idx); fflush(stdout);
    pid_t a = fork();
    if (a == 0) {
        dup2(p1[1], 1);
        close(p1[0]); close(p1[1]); close(p2[0]); close(p2[1]);
        execl("/system/bin/toybox", "toybox", "echo", "hello", (char *)0);
        _exit(111);
    }
    cur_a = a;
    printf("PS-STEP %d forkA=%d\n", idx, (int)a); fflush(stdout);
    pid_t b = fork();
    if (b == 0) {
        dup2(p1[0], 0); dup2(p2[1], 1);
        close(p1[0]); close(p1[1]); close(p2[0]); close(p2[1]);
        execl("/system/bin/toybox", "toybox", "tr", "a-z", "A-Z", (char *)0);
        _exit(111);
    }
    cur_b = b;
    printf("PS-STEP %d forkB=%d\n", idx, (int)b); fflush(stdout);
    close(p1[0]); close(p1[1]); close(p2[1]);
    char buf[64]; int n = 0, r;
    alarmed = 0;
    alarm(90);
    while (n < (int)sizeof buf && (r = read(p2[0], buf + n, sizeof buf - n)) > 0) n += r;
    alarm(0);
    { int e = errno; printf("PS-READRET %d n=%d lastr=%d errno=%d\n", idx, n, r, e); fflush(stdout); }
    close(p2[0]);
    fflush(stdout);
    if (alarmed) {
        printf("PS-WEDGE-RUN %d (read stuck)\n", idx);
        fflush(stdout);
        kill(cur_a, 9); kill(cur_b, 9);
    }
    int sa = 0, sb = 0;
    alarmed = 0;
    alarm(90);
    pid_t w1 = waitpid(a, &sa, 0);
    pid_t w2 = waitpid(b, &sb, 0);
    alarm(0);
    if (alarmed || w1 < 0 || w2 < 0) {
        printf("PS-WEDGE-RUN %d (wait stuck sa=%x sb=%x)\n", idx, sa, sb);
        fflush(stdout);
        return 4;
    }
    cur_a = cur_b = -1;
    if (!WIFEXITED(sa) || WEXITSTATUS(sa) != 0) {
        printf("PS-CHILD %d a status=%x\n", idx, sa);
        fflush(stdout);
        return 2;
    }
    if (!WIFEXITED(sb) || WEXITSTATUS(sb) != 0) {
        printf("PS-CHILD %d b status=%x\n", idx, sb);
        fflush(stdout);
        return 2;
    }
    if (n == 6 && !memcmp(buf, "HELLO\n", 6)) return 0;
    printf("PS-BADOUT %d n=%d\n", idx, n);
    fflush(stdout);
    return 1;
}

int main(int argc, char **argv) {
    int N = argc > 1 ? atoi(argv[1]) : 30;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_alrm;
    sigaction(SIGALRM, &sa, 0);
    int ok = 0, bad = 0, fips = 0, wedge = 0;
    for (int i = 0; i < N; i++) {
        printf("PS-RUN %d\n", i);
        fflush(stdout);
        int rc = run_one(i);
        if (rc == 0) ok++;
        else if (rc == 2) fips++;
        else if (rc == 4) wedge++;
        else bad++;
        if ((i + 1) % 10 == 0) {
            printf("PS-%d ok=%d bad=%d fips=%d wedge=%d\n", i + 1, ok, bad, fips, wedge);
            fflush(stdout);
        }
    }
    printf("PS-DONE ok=%d bad=%d fips=%d wedge=%d\n", ok, bad, fips, wedge);
    fflush(stdout);
    return (fips + bad + wedge) ? 1 : 0;
}
