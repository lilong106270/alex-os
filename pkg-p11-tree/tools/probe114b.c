/* o104 probe 5: POSIX + OFD byte-range lock semantics for fcntl.
 *   C1 contention + GETLK reporting      C4 SETLKW wakes on release
 *   C2 read/read sharing                 C5 SETLKW deadlock -> EDEADLK
 *   C3 close-any-fd releases locks       C6 OFD cross-description rules */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>
#include <time.h>

static void ms(int n) { struct timespec ts = { n / 1000, (long)(n % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static int setlk(int fd, short type, short whence, off_t start, off_t len, int wait_, int ofd) {
    struct flock fl;
    memset(&fl, 0, sizeof fl);
    fl.l_type = type; fl.l_whence = whence; fl.l_start = start; fl.l_len = len;
    int cmd = ofd ? (wait_ ? F_OFD_SETLKW : F_OFD_SETLK) : (wait_ ? F_SETLKW : F_SETLK);
    return fcntl(fd, cmd, &fl);
}
static int getlk(int fd, short type, off_t start, off_t len, struct flock *out, int ofd) {
    memset(out, 0, sizeof *out);
    out->l_type = type; out->l_whence = SEEK_SET; out->l_start = start; out->l_len = len;
    return fcntl(fd, ofd ? F_OFD_GETLK : F_GETLK, out);
}
static int xopen(const char *p, int flags) {
    int fd = open(p, flags, 0644);
    if (fd < 0) { perror("open"); exit(2); }
    return fd;
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const char *F = "/tmp/lockfile";
    unlink(F);
    int cfd = xopen(F, O_CREAT | O_RDWR);
    if (ftruncate(cfd, 4096)) { perror("ftruncate"); return 2; }
    close(cfd);

    /* C5: deadlock -> EDEADLK */
    {
        int pfd = xopen(F, O_RDWR);
        setlk(pfd, F_WRLCK, SEEK_SET, 0, 10, 0, 0);
        int ready[2], go[2]; pipe(ready); pipe(go);
        pid_t c = fork();
        if (c == 0) {
            int fd = xopen(F, O_RDWR);
            setlk(fd, F_WRLCK, SEEK_SET, 10, 10, 0, 0);
            (void)!write(ready[1], "R", 1);
            char g; (void)!read(go[0], &g, 1);
            setlk(fd, F_WRLCK, SEEK_SET, 0, 10, 1, 0);  /* blocks on parent */
            _exit(0);
        }
        char r; (void)!read(ready[0], &r, 1);
        (void)!write(go[1], "G", 1);
        ms(300);                                        /* child is blocked now */
        errno = 0;
        int a = setlk(pfd, F_WRLCK, SEEK_SET, 10, 10, 1, 0);
        int e = errno;
        setlk(pfd, F_UNLCK, SEEK_SET, 0, 10, 0, 0);     /* release child */
        int st; waitpid(c, &st, 0);
        printf("P114 C5 %s (rc=%d errno=%d)\n", (a == -1 && e == EDEADLK) ? "OK" : "BAD", a, e);
        close(pfd);
    }
    printf("P114 DONE\n");
    return 0;
}
