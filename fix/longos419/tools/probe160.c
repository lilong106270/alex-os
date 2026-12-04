/* probe160 (o128): which open-flag combination breaks the synth
 * lease-break-time write path (fcntl33's fclose(w) EBADF)? */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

static void trial(const char *name, int flags) {
    const char *path = "/proc/sys/fs/lease-break-time";
    errno = 0;
    int fd = open(path, flags);
    printf("%s: open -> %d (errno=%d)\n", name, fd, errno); fflush(stdout);
    if (fd < 0) return;
    errno = 0;
    long w = write(fd, "45", 2);
    printf("%s: write -> %ld (errno=%d)\n", name, w, errno); fflush(stdout);
    errno = 0;
    long c = close(fd);
    printf("%s: close -> %ld (errno=%d)\n", name, c, errno); fflush(stdout);
}

int main(void) {
    trial("O_WRONLY", O_WRONLY);
    trial("O_WRONLY|O_CREAT|O_TRUNC", O_WRONLY | O_CREAT | O_TRUNC);
    trial("O_RDWR", O_RDWR);
    trial("O_RDONLY", O_RDONLY);
    printf("P160 DONE\n");
    return 0;
}
