/* o120perm equivalent probe for the assertion LTP creat07 cannot
 * reach in this guest: Linux refuses to open-for-write (including
 * creat and O_TRUNC) a file that is the running image of a live
 * process - ETXTBSY (26). creat07 itself TBROKs in its TST
 * checkpoint substrate (MAP_SHARED file-mapping coherence) before
 * the ETXTBSY assertion runs, so the semantic is verified here
 * directly against the same kernel path (LX open).
 *
 * Method: copy this very binary to /tmp/p227img, exec the copy as a
 * long-lived child (fork inherits lx_path, and execve refreshes it
 * to the copy's path), then probe write-opens from the parent. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>

static int fails = 0;
static void verdict(const char *name, int ok, int got){
    printf("P227 %s: %s (errno=%d)\n", name, ok ? "PASS" : "FAIL", got);
    fflush(stdout);
    if(!ok) fails++;
}

static int copy_self(const char *dst){
    int in = open("/p227", O_RDONLY);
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
    if(getenv("P227_CHILD")){
        for(;;) pause();
    }
    /* 0: our own running image is busy too */
    errno = 0;
    int fd = open("/p227", O_WRONLY);
    verdict("SELF-WRITEOPEN-ETXTBSY", fd < 0 && errno == ETXTBSY, errno);
    if(fd >= 0) close(fd);

    if(copy_self("/tmp/p227img") != 0){
        printf("P227 COPY: FAIL (errno=%d)\n", errno);
        printf("P227 DONE fails=99\n");
        return 1;
    }
    setenv("P227_CHILD", "1", 1);
    pid_t pid = fork();
    if(pid == 0){
        execl("/tmp/p227img", "p227img", (char *)0);
        _exit(127);
    }
    if(pid < 0){
        printf("P227 FORK: FAIL (errno=%d)\n", errno);
        printf("P227 DONE fails=98\n");
        return 1;
    }
    /* give the child a moment to exec */
    for(int i = 0; i < 50; i++){
        if(access("/tmp/p227img", X_OK) == 0) break;
        usleep(100000);
    }
    sleep(2);

    errno = 0;
    fd = open("/tmp/p227img", O_WRONLY);
    verdict("WRITEOPEN-ETXTBSY", fd < 0 && errno == ETXTBSY, errno);
    if(fd >= 0) close(fd);

    errno = 0;
    fd = open("/tmp/p227img", O_RDONLY);
    verdict("READOPEN-OK", fd >= 0, errno);
    if(fd >= 0) close(fd);

    errno = 0;
    fd = creat("/tmp/p227img", 0644);
    verdict("CREAT-ETXTBSY", fd < 0 && errno == ETXTBSY, errno);
    if(fd >= 0) close(fd);

    errno = 0;
    fd = open("/tmp/p227img", O_WRONLY | O_TRUNC);
    verdict("TRUNC-ETXTBSY", fd < 0 && errno == ETXTBSY, errno);
    if(fd >= 0) close(fd);

    kill(pid, SIGKILL);
    int st; waitpid(pid, &st, 0);

    errno = 0;
    fd = open("/tmp/p227img", O_WRONLY);
    verdict("AFTER-EXIT-WRITEOPEN-OK", fd >= 0, errno);
    if(fd >= 0) close(fd);

    printf("P227 DONE fails=%d\n", fails);
    fflush(stdout);
    return fails ? 1 : 0;
}
