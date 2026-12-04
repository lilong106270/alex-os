/* o104 probe 3: orphan/zombie proc-slot leak (b1's post-kill02 fork
 * EAGAIN storm). A: sequential fork+wait control. B: double-fork
 * orphan storm - intermediates exit at once, grandchildren exit
 * parentless shortly after. C: fork+wait again, immediately and
 * after a settle delay; any shortfall = leaked slots. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>

static void settle_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}
static int fork_wait_rounds(int n) {
    int ok = 0;
    for (int i = 0; i < n; i++) {
        pid_t c = fork();
        if (c < 0) break;
        if (c == 0) _exit(0);
        int st; waitpid(c, &st, 0);
        ok++;
    }
    return ok;
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int a = fork_wait_rounds(20);
    printf("P112 A %d/20\n", a);
    for (int i = 0; i < 40; i++) {
        pid_t c = fork();
        if (c < 0) { printf("P112 B forkfail at %d errno=%d\n", i, errno); break; }
        if (c == 0) {
            pid_t g = fork();
            if (g == 0) { settle_ms(100); _exit(0); }
            _exit(0);               /* intermediate dies: grandchild orphaned */
        }
        int st; waitpid(c, &st, 0); /* reap only the intermediate */
    }
    printf("P112 B done\n");
    int c1 = fork_wait_rounds(20);
    printf("P112 C1 %d/20\n", c1);
    settle_ms(5000);
    /* drain any of OUR zombies that might have landed on us */
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
    int c2 = fork_wait_rounds(20);
    printf("P112 C2 %d/20\n", c2);
    printf("P112 DONE\n");
    return 0;
}
