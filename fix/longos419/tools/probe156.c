/* probe156 (o126): clone3 (435) acceptance. Raw clone3 in the
 * shapes real callers use: fork-like (glibc fallback-free fork),
 * glibc posix_spawn shape (VM|VFORK|CLEAR_SIGHAND + own stack),
 * pthread shape (THREAD|VM|SIGHAND|SETTLS|SETTID|CLEARTID on an
 * mmap stack), plus the clone3-only validation surface (size,
 * stack pairing, exit_signal). Compile -fno-stack-protector: the
 * thread child runs on a hand-made TLS block. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/syscall.h>

#ifndef CLONE_CLEAR_SIGHAND
#define CLONE_CLEAR_SIGHAND 0x100000000ULL
#endif
#ifndef CLONE_PIDFD
#define CLONE_PIDFD 0x1000
#endif

struct cargs {
    uint64_t flags, pidfd, child_tid, parent_tid, exit_signal;
    uint64_t stack, stack_size, tls, set_tid, set_tid_size, cgroup;
};

static int fails;
static void ckr(int cond, const char *what){
    printf("%s: %s\n", cond ? "ok" : "FAIL", what);
    if(!cond) fails++;
    fflush(stdout);
}

static long clone3_sys(struct cargs *a, size_t sz){ return syscall(435, a, sz); }

/* ---- asm trampoline for children that get their own stack ----
 * Before the syscall the C side plants arg/fn at the top of the
 * child stack and shrinks stack_size by 16, so the child starts
 * with [rsp]=arg, [rsp+8]=fn. Child: fn(arg), then exit via
 * g_exit_nr (60 for a thread, 231 for a spawned process child).
 * With stack==0 the child is a plain fork child and returns 0. */
long g_exit_nr = 231;   /* non-static: referenced by name from the naked asm below */
__attribute__((naked)) static long clone3_raw(struct cargs *a, size_t sz){
    (void)a; (void)sz;
    __asm__ volatile(
        "push %%rbx\n\t"
        "mov %%rdi, %%rbx\n\t"
        "mov $435, %%eax\n\t"
        "syscall\n\t"
        "test %%rax, %%rax\n\t"
        "jnz 1f\n\t"
        "cmpq $0, 40(%%rbx)\n\t"
        "je 2f\n\t"
        "mov (%%rsp), %%rdi\n\t"
        "mov 8(%%rsp), %%rax\n\t"
        "add $16, %%rsp\n\t"
        "call *%%rax\n\t"
        "mov %%rax, %%rdi\n\t"
        "mov g_exit_nr(%%rip), %%rax\n\t"
        "syscall\n\t"
        "ud2\n\t"
        "2:\n\t"
        "1: pop %%rbx\n\t"
        "ret\n\t"
        ::: "memory");
    __builtin_unreachable();
}

static long clone3_spawn(struct cargs *a, size_t sz, void *fn, void *arg, long exit_nr){
    struct cargs b = *a;
    if(b.stack){
        uint64_t top = b.stack + b.stack_size;
        ((uint64_t *)top)[-2] = (uint64_t)arg;
        ((uint64_t *)top)[-1] = (uint64_t)fn;
        b.stack_size -= 16;
        g_exit_nr = exit_nr;
    }
    return clone3_raw(&b, sz);
}

/* ---------------- fork-like tests (stack == 0) ---------------- */

static void t_fork_basic(void){
    int p[2]; pipe(p);
    struct cargs a; memset(&a, 0, sizeof a);
    a.exit_signal = SIGCHLD;
    long r = clone3_sys(&a, 88);
    if(r == 0){ char c = 'K'; if(write(p[1], &c, 1) < 0){} _exit(42); }
    ckr(r > 0, "fork-like clone3 returns child pid");
    char c = 0; ssize_t n = read(p[0], &c, 1);
    ckr(n == 1 && c == 'K', "fork child wrote to inherited pipe");
    int st; pid_t w = waitpid((pid_t)r, &st, 0);
    ckr(w == (pid_t)r && WIFEXITED(st) && WEXITSTATUS(st) == 42, "fork child exit status 42");
    close(p[0]); close(p[1]);
}

static void t_settid_fork(void){
    static volatile int ptid_buf, ctid_buf;
    int p[2]; pipe(p);
    ptid_buf = -1; ctid_buf = -1;
    struct cargs a; memset(&a, 0, sizeof a);
    a.flags = CLONE_PARENT_SETTID | CLONE_CHILD_SETTID;
    a.parent_tid = (uint64_t)&ptid_buf;
    a.child_tid = (uint64_t)&ctid_buf;
    a.exit_signal = SIGCHLD;
    long r = clone3_sys(&a, 88);
    if(r == 0){
        char v = (ctid_buf == (int)getpid()) ? 'Y' : 'N';
        if(write(p[1], &v, 1) < 0){}
        _exit(0);
    }
    ckr(r > 0, "settid fork clone3 ok");
    ckr(ptid_buf == (int)r, "PARENT_SETTID wrote child pid in parent");
    char v = 0; ssize_t n = read(p[0], &v, 1);
    ckr(n == 1 && v == 'Y', "CHILD_SETTID wrote child pid in child");
    int st; waitpid((pid_t)r, &st, 0);
    close(p[0]); close(p[1]);
}

