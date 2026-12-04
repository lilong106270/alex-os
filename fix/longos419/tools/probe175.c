/* probe175 - o147: post-hoc checker for the svc service manager.
   Run via lxrun AFTER the serial lifecycle story completes:
   the flaky service must have run exactly 3 times (its counter
   file says so) and the sleeper must have written its marker. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>

static int fails;
static void chk(const char *name, int ok) {
    printf("SVCK %s %s\n", name, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!ok) fails++;
}

int main(void) {
    char b[32];
    int n = -1;
    int fd = open("/svc-count", O_RDONLY);
    if (fd >= 0) {
        int r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r > 0) { b[r] = 0; n = atoi(b); }
    }
    chk("flaky-ran-3-times", n == 3);
    chk("sleeper-alive-marker", access("/svc-sleeper-alive", F_OK) == 0);
    printf("SVCK-FAILS: %d\n", fails);
    printf("SVCK DONE\n");
    return 0;
}
