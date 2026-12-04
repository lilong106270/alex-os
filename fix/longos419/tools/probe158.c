/* probe158 (o128): isolate fcntl33's synth-file stdio close EBADF and
 * fcntl13's PROT_NONE flock copy-in, without the LTP framework. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

static void rep(const char *what, long rc) {
    printf("%s -> %ld (errno=%d %s)\n", what, rc, errno, strerror(errno));
    fflush(stdout);
}

int main(void) {
    const char *path = "/proc/sys/fs/lease-break-time";
    /* 1: raw open/read/close */
    errno = 0;
    int fd = open(path, O_RDONLY);
    rep("open rdonly", fd);
    if (fd >= 0) {
        char buf[32] = {0};
        errno = 0; rep("read", read(fd, buf, sizeof(buf) - 1));
        printf("content: %s", buf); fflush(stdout);
        errno = 0; rep("close", close(fd));
    }
    /* 2: stdio read path (fopen/fscanf/fclose) */
    errno = 0;
    FILE *fp = fopen(path, "r");
    printf("fopen r -> %p (errno=%d)\n", (void *)fp, errno); fflush(stdout);
    if (fp) {
        int v = -1; errno = 0;
        rep("fscanf", fscanf(fp, "%d", &v));
        printf("scanned v=%d\n", v); fflush(stdout);
        errno = 0; rep("fclose r", fclose(fp));
    }
    /* 3: stdio write path (fopen w/fprintf/fclose) */
    errno = 0;
    fp = fopen(path, "w");
    printf("fopen w -> %p (errno=%d)\n", (void *)fp, errno); fflush(stdout);
    if (fp) {
        errno = 0; rep("fprintf", fprintf(fp, "%d", 45));
        errno = 0; rep("fclose w", fclose(fp));
    }
    /* 4: fcntl SETLK with a PROT_NONE flock pointer */
    int tfd = open("p158file", O_RDWR | O_CREAT, 0644);
    rep("open p158file", tfd);
    void *pg = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    printf("mmap PROT_NONE -> %p\n", pg); fflush(stdout);
    if (pg != MAP_FAILED && tfd >= 0) {
        errno = 0;
        rep("fcntl SETLK badptr", fcntl(tfd, F_SETLK, (struct flock *)pg));
    }
    /* 5: fcntl SETLK with a PROT_READ flock (valid content, read-only page) */
    struct flock *fl = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (fl != MAP_FAILED && tfd >= 0) {
        fl->l_type = F_WRLCK; fl->l_whence = SEEK_SET;
        fl->l_start = 0; fl->l_len = 0; fl->l_pid = 0;
        if (mprotect(fl, 4096, PROT_READ) == 0) {
            errno = 0;
            rep("fcntl SETLK rdonly-ptr", fcntl(tfd, F_SETLK, fl));
        } else rep("mprotect", -1);
    }
    printf("P158 DONE\n");
    return 0;
}