static void sighandler(int s){ (void)s; }

static void t_clear_sighand(void){
    signal(SIGUSR1, sighandler);
    int p[2]; pipe(p);
    for(int k = 0; k < 2; k++){
        struct cargs a; memset(&a, 0, sizeof a);
        a.flags = k ? CLONE_CLEAR_SIGHAND : 0;
        a.exit_signal = SIGCHLD;
        long r = clone3_sys(&a, 88);
        if(r == 0){
            struct sigaction sa; memset(&sa, 0, sizeof sa);
            sigaction(SIGUSR1, 0, &sa);
            char v = (sa.sa_handler == SIG_DFL) ? 'D' : (sa.sa_handler == sighandler) ? 'H' : '?';
            if(write(p[1], &v, 1) < 0){}
            _exit(0);
        }
        ckr(r > 0, k ? "clone3 CLEAR_SIGHAND child created" : "clone3 plain child created");
        char v = 0; ssize_t n = read(p[0], &v, 1);
        ckr(n == 1 && v == (k ? 'D' : 'H'), k ? "CLEAR_SIGHAND: handler reset to DFL" : "no flag: handler inherited");
        int st; waitpid((pid_t)r, &st, 0);
    }
    close(p[0]); close(p[1]);
}

static void t_clone_parent(void){
    int p[2]; pipe(p);
    struct cargs a; memset(&a, 0, sizeof a);
    a.flags = CLONE_PARENT;
    a.exit_signal = SIGCHLD;
    errno = 0; long r = clone3_sys(&a, 88);
    if(r == 0){ int pp = (int)getppid(); if(write(p[1], &pp, sizeof pp) < 0){} _exit(0); }
    ckr(r > 0, "CLONE_PARENT child created");
    if(r <= 0){ printf("info: CLONE_PARENT errno=%d\n", errno); fflush(stdout); close(p[0]); close(p[1]); return; }
    int pp = 0; ssize_t n = read(p[0], &pp, sizeof pp);
    ckr(n == (ssize_t)sizeof pp && pp == (int)getppid(), "CLONE_PARENT: child ppid == my ppid");
    int st; errno = 0; pid_t w = waitpid((pid_t)r, &st, 0);
    ckr(w == -1 && errno == ECHILD, "CLONE_PARENT: not my child to wait");
    close(p[0]); close(p[1]);
}

/* ---------------- validation surface ---------------- */

static void t_validation(void){
    struct cargs a; memset(&a, 0, sizeof a);
    a.exit_signal = SIGCHLD;
    errno = 0; long r = clone3_sys(&a, 56);
    ckr(r == -1 && errno == EINVAL, "size 56 -> EINVAL");
    errno = 0; r = clone3_sys(&a, 8192);
    ckr(r == -1 && (errno == EINVAL || errno == E2BIG), "size 8192 -> EINVAL/E2BIG");
    struct cargs b; memset(&b, 0, sizeof b);
    b.exit_signal = 65;
    errno = 0; r = clone3_sys(&b, 88);
    ckr(r == -1 && errno == EINVAL, "exit_signal 65 -> EINVAL");
    memset(&b, 0, sizeof b); b.exit_signal = SIGCHLD; b.stack_size = 4096;
    errno = 0; r = clone3_sys(&b, 88);
    ckr(r == -1 && errno == EINVAL, "stack_size without stack -> EINVAL");
    memset(&b, 0, sizeof b); b.exit_signal = SIGCHLD; b.stack = 0x100000;
    errno = 0; r = clone3_sys(&b, 88);
    ckr(r == -1 && errno == EINVAL, "stack without stack_size -> EINVAL");
    /* oversized struct: zero tail accepted, nonzero tail EINVAL */
    static uint8_t big[128];
    memset(big, 0, sizeof big);
    struct cargs *ba = (struct cargs *)big;
    ba->exit_signal = SIGCHLD; ba->flags = CLONE_CHILD_CLEARTID;
    r = clone3_sys(ba, 96);
    if(r == 0) _exit(5);
    ckr(r > 0, "size 96 zero tail accepted");
    if(r > 0){ int st; waitpid((pid_t)r, &st, 0); ckr(WIFEXITED(st) && WEXITSTATUS(st) == 5, "size-96 child ran"); }
    big[95] = 1;
    errno = 0; r = clone3_sys(ba, 96);
    ckr(r == -1 && (errno == EINVAL || errno == E2BIG), "size 96 nonzero tail -> EINVAL/E2BIG");
    /* CLONE_PIDFD: informational (v1 boundary in the guest) */
    memset(&b, 0, sizeof b); b.exit_signal = SIGCHLD; b.flags = CLONE_PIDFD;
    static int pidfd_slot;
    b.pidfd = (uint64_t)&pidfd_slot;
    errno = 0; r = clone3_sys(&b, 88);
    if(r == 0) _exit(9);
    printf("info: CLONE_PIDFD rc=%ld errno=%d\n", r, errno); fflush(stdout);
    if(r > 0){ int st; waitpid((pid_t)r, &st, 0); }
}

