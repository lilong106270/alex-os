/* o228 acceptance probe: the o120 long-tail pair - PATH_MAX-wide
 * paths and FIFO blocking-open rendezvous.
 *
 * Path phase: builds a 234-level directory tree (16-char components,
 * absolute path ~3984 chars) by relative mkdir+chdir, then exercises
 * the ABSOLUTE form end to end: create/write/read/stat/rename/
 * symlink+readlink/unlink, getcwd exactness, and execve of a copy of
 * this binary from the deep directory. Over-limit forms must fail
 * ENAMETOOLONG (36): total >4096, and a single component >255.
 *
 * FIFO phase: blocking open rendezvous in both orders (the peer's
 * arrival is what unblocks; a non-blocking open would fall through
 * to an EOF read or an EPIPE write and fail the check), O_WRONLY|
 * O_NONBLOCK with no reader is ENXIO, a nonblocking reader opens
 * freely and reads EOF on the empty FIFO, write with no reader is
 * EPIPE under SIG_IGN, and poll must not report POLLOUT on a full
 * pipe (the lx_fd_writable fix).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

static int fails = 0;
static void verdict(const char *name, int ok, int got){
    printf("P228 %s: %s (errno=%d)\n", name, ok ? "PASS" : "FAIL", got);
    fflush(stdout);
    if(!ok) fails++;
}

#define LEVELS 234
static char absdir[4200];
static char absleaf[4256];

static void comp_of(int i, char out[17]){
    /* exactly 16 chars: 'd' + 3 digits + 12 x */
    snprintf(out, 17, "d%03dxxxxxxxxxxxx", i);
}

static int build_tree(void){
    if(mkdir("/p228w", 0755) != 0 && errno != EEXIST) return -1;
    if(chdir("/p228w") != 0) return -1;
    strcpy(absdir, "/p228w");
    for(int i = 0; i < LEVELS; i++){
        char c[17]; comp_of(i, c);
        if(mkdir(c, 0755) != 0) return -1;
        if(chdir(c) != 0) return -1;
        strcat(absdir, "/");
        strcat(absdir, c);
    }
    return 0;
}

