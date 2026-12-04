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
static void xpipe(int fds[2]) { if (pipe(fds)) { perror("pipe"); exit(2); } }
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

    /* C1: contention + GETLK */
    {
        int pfd = xopen(F, O_RDWR);
        int ok = setlk(pfd, F_WRLCK, SEEK_SET, 0, 100, 0, 0) == 0;
        int pipefd[2]; xpipe(pipefd);
        pid_t c = fork();
        if (c == 0) {
            int fd = xopen(F, O_RDWR);
            int r1 = setlk(fd, F_WRLCK, SEEK_SET, 50, 100, 0, 0);
            int e1 = errno;
            struct flock g;
            int r2 = getlk(fd, F_WRLCK, 50, 100, &g, 0);
            int good = (r1 == -1 && (e1 == EAGAIN || e1 == EACCES)) && r2 == 0 &&
                       g.l_type == F_WRLCK && g.l_start == 0 && g.l_len == 100 && g.l_pid == getppid();
            int r3 = setlk(fd, F_WRLCK, SEEK_SET, 200, 100, 0, 0);
            good = good && r3 == 0;
            char b = good ? 'Y' : 'N';
            (void)!write(pipefd[1], &b, 1);
            _exit(0);
        }
        close(pipefd[1]);
        char b = 0; (void)!read(pipefd[0], &b, 1);
        int st; waitpid(c, &st, 0);
        printf("P114 C1 %s\n", ok && b == 'Y' ? "OK" : "BAD");
        close(pfd);
    }
    /* C2: read/read share, write excluded */
    {
        int pfd = xopen(F, O_RDWR);
        setlk(pfd, F_RDLCK, SEEK_SET, 0, 10, 0, 0);
        int pipefd[2]; xpipe(pipefd);
        pid_t c = fork();
        if (c == 0) {
            int fd = xopen(F, O_RDWR);
            int a = setlk(fd, F_RDLCK, SEEK_SET, 0, 10, 0, 0);
            int b2 = setlk(fd, F_WRLCK, SEEK_SET, 0, 10, 0, 0);
            char ch = (a == 0 && b2 == -1) ? 'Y' : 'N';
            (void)!write(pipefd[1], &ch, 1);
            _exit(0);
        }
        close(pipefd[1]);
        char b = 0; (void)!read(pipefd[0], &b, 1);
        int st; waitpid(c, &st, 0);
        printf("P114 C2 %s\n", b == 'Y' ? "OK" : "BAD");
        close(pfd);
    }
    /* C3: closing ANY fd on the file drops the process's locks */
    {
        int fd1 = xopen(F, O_RDWR);
        int fd2 = xopen(F, O_RDWR);
        setlk(fd1, F_WRLCK, SEEK_SET, 0, 10, 0, 0);
        close(fd2);                     /* unrelated fd, same file+process */
        int pipefd[2]; xpipe(pipefd);
        pid_t c = fork();
        if (c == 0) {
            int fd = xopen(F, O_RDWR);
            int a = setlk(fd, F_WRLCK, SEEK_SET, 0, 10, 0, 0);
            char ch = a == 0 ? 'Y' : 'N';
            (void)!write(pipefd[1], &ch, 1);
            _exit(0);
        }
        close(pipefd[1]);
        char b = 0; (void)!read(pipefd[0], &b, 1);
        int st; waitpid(c, &st, 0);
        printf("P114 C3 %s\n", b == 'Y' ? "OK" : "BAD");
        close(fd1);
    }
    /* C4: SETLKW blocks, then wakes when the holder releases */
    {
        int pfd = xopen(F, O_RDWR);
        setlk(pfd, F_WRLCK, SEEK_SET, 0, 10, 0, 0);
        int pipefd[2]; xpipe(pipefd);
        pid_t c = fork();
        if (c == 0) {
            close(pipefd[0]);
            int fd = xopen(F, O_RDWR);
            int a = setlk(fd, F_WRLCK, SEEK_SET, 0, 10, 1, 0);   /* blocks */
            char ch = a == 0 ? 'K' : 'X';
            (void)!write(pipefd[1], &ch, 1);
            _exit(0);
        }
        close(pipefd[1]);
        ms(400);
        char b = 0;
        int fl = fcntl(pipefd[0], F_GETFL);
        fcntl(pipefd[0], F_SETFL, fl | O_NONBLOCK);
        ssize_t early = read(pipefd[0], &b, 1);         /* must be empty while held */
        setlk(pfd, F_UNLCK, SEEK_SET, 0, 10, 0, 0);
        fcntl(pipefd[0], F_SETFL, fl);
        char b2 = 0; (void)!read(pipefd[0], &b2, 1);
        int st; waitpid(c, &st, 0);
        printf("P114 C4 %s\n", (early <= 0 && b2 == 'K') ? "OK" : "BAD");
        close(pfd);
    }
    /* C5: deadlock -> EDEADLK */
    {
        int pfd = xopen(F, O_RDWR);
        setlk(pfd, F_WRLCK, SEEK_SET, 0, 10, 0, 0);
        int ready[2], go[2]; xpipe(ready); xpipe(go);
        pid_t c = fork();
        if (c == 0) {
            int fd = xopen(F, O_RDWR);
            setlk(fd, F_WRLCK, SEEK_SET, 10, 10, 0, 0);
            (void)!write(ready[1], "R", 1);
            char g; (void)!read(go[0], &g, 1);
            printf("P114 C5 CGO\n");
            setlk(fd, F_WRLCK, SEEK_SET, 0, 10, 1, 0);  /* blocks on parent */
            _exit(0);
        }
        char r; (void)!read(ready[0], &r, 1);
        printf("P114 C5 S1\n");
        (void)!write(go[1], "G", 1);
        printf("P114 C5 S2\n");
        ms(300);                                        /* child is blocked now */
        printf("P114 C5 S3\n");
        errno = 0;
        int a = setlk(pfd, F_WRLCK, SEEK_SET, 10, 10, 1, 0);
        int e = errno;
        printf("P114 C5 S4 rc=%d errno=%d\n", a, e);
        setlk(pfd, F_UNLCK, SEEK_SET, 0, 10, 0, 0);     /* release child */
        int st; waitpid(c, &st, 0);
        printf("P114 C5 %s (rc=%d errno=%d)\n", (a == -1 && e == EDEADLK) ? "OK" : "BAD", a, e);
        close(pfd);
    }
    /* C6: OFD locks conflict across descriptions, even same-process */
    {
        int fd1 = xopen(F, O_RDWR);
        int fd2 = xopen(F, O_RDWR);
        int a = setlk(fd1, F_WRLCK, SEEK_SET, 0, 10, 0, 1);
        errno = 0;
        int b = setlk(fd2, F_WRLCK, SEEK_SET, 0, 10, 0, 1);
        int e = errno;
        struct flock g;
        int r = getlk(fd2, F_WRLCK, 0, 10, &g, 1);
        int good = a == 0 && b == -1 && (e == EAGAIN || e == EACCES) &&
                   r == 0 && g.l_type == F_WRLCK && g.l_pid == getpid();
        /* POSIX lock via fd2 also conflicts with the OFD lock on fd1 */
        int c2 = setlk(fd2, F_WRLCK, SEEK_SET, 0, 10, 0, 0);
        good = good && c2 == -1;
        printf("P114 C6 %s\n", good ? "OK" : "BAD");
        close(fd1); close(fd2);
    }
    printf("P114 DONE\n");
    return 0;
}
