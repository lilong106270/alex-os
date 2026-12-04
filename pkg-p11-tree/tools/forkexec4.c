/* Bisect B's bionic activity: A execs toybox; B execs linker64 alone
   (self-init + config search only, no library load, no FIPS).      */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 4;
    int bad = 0;
    for (int i = 0; i < n; i++) {
        pid_t a = fork();
        if (a == 0) {
            char *x[] = { "/system/bin/toybox", "echo", "hello", NULL };
            execv(x[0], x);
            _exit(111);
        }
        pid_t b = fork();
        if (b == 0) {
            char *x[] = { "/system/bin/linker64", NULL };
            execv(x[0], x);
            _exit(111);
        }
        int sa = 0, sb = 0;
        waitpid(a, &sa, 0);
        waitpid(b, &sb, 0);
        printf("FE4-PAIR %d sa=%x sb=%x\n", i, sa, sb);
        fflush(stdout);
        if (sa) bad++;
    }
    printf("FE4-DONE bad=%d\n", bad);
    fflush(stdout);
    return bad ? 1 : 0;
}
