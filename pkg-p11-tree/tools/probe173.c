/* probe173 - o145: mount namespace (bind tables) semantics.
   Prints "P173 <name> PASS|FAIL" lines, then "P173 DONE".
   Two checks encode guest policy that diverges from a
   privileged host (tmpfs has no backend -> EINVAL); on the
   host baseline those are expected to diverge. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/syscall.h>

static int fails;
static void chk(const char *name, int ok) {
    printf("P173 %s %s\n", name, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!ok) fails++;
}
static int write_file(const char *path, const char *data) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int n = write(fd, data, strlen(data));
    close(fd);
    return n == (int) strlen(data) ? 0 : -1;
}
static int read_is(const char *path, const char *want) {
    char b[64];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    int n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n < 0) return 0;
    b[n] = 0;
    return strcmp(b, want) == 0;
}

/* clone(NEWNS) child: reports two result bytes over a pipe. */
static int cpfd[2];
static int clone_child_fn(void *arg) {
    (void) arg;
    char r[2];
    r[0] = read_is("/o145b/f", "A") ? '1' : '0';                    /* inherits a copy of the parent's table */
    int m = mount("/o145a", "/o145c", 0, MS_BIND, 0);
    r[1] = (m == 0 && read_is("/o145c/f", "A")) ? '1' : '0';        /* its own bind works in its copy */
    if (write(cpfd[1], r, 2) != 2) _exit(90);
    _exit(0);
}
static char clstack[65536];

int main(void) {
    mkdir("/o145a", 0755);
    mkdir("/o145b", 0755);
    mkdir("/o145c", 0755);
    mkdir("/o145p", 0755);
    mkdir("/img", 0755);
    mkdir("/img/.old", 0755);
    write_file("/o145a/f", "A");
    write_file("/img/hello.txt", "HI");

    /* 1-2: bind works and is a real bind (same backing) */
    chk("bind-ok", mount("/o145a", "/o145b", 0, MS_BIND, 0) == 0);
    chk("bind-read", read_is("/o145b/f", "A"));
    write_file("/o145b/g", "G");
    chk("bind-write-shared", read_is("/o145a/g", "G"));

    /* 3: plain fork shares the table object */
    {
        pid_t pid = fork();
        if (pid == 0) _exit(read_is("/o145b/f", "A") ? 0 : 61);
        int st = 0; waitpid(pid, &st, 0);
        chk("fork-shares", WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }

    /* 4: unshare detaches; umount in the child leaves the parent intact */
    {
        int pfd[2]; pipe(pfd);
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]);
            chk("child-unshare-newns", unshare(CLONE_NEWNS) == 0);
            chk("child-umount", umount2("/o145b", 0) == 0);
            errno = 0;
            int fd = open("/o145b/f", O_RDONLY);
            chk("child-view-gone", fd < 0 && errno == ENOENT);
            if (fd >= 0) close(fd);
            if (write(pfd[1], "B", 1) != 1) _exit(1);
            _exit(0);
        }
        close(pfd[1]);
        char c = 0; int rd = read(pfd[0], &c, 1); close(pfd[0]);
        int st = 0; waitpid(pid, &st, 0);
        chk("unshare-sync", rd == 1 && c == 'B');
        chk("parent-bind-intact", read_is("/o145b/f", "A"));
    }

    /* 5: clone(CLONE_NEWNS) gets a copy; its own binds stay invisible */
    {
        pipe(cpfd);
        int pid = clone(clone_child_fn, clstack + sizeof clstack,
                        CLONE_NEWNS | SIGCHLD, 0);
        int ok = pid > 0;
        char r[2] = { 0, 0 };
        if (ok) {
            close(cpfd[1]);
            int got = 0;
            while (got < 2) {
                int n = read(cpfd[0], r + got, 2 - got);
                if (n <= 0) break;
                got += n;
            }
            close(cpfd[0]);
            int st = 0; waitpid(pid, &st, 0);
            ok = got == 2 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
        }
        chk("clone-newns-copy", ok && r[0] == '1');
        chk("clone-own-bind", ok && r[1] == '1');
        errno = 0;
        int fd = open("/o145c/f", O_RDONLY);
        chk("parent-cant-see-clone-bind", fd < 0 && errno == ENOENT);
        if (fd >= 0) close(fd);
    }

    /* 6-9: policy surface */
    chk("propagation-ok", mount(0, "/", 0, MS_REC | MS_PRIVATE, 0) == 0);
    chk("proc-mount-ok", mount("proc", "/o145p", "proc", 0, 0) == 0);
    errno = 0;
    chk("tmpfs-einval", mount("tmpfs", "/o145p", "tmpfs", 0, 0) == -1 && errno == EINVAL);
    errno = 0;
    chk("umount-notmounted-einval", umount2("/o145a", 0) == -1 && errno == EINVAL);

    /* 10: /proc/mounts lists the reader's binds */
    {
        FILE *f = fopen("/proc/mounts", "r");
        char all[2048]; int n = 0;
        if (f) { n = fread(all, 1, sizeof all - 1, f); fclose(f); }
        all[n] = 0;
        chk("mounts-listed", n > 0 && strstr(all, "/o145b") != 0);
    }

    /* 11: pivot_root inside an unshared child */
    {
        pid_t pid = fork();
        if (pid == 0) {
            unshare(CLONE_NEWNS);
            errno = 0;
            chk("pivot-bad-putold", syscall(SYS_pivot_root, "/img", "/elsewhere") == -1 && errno == EINVAL);
            chk("pivot-ok", syscall(SYS_pivot_root, "/img", "/img/.old") == 0);
            chk("pivot-newroot", read_is("/hello.txt", "HI"));
            errno = 0;
            int fd = open("/o145a/f", O_RDONLY);
            chk("pivot-oldroot-gone", fd < 0 && errno == ENOENT);
            if (fd >= 0) close(fd);
            _exit(0);
        }
        int st = 0; waitpid(pid, &st, 0);
        chk("pivot-parent-root-intact", read_is("/o145a/f", "A"));
    }

    /* cleanup (best effort) */
    umount2("/o145b", 0);
    unlink("/o145a/f"); unlink("/o145a/g");
    unlink("/img/hello.txt");
    rmdir("/img/.old"); rmdir("/img");
    rmdir("/o145a"); rmdir("/o145b"); rmdir("/o145c"); rmdir("/o145p");

    printf("P173-FAILS: %d\n", fails);
    printf("P173 DONE\n");
    return 0;
}
