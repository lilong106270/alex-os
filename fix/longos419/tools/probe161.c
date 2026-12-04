/* probe161 (o128): split musl fclose(w) into fflush / direct write /
 * fclose on the synth lease-break-time fd to find the EBADF step. */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

static void rep(const char *what, long rc) {
    printf("%s -> %ld (errno=%d %s)\n", what, rc, errno, strerror(errno));
    fflush(stdout);
}

int main(void) {
    const char *path = "/proc/sys/fs/lease-break-time";
    FILE *fp = fopen(path, "w");
    printf("fopen w -> %p\n", (void *)fp); fflush(stdout);
    if (fp) {
        int fd = fileno(fp);
        printf("fileno -> %d\n", fd); fflush(stdout);
        rep("fprintf", fprintf(fp, "%d", 45));
        errno = 0; rep("fflush", fflush(fp));
        errno = 0; rep("direct write", write(fd, "7", 1));
        errno = 0; rep("fclose", fclose(fp));
    }
    fp = fopen(path, "w");
    printf("fopen w2 -> %p\n", (void *)fp); fflush(stdout);
    if (fp) { errno = 0; rep("fclose empty", fclose(fp)); }
    printf("P161 DONE\n");
    return 0;
}