/* ---------------- spawn shape (glibc posix_spawn) ---------------- */

static long spawn_fn(void *arg){
    int fd = *(int *)arg;
    char c = 'S';
    syscall(SYS_write, fd, &c, 1);
    return 0;
}

static void t_spawn_shape(void){
    int p[2]; pipe(p);
    void *stk = mmap(0, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ckr(stk != MAP_FAILED, "spawn stack mmap");
    struct cargs a; memset(&a, 0, sizeof a);
    a.flags = CLONE_VM | CLONE_VFORK | CLONE_CLEAR_SIGHAND;
    a.exit_signal = SIGCHLD;
    a.stack = (uint64_t)stk; a.stack_size = 65536;
    long r = clone3_spawn(&a, 88, (void *)spawn_fn, &p[1], 231);
    ckr(r > 0, "spawn-shape clone3 (VM|VFORK|stack) ok");
    if(r <= 0){ close(p[0]); close(p[1]); return; }
    char c = 0; ssize_t n = read(p[0], &c, 1);
    ckr(n == 1 && c == 'S', "spawn child ran fn on its own stack");
    int st; pid_t w = waitpid((pid_t)r, &st, 0);
    ckr(w == (pid_t)r && WIFEXITED(st) && WEXITSTATUS(st) == 0, "spawn child exit 0 reapable");
    close(p[0]); close(p[1]);
}

/* ---------------- thread shape (glibc pthread) ---------------- */

static volatile int thr_counter;
static volatile uint64_t thr_fs_val;
static volatile int thr_ctid;
static volatile int thr_ptid;
static volatile int thr_seen;

static long thr_fn(void *arg){
    (void)arg;
    thr_seen = thr_ctid;   /* CHILD_SETTID lands before the thread is released */
    uint64_t fs0;
    __asm__ volatile("mov %%fs:0, %0" : "=r"(fs0));
    thr_fs_val = fs0;
    for(int i = 0; i < 10000; i++) __sync_add_and_fetch((int *)&thr_counter, 1);
    return 0;
}

static void t_thread_shape(void){
    void *stk = mmap(0, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t *tlsblk = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    *(uint64_t *)tlsblk = (uint64_t)tlsblk;      /* TCB self pointer at %fs:0 */
    thr_counter = 0; thr_fs_val = 0; thr_ctid = 0; thr_ptid = -1;
    struct cargs a; memset(&a, 0, sizeof a);
    a.flags = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD
            | CLONE_SETTLS | CLONE_PARENT_SETTID | CLONE_CHILD_SETTID | CLONE_CHILD_CLEARTID;
    a.stack = (uint64_t)stk; a.stack_size = 1 << 20;
    a.tls = (uint64_t)tlsblk;
    a.parent_tid = (uint64_t)&thr_ptid;
    a.child_tid = (uint64_t)&thr_ctid;
    long r = clone3_spawn(&a, 88, (void *)thr_fn, 0, 60);
    ckr(r > 0, "thread-shape clone3 ok");
    if(r <= 0) return;
    ckr(thr_ptid == (int)r, "thread PARENT_SETTID == returned tid");
    /* join: kernel clears ctid at thread exit and futex-wakes it.
       Read once and wait on that value - looping on "ctid==0 means
       not started" deadlocks when a fast child already exited and
       cleared it back to 0 (first guest run hung exactly there). */
    for(;;){
        int v = *(volatile int *)&thr_ctid;
        if(v == 0) break;
        syscall(SYS_futex, (int *)&thr_ctid, 0 /*FUTEX_WAIT*/, v, 0);
    }
    ckr(thr_seen == (int)r, "thread CHILD_SETTID visible in child");
    ckr(thr_fs_val == (uint64_t)tlsblk, "thread SETTLS: %fs:0 == tls block");
    ckr(thr_counter == 10000, "thread shared counter == 10000");
}

int main(void){
    t_validation();
    t_fork_basic();
    t_settid_fork();
    t_clear_sighand();
    t_clone_parent();
    t_spawn_shape();
    t_thread_shape();
    printf("P156 %s (fails=%d)\n", fails ? "FAIL" : "PASS", fails);
    fflush(stdout);
    return fails ? 1 : 0;
}
