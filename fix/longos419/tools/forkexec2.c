/* fork+exec isolation probe 2: sequential vs back-to-back fork+exec
   of the same target (toybox echo hello), reporting wait statuses.
   Usage: forkexec2 seq|par [N]                                   */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

static int run_one(void) {
    pid_t c = fork();
    if (c == 0) {
        char *a[] = { "/system/bin/toybox", "echo", "hello", NULL };
        execv(a[0], a);
        _exit(111);
    }
    int st = 0;
    waitpid(c, &st, 0);
    return st;
}

int main(int argc, char **argv) {
    printf("FE2-ARGC %d\n", argc);
    fflush(stdout);
    int n = argc > 2 ? atoi(argv[2]) : 4;
    int bad = 0;
    if (argc > 1 && strcmp(argv[1], "parnx") == 0) {
        /* A execs toybox; B is forked back-to-back but exits WITHOUT exec. */
        for (int i = 0; i < n; i++) {
            pid_t a = fork();
            if (a == 0) {
                char *x[] = { "/system/bin/toybox", "echo", "hello", NULL };
                execv(x[0], x);
                _exit(111);
            }
            pid_t b = fork();
            if (b == 0) _exit(0);
            int sa = 0, sb = 0;
            waitpid(a, &sa, 0);
            waitpid(b, &sb, 0);
            printf("FE2-TWO %d sa=%x sb=%x\n", i, sa, sb);
            fflush(stdout);
            if (sa || sb) bad++;
        }
    } else if (argc > 1 && strcmp(argv[1], "parmusl") == 0) {
        /* A execs toybox; B execs a musl static binary (no library loads). */
        for (int i = 0; i < n; i++) {
            pid_t a = fork();
            if (a == 0) {
                char *x[] = { "/system/bin/toybox", "echo", "hello", NULL };
                execv(x[0], x);
                _exit(111);
            }
            pid_t b = fork();
            if (b == 0) {
                char *x[] = { "/system/bin/forkexec2", "idle", NULL };
                execv(x[0], x);
                _exit(111);
            }
            int sa = 0, sb = 0;
            waitpid(a, &sa, 0);
            waitpid(b, &sb, 0);
            printf("FE2-TWO %d sa=%x sb=%x\n", i, sa, sb);
            fflush(stdout);
            if (sa || sb) bad++;
        }
    } else if (argc > 1 && strcmp(argv[1], "pardelay") == 0) {
        /* A execs toybox; parent sleeps 3s (A loads) before forking B. */
        for (int i = 0; i < n; i++) {
            pid_t a = fork();
            if (a == 0) {
                char *x[] = { "/system/bin/toybox", "echo", "hello", NULL };
                execv(x[0], x);
                _exit(111);
            }
            sleep(3);
            pid_t b = fork();
            if (b == 0) {
                char *x[] = { "/system/bin/toybox", "echo", "hello", NULL };
                execv(x[0], x);
                _exit(111);
            }
            int sa = 0, sb = 0;
            waitpid(a, &sa, 0);
            waitpid(b, &sb, 0);
            printf("FE2-TWO %d sa=%x sb=%x\n", i, sa, sb);
            fflush(stdout);
            if (sa || sb) bad++;
        }
    } else if (argc > 1 && strcmp(argv[1], "idle") == 0) {
        return 0;
    } else if (argc > 1 && strcmp(argv[1], "par") == 0) {
        for (int i = 0; i < n; i++) {
            pid_t a = fork();
            if (a == 0) {
                char *x[] = { "/system/bin/toybox", "echo", "hello", NULL };
                execv(x[0], x);
                _exit(111);
            }
            pid_t b = fork();
            if (b == 0) {
                char *x[] = { "/system/bin/toybox", "echo", "hello", NULL };
                execv(x[0], x);
                _exit(111);
            }
            int sa = 0, sb = 0;
            waitpid(a, &sa, 0);
            waitpid(b, &sb, 0);
            printf("FE2-TWO %d sa=%x sb=%x\n", i, sa, sb);
            fflush(stdout);
            if (sa || sb) bad++;
        }
    } else {
        for (int i = 0; i < n; i++) {
            int st = run_one();
            printf("FE2-ONE %d st=%x\n", i, st);
            fflush(stdout);
            if (st) bad++;
        }
    }
    printf("FE2-DONE bad=%d\n", bad);
    fflush(stdout);
    return bad ? 1 : 0;
}
