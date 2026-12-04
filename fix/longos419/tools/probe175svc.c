/* probe175svc - o147: the managed service binary for svc tests.
   argv[1] = "sleep": write the alive marker, then sleep forever.
   argv[1] = "flaky": bump /svc-count; exit 3 while count < 3,
   exit 0 on the third run (an on-failure service must be
   started exactly 3 times and then left stopped). */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "sleep") == 0) {
        int fd = open("/svc-sleeper-alive", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) { if (write(fd, "1", 1) != 1) { /* marker best effort */ } close(fd); }
        for (;;) sleep(3600);
    }
    if (argc > 1 && strcmp(argv[1], "flaky") == 0) {
        char b[32];
        int n = 0;
        int fd = open("/svc-count", O_RDONLY);
        if (fd >= 0) {
            int r = read(fd, b, sizeof b - 1);
            close(fd);
            if (r > 0) { b[r] = 0; n = atoi(b); }
        }
        n++;
        fd = open("/svc-count", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            char out[32];
            int len = snprintf(out, sizeof out, "%d", n);
            if (write(fd, out, len) != len) { /* count write best effort */ }
            close(fd);
        }
        return n < 3 ? 3 : 0;
    }
    return 64;
}
