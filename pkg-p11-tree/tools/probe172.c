/* probe172 - o144: UTS namespace semantics.
   Prints "P172 <name> PASS|FAIL" lines, then "P172 DONE".
   Guest expectations that deliberately differ from a privileged
   host (unimplemented namespaces -> EINVAL) are marked: on the
   host baseline those two lines are expected to diverge. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <sys/syscall.h>

static int fails;
static void chk(const char *name, int ok) {
    printf("P172 %s %s\n", name, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!ok) fails++;
}
static void myname(char *buf) {
    struct utsname u;
    uname(&u);
    strcpy(buf, u.nodename);
}
static int name_is(const char *want) {
    char b[128];
    myname(b);
    return strcmp(b, want) == 0;
}

/* --- clone3 child: entered via the asm stub on a fresh stack,
       may only make raw syscalls and must never return. --- */
__attribute__((used)) void clone3_child_main(void) {
    struct utsname u;
    long r = syscall(SYS_uname, &u);
    if (r != 0) syscall(SYS_exit_group, 41);
    if (strcmp(u.nodename, "host-a") != 0) syscall(SYS_exit_group, 42);   /* copy semantics */
    if (syscall(SYS_sethostname, "host-d", 6) != 0) syscall(SYS_exit_group, 43);
    if (syscall(SYS_uname, &u) != 0) syscall(SYS_exit_group, 44);
    if (strcmp(u.nodename, "host-d") != 0) syscall(SYS_exit_group, 45);
    syscall(SYS_exit_group, 0);
}

struct clone_args {
    unsigned long long flags, pidfd, child_tid, parent_tid, exit_signal;
    unsigned long long stack, stack_size, tls, set_tid, set_tid_size, cgroup;
};
static char c3stack[65536];
static long raw_clone3(struct clone_args *a, unsigned long sz) {
    long ret;
    __asm__ volatile(
        "syscall\n\t"
        "test %%rax, %%rax\n\t"
        "jnz 1f\n\t"
        "call clone3_child_main\n\t"
        "1:"
        : "=a"(ret)
        : "a"(435L), "D"(a), "S"(sz)
        : "rcx", "r11", "memory");
    return ret;
}

/* --- legacy clone() child (musl wrapper supplies the trampoline) --- */
static int clone_child_fn(void *arg) {
    (void)arg;
    if (!name_is("host-a")) _exit(52);          /* starts from a copy of the parent's name */
    if (sethostname("host-c", 6) != 0) _exit(53);
    if (!name_is("host-c")) _exit(54);
    _exit(0);
}
static char clstack[65536];

int main(void) {
    char buf[256];

    /* t1: sethostname now works and uname reflects it */
    chk("sethostname-ok", sethostname("host-a", 6) == 0 && name_is("host-a"));

    /* t2: /proc/sys/kernel/hostname reflects the caller's ns */
    {
        FILE *f = fopen("/proc/sys/kernel/hostname", "r");
        int ok = 0;
        if (f) {
            if (fgets(buf, sizeof buf, f)) ok = strcmp(buf, "host-a\n") == 0;
            fclose(f);
        }
        chk("proc-hostname", ok);
    }

    /* t3: fork inherits; unshare isolates */
    {
        int pfd[2];
        pipe(pfd);
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]);
            chk("child-inherit", name_is("host-a"));
            chk("child-unshare", unshare(CLONE_NEWUTS) == 0);
            chk("child-copy-on-unshare", name_is("host-a"));
            sethostname("host-b", 6);
            chk("child-renamed", name_is("host-b"));
            if (write(pfd[1], "B", 1) != 1) _exit(1);
            _exit(0);
        }
        close(pfd[1]);
        char c = 0;
        int rd = read(pfd[0], &c, 1);
        close(pfd[0]);
        int st = 0;
        waitpid(pid, &st, 0);
        chk("parent-sync", rd == 1 && c == 'B');
        chk("parent-unaffected", name_is("host-a"));
    }

    /* t5: legacy clone(CLONE_NEWUTS) */
    {
        int pid = clone(clone_child_fn, clstack + sizeof clstack,
                        CLONE_NEWUTS | SIGCHLD, 0);
        int ok = pid > 0;
        if (ok) {
            int st = 0;
            waitpid(pid, &st, 0);
            ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
        }
        chk("clone-newuts", ok);
        chk("clone-parent-unaffected", name_is("host-a"));
    }

    /* t6: clone3(CLONE_NEWUTS) - was EINVAL before o144 */
    {
        struct clone_args a;
        memset(&a, 0, sizeof a);
        a.flags = CLONE_NEWUTS;
        a.exit_signal = SIGCHLD;
        a.stack = (unsigned long long) c3stack;
        a.stack_size = sizeof c3stack;
        long pid = raw_clone3(&a, sizeof a);
        int ok = pid > 0;
        if (ok) {
            int st = 0;
            waitpid((pid_t) pid, &st, 0);
            ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
        }
        chk("clone3-newuts", ok);
        chk("clone3-parent-unaffected", name_is("host-a"));
    }

    /* t12: without unshare the ns object is SHARED - a plain
       child's sethostname is visible to the parent (proves this
       is a shared object, not per-process strings) */
    {
        pid_t pid = fork();
        if (pid == 0) {
            sethostname("host-shared", 11);
            _exit(0);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        chk("shared-mutation-visible", name_is("host-shared"));
        sethostname("host-a", 6);   /* restore for the checks below */
    }

    /* guest-policy checks (diverge on a privileged host) */
    {
        struct clone_args a;
        memset(&a, 0, sizeof a);
        a.flags = CLONE_NEWNET;
        a.exit_signal = SIGCHLD;
        a.stack = (unsigned long long) c3stack;
        a.stack_size = sizeof c3stack;
        errno = 0;
        long pid = raw_clone3(&a, sizeof a);
        if (pid > 0) { int st = 0; waitpid((pid_t) pid, &st, 0); }
        chk("clone3-newnet-einval", pid == -22 || (pid == -1 && errno == EINVAL));   /* raw stub returns -errno, no libc translation */
    }
    errno = 0;
    chk("unshare-newnet-einval", unshare(CLONE_NEWNET) == -1 && errno == EINVAL);
    chk("unshare-zero", unshare(0) == 0);

    /* t10/t11: length limit and domainname */
    {
        char longname[80];
        memset(longname, 'x', sizeof longname);
        errno = 0;
        chk("sethostname-toolong", sethostname(longname, 65) == -1 && errno == EINVAL);
    }
    {
        struct utsname u;
        int ok = setdomainname("dom-a", 5) == 0;
        uname(&u);
        chk("domainname", ok && strcmp(u.domainname, "dom-a") == 0);
    }

    printf("P172-FAILS: %d\n", fails);
    printf("P172 DONE\n");
    return 0;
}
