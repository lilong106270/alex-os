/* o104 probe 4: does a process exiting with >8 unreaped zombies
 * leak proc slots? The orphan registry holds 8 tids; reparenting
 * drops the rest. Detector = simultaneous-fork capacity before
 * vs after a subparent abandons 14 zombies. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <sys/wait.h>
#include <time.h>

static void settle_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}
static int capacity(void) {
    pid_t kids[64];
    int n = 0;
    for (int i = 0; i < 64; i++) {
        pid_t c = fork();
        if (c < 0) break;
        if (c == 0) { settle_ms(3000); _exit(0); }
        kids[n++] = c;
    }
    int got = n, st;
    for (int i = 0; i < n; i++) waitpid(kids[i], &st, 0);
    return got;
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int before = capacity();
    printf("P113 CAP_BEFORE %d\n", before);
    pid_t sp = fork();
    if (sp == 0) {
        for (int i = 0; i < 14; i++) {
            pid_t c = fork();
            if (c == 0) _exit(0);       /* instant zombie */
        }
        settle_ms(1500);                /* let all 14 zombify */
        _exit(0);                       /* abandon them unreaped */
    }
    int st; waitpid(sp, &st, 0);
    settle_ms(3000);                    /* give any reaper its chance */
    int after = capacity();
    printf("P113 CAP_AFTER %d\n", after);
    printf("P113 %s\n", after >= before ? "OK" : "LEAK");
    printf("P113 DONE\n");
    return 0;
}
