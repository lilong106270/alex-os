/* probe174 - o146: container pilot launcher.
   Host-view process: forks; the child unshares UTS+mount ns,
   renames itself, self-binds the pilot rootfs /ctr, pivots
   into it and execs its /init. The parent then verifies from
   the host view: init exit status, the marker the container
   wrote, and that the host hostname is untouched. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <sys/syscall.h>

static int fails;
static void chk(const char *name, int ok) {
    printf("CTR %s %s\n", name, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!ok) fails++;
}

int main(void) {
    unlink("/ctr/marker");   /* no stale evidence */
    pid_t pid = fork();
    if (pid == 0) {
        if (unshare(CLONE_NEWUTS | CLONE_NEWNS) != 0) _exit(71);
        if (sethostname("box1", 4) != 0) _exit(72);
        if (mount("/ctr", "/ctr", 0, MS_BIND, 0) != 0) _exit(73);
        if (syscall(SYS_pivot_root, "/ctr", "/ctr/.old") != 0) _exit(74);
        char *argv[] = { "init", 0 };
        char *envp[] = { 0 };
        execve("/init", argv, envp);
        _exit(127);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    chk("init-exit", WIFEXITED(st) && WEXITSTATUS(st) == 0);

    char b[64];
    int fd = open("/ctr/marker", O_RDONLY);
    int n = fd >= 0 ? read(fd, b, sizeof b - 1) : -1;
    if (fd >= 0) close(fd);
    if (n < 0) n = 0;
    b[n] = 0;
    chk("marker", strcmp(b, "from-box1") == 0);

    struct utsname u;
    uname(&u);
    chk("host-hostname-intact", strcmp(u.nodename, "alexos") == 0);

    printf("CTR-FAILS: %d\n", fails);
    printf("CTR DONE\n");
    return 0;
}