static int copy_self(const char *dst){
    int in = open("/p228", O_RDONLY);
    if(in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if(out < 0){ close(in); return -1; }
    char buf[8192]; ssize_t n;
    while((n = read(in, buf, sizeof buf)) > 0){
        ssize_t off = 0;
        while(off < n){ ssize_t w = write(out, buf + off, n - off); if(w <= 0){ close(in); close(out); return -1; } off += w; }
    }
    close(in);
    if(close(out) != 0) return -1;
    chmod(dst, 0755);
    return 0;
}

int main(void){
    if(getenv("P228_EXECED")){
        printf("P228 EXEC-DEEP: PASS (errno=0)\n");
        fflush(stdout);
        return 42;
    }

    /* ---------- path phase ---------- */
    if(build_tree() != 0){ verdict("BUILD-TREE", 0, errno); printf("P228 DONE fails=%d\n", fails + 1); return 1; }
    verdict("BUILD-TREE", 1, 0);

    /* leaf created via the cwd-relative short form */
    int fd = open("leaf", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if(fd >= 0){ if(write(fd, "z", 1) != 1){ /* fallthrough */ } close(fd); }
    verdict("LEAF-REL-CREATE", fd >= 0, fd < 0 ? errno : 0);

    snprintf(absleaf, sizeof absleaf, "%s/leaf", absdir);

    fd = open(absleaf, O_RDONLY);
    char one = 0; ssize_t rn = (fd >= 0) ? read(fd, &one, 1) : -1;
    if(fd >= 0) close(fd);
    verdict("PATH-ABS-OPEN", fd >= 0 && rn == 1 && one == 'z', fd < 0 ? errno : 0);

    struct stat st;
    int src = stat(absleaf, &st);
    verdict("PATH-ABS-STAT", src == 0 && st.st_size == 1, src != 0 ? errno : 0);

    char absleaf2[4256];
    snprintf(absleaf2, sizeof absleaf2, "%s/leaf2", absdir);
    int rrc = rename(absleaf, absleaf2);
    struct stat st2;
    verdict("PATH-ABS-RENAME", rrc == 0 && stat(absleaf2, &st2) == 0, rrc != 0 ? errno : 0);

    char abslnk[4256];
    snprintf(abslnk, sizeof abslnk, "%s/lnk", absdir);
    int slc = symlink("leaf2", abslnk);
    char tb[64]; ssize_t tl = (slc == 0) ? readlink(abslnk, tb, sizeof tb - 1) : -1;
    if(tl > 0) tb[tl] = 0;
    verdict("PATH-READLINK", slc == 0 && tl == 5 && strcmp(tb, "leaf2") == 0, slc != 0 ? errno : 0);

    char cwd[4200];
    char *gc = getcwd(cwd, sizeof cwd);
    verdict("PATH-GETCWD-EXACT", gc && strcmp(cwd, absdir) == 0, gc ? 0 : errno);

    /* exec a copy of ourselves out of the deep directory */
    char absx[4256];
    snprintf(absx, sizeof absx, "%s/x", absdir);
    int cok = copy_self(absx);
    verdict("PATH-ABS-CREATE-COPY", cok == 0, cok != 0 ? errno : 0);
    if(cok == 0){
        pid_t pid = fork();
        if(pid == 0){
            setenv("P228_EXECED", "1", 1);
            execl(absx, "x", (char *)0);
            _exit(127);
        }
        int wst = 0; waitpid(pid, &wst, 0);
        verdict("PATH-EXEC-WAIT", WIFEXITED(wst) && WEXITSTATUS(wst) == 42, WIFEXITED(wst) ? WEXITSTATUS(wst) : -1);
    }

    int ulc = unlink(absleaf2);
    verdict("PATH-ABS-UNLINK", ulc == 0 && stat(absleaf2, &st2) != 0 && errno == ENOENT, ulc != 0 ? errno : 0);

    /* over PATH_MAX in total: 250 components (~4256 chars), never created */
    {
        char big[4400]; strcpy(big, "/p228w");
        for(int i = 0; i < 250; i++){ char c[17]; comp_of(i, c); strcat(big, "/"); strcat(big, c); }
        errno = 0; int rc = stat(big, &st);
        verdict("PATH-TOOLONG", rc != 0 && errno == ENAMETOOLONG, errno);
    }
    /* a single component over NAME_MAX */
    {
        char big[512]; strcpy(big, "/p228w/");
        size_t l = strlen(big); for(int i = 0; i < 300; i++) big[l++] = 'x'; big[l] = 0;
        errno = 0; int rc = open(big, O_RDONLY);
        verdict("PATH-COMP-TOOLONG", rc < 0 && errno == ENAMETOOLONG, errno);
    }

    if(chdir("/") != 0){ /* leave the deep tree */ }

    /* ---------- FIFO phase ---------- */
    if(mkdir("/p228f", 0755) != 0 && errno != EEXIST){ verdict("FIFO-DIR", 0, errno); printf("P228 DONE fails=%d\n", fails); return 1; }
    const char *F = "/p228f/f1";
    unlink(F);
    int mk = mkfifo(F, 0600);
    verdict("FIFO-MKFIFO", mk == 0, mk != 0 ? errno : 0);

    /* reader blocks first; parent's writer open + write releases it */
    {
        pid_t pid = fork();
        if(pid == 0){
            int r = open(F, O_RDONLY);
            if(r < 0) _exit(11);
            char b[4] = {0, 0, 0, 0};
            ssize_t n = read(r, b, 3);
            if(n == 3 && memcmp(b, "abc", 3) == 0){ printf("P228 FIFO-RDV-READER: PASS (errno=0)\n"); fflush(stdout); _exit(0); }
            _exit(12);
        }
        sleep(1);
        int w = open(F, O_WRONLY);
        int ok = (w >= 0 && write(w, "abc", 3) == 3);
        if(w >= 0) close(w);
        int wst = 0; waitpid(pid, &wst, 0);
        verdict("FIFO-RDV-READER-PARENT", ok && WIFEXITED(wst) && WEXITSTATUS(wst) == 0, ok ? 0 : errno);
    }
    /* writer blocks first; parent's reader open releases it */
    {
        pid_t pid = fork();
        if(pid == 0){
            int w = open(F, O_WRONLY);
            if(w < 0) _exit(11);
            if(write(w, "xyz", 3) != 3) _exit(12);
            printf("P228 FIFO-RDV-WRITER: PASS (errno=0)\n"); fflush(stdout);
            _exit(0);
        }
        sleep(1);
        int r = open(F, O_RDONLY);
        char b[4] = {0, 0, 0, 0};
        ssize_t n = (r >= 0) ? read(r, b, 3) : -1;
        if(r >= 0) close(r);
        int wst = 0; waitpid(pid, &wst, 0);
        verdict("FIFO-RDV-WRITER-PARENT", n == 3 && memcmp(b, "xyz", 3) == 0 && WIFEXITED(wst) && WEXITSTATUS(wst) == 0, n < 0 ? errno : 0);
    }
    /* ENXIO: nonblocking writer with no reader */
    {
        errno = 0;
        int w = open(F, O_WRONLY | O_NONBLOCK);
        verdict("FIFO-ENXIO", w < 0 && errno == ENXIO, errno);
        if(w >= 0) close(w);
    }
    /* nonblocking reader opens freely; empty read is EOF while no writer */
    {
        int r = open(F, O_RDONLY | O_NONBLOCK);
        char b[4]; ssize_t n = (r >= 0) ? read(r, b, 1) : -1;
        verdict("FIFO-NBREAD-EOF", r >= 0 && n == 0, r < 0 ? errno : 0);
        if(r >= 0) close(r);
    }
    /* EPIPE: reader gone, write under SIG_IGN */
    {
        signal(SIGPIPE, SIG_IGN);
        int r = open(F, O_RDONLY | O_NONBLOCK);
        int w = (r >= 0) ? open(F, O_WRONLY) : -1;
        if(r >= 0) close(r);
        errno = 0;
        ssize_t n = (w >= 0) ? write(w, "x", 1) : -2;
        verdict("FIFO-EPIPE", n < 0 && errno == EPIPE, errno);
        if(w >= 0) close(w);
    }
    /* poll: a full pipe must not report POLLOUT; after a drain it must */
    {
        int r = open(F, O_RDONLY | O_NONBLOCK);
        int w = (r >= 0) ? open(F, O_WRONLY | O_NONBLOCK) : -1;
        int filled = 0;
        if(w >= 0){
            static char kb[1024]; memset(kb, 'k', sizeof kb);
            for(int i = 0; i < 80; i++){ ssize_t n = write(w, kb, sizeof kb); if(n <= 0) break; filled += (int)n; }
        }
        struct pollfd pfd; pfd.fd = w; pfd.events = POLLOUT; pfd.revents = 0;
        int pr1 = (w >= 0) ? poll(&pfd, 1, 0) : -1;
        int full_ok = (filled >= 65536) && pr1 >= 0 && !(pfd.revents & POLLOUT);
        static char drain[65536];
        ssize_t dn = (r >= 0) ? read(r, drain, sizeof drain) : -1;
        pfd.revents = 0;
        int pr2 = (w >= 0) ? poll(&pfd, 1, 0) : -1;
        int drain_ok = dn > 0 && pr2 >= 0 && (pfd.revents & POLLOUT);
        verdict("FIFO-POLL-FULL", full_ok, filled);
        verdict("FIFO-POLL-DRAINED", drain_ok, (int)dn);
        if(w >= 0) close(w);
        if(r >= 0) close(r);
    }

    printf("P228 DONE fails=%d\n", fails);
    fflush(stdout);
    return fails ? 1 : 0;
}
