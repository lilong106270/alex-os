/* o133: file- and memfd-backed fresh PROT_NONE mmaps must be born in the
 * marker encoding (like anon since o128), not present+U+read-only:
 * user read/write must fault, both syscall directions must EFAULT, and
 * mprotect restore must show the backing content. SIGSEGV handler +
 * sigsetjmp pattern, as in probe159.
 * NOTE: the guest's SIGSEGV delivery nests at most 4 deep (flt->sigsp<4)
 * and a handler that escapes via siglongjmp never pops its slot, so one
 * process can survive at most 4 fault deliveries. Each mapping is
 * therefore tested in its own forked child (2 deliveries max per child);
 * the parent only aggregates exit statuses. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>

static sigjmp_buf jb;
static void segv(int sig, siginfo_t *si, void *uc){ (void)sig; (void)si; (void)uc; siglongjmp(jb, 1); }

static void install_handler(void){
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = segv; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
}

static int fails = 0;
#define T(name, cond) do { printf("P168 %s %s\n", name, (cond) ? "PASS" : "FAIL"); if (!(cond)) fails++; } while (0)

static int fault_read(volatile unsigned char *p){
    if (sigsetjmp(jb, 1) == 0) { (void)*p; return 0; }
    return 1;
}
static int fault_write(volatile unsigned char *p){
    if (sigsetjmp(jb, 1) == 0) { *p = 0xAA; return 0; }
    return 1;
}

static void test_one(const char *tag, volatile unsigned char *p, unsigned char pat){
    char n[64];
    snprintf(n, sizeof n, "%s-read-fault", tag); T(n, fault_read(p));
    snprintf(n, sizeof n, "%s-write-fault", tag); T(n, fault_write(p));
    int pf[2]; pipe(pf);
    errno = 0; long w = write(pf[1], (void*)p, 4);
    snprintf(n, sizeof n, "%s-syscall-read-efault", tag); T(n, w == -1 && errno == EFAULT);
    close(pf[0]); close(pf[1]);
    errno = 0; long g = syscall(96, (void*)p);
    snprintf(n, sizeof n, "%s-syscall-write-efault", tag); T(n, g == -1 && errno == EFAULT);
    int mr = mprotect((void*)p, 4096, PROT_READ);
    snprintf(n, sizeof n, "%s-mprotect-read", tag); T(n, mr == 0);
    snprintf(n, sizeof n, "%s-content", tag); T(n, p[0] == pat && p[100] == pat);
    pipe(pf); errno = 0; w = write(pf[1], (void*)p, 4);
    snprintf(n, sizeof n, "%s-ctl-syscall-read", tag); T(n, w == 4);
    close(pf[0]); close(pf[1]);
    mr = mprotect((void*)p, 4096, PROT_READ | PROT_WRITE);
    snprintf(n, sizeof n, "%s-mprotect-rw", tag); T(n, mr == 0);
    p[0] = 0x5A;
    snprintf(n, sizeof n, "%s-rw-back", tag); T(n, p[0] == 0x5A);
    munmap((void*)p, 4096);
}

static int make_file(const char *path, unsigned char pat){
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    unsigned char buf[4096]; memset(buf, pat, sizeof buf);
    if (write(fd, buf, sizeof buf) != (ssize_t)sizeof buf) return -1;
    return fd;
}

static int make_memfd(unsigned char pat){
    int fd = syscall(319, "p168m", 0);
    if (fd < 0) return -1;
    if (syscall(77, fd, 4096) != 0) return -1;
    unsigned char buf[4096]; memset(buf, pat, sizeof buf);
    if (write(fd, buf, sizeof buf) != (ssize_t)sizeof buf) return -1;
    return fd;
}

/* Returns child exit status (0 = all pass). Child reinstalls the handler
 * so it never depends on fork copying signal dispositions. */
static int run_child(const char *tag, int fd, int flags, unsigned char pat){
    pid_t pid = fork();
    if (pid == 0) {
        install_handler();
        void *p = mmap(NULL, 4096, PROT_NONE, flags, fd, 0);
        if (p == MAP_FAILED) { T("mmap", 0); fflush(stdout); _exit(1); }
        test_one(tag, p, pat);
        fflush(stdout);
        _exit(fails ? 1 : 0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    printf("P168 %s-child-died-sig%d\n", tag, WTERMSIG(st));
    return 1;
}

int main(void){
    int f1 = make_file("/p168f1", 0xC1);
    int f2 = make_file("/p168f2", 0xC2);
    int m1 = make_memfd(0xD1);
    int m2 = make_memfd(0xD2);
    if (f1 < 0 || f2 < 0 || m1 < 0 || m2 < 0) { printf("P168 SETUP-FAIL\n"); return 1; }

    int total = 0;
    total += run_child("file-shared", f1, MAP_SHARED, 0xC1);
    total += run_child("file-private", f2, MAP_PRIVATE, 0xC2);
    total += run_child("memfd-shared", m1, MAP_SHARED, 0xD1);
    total += run_child("memfd-private", m2, MAP_PRIVATE, 0xD2);

    printf("P168 DONE fails=%d\n", total);
    fflush(stdout);
    return 0;
}
