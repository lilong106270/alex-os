/* fork+exec isolation probe: fork once; the child execl()s the
   target given in argv[1] (rest args passed through); the parent
   reports the child's wait status. Run under lxrun. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

int main(int argc, char **argv) {
    if (argc < 2) { printf("FE-USAGE\n"); return 2; }
    printf("FE-FORKING %s\n", argv[1]);
    fflush(stdout);
    pid_t c = fork();
    if (c == 0) {
        execv(argv[1], &argv[1]);
        _exit(111);
    }
    int st = 0;
    waitpid(c, &st, 0);
    printf("FE-STATUS %x\n", st);
    fflush(stdout);
    return 0;
}
