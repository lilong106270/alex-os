/* mmap copy-in integrity probe: children mmap libc.so privately and
   byte-compare every page against a sequential lseek+read of the
   same file. Reports mismatching page indices. Modes: seq|par.   */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>

static const char *PATH = "/system/lib64/libc.so";

static int check_child(void) {
    int fd = open(PATH, O_RDONLY);
    if (fd < 0) { printf("MC-OPENFAIL pid=%d\n", getpid()); fflush(stdout); return 2; }
    struct stat st;
    fstat(fd, &st);
    long size = st.st_size;
    char *base = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (base == MAP_FAILED) { printf("MC-MAPFAIL pid=%d\n", getpid()); fflush(stdout); return 2; }
    int fd2 = open(PATH, O_RDONLY);
    static char buf[4096];
    int bad = 0;
    long pages = (size + 4095) / 4096;
    for (long p = 0; p < pages; p++) {
        lseek(fd2, p * 4096, SEEK_SET);
        long want = size - p * 4096; if (want > 4096) want = 4096;
        long got = 0;
        while (got < want) {
            long r = read(fd2, buf + got, want - got);
            if (r <= 0) break;
            got += r;
        }
        long n = got; if (n > want) n = want;
        /* compare only file bytes; the page tail must be zero */
        if (memcmp(base + p * 4096, buf, n) != 0) {
            if (bad < 6) { printf("MC-BAD pid=%d page=%ld\n", getpid(), p); fflush(stdout); }
            bad++;
        } else {
            for (long i = n; i < 4096; i++) {
                if (base[p * 4096 + i] != 0) {
                    if (bad < 6) { printf("MC-BADTAIL pid=%d page=%ld\n", getpid(), p); fflush(stdout); }
                    bad++;
                    break;
                }
            }
        }
    }
    printf("MC-DONE pid=%d pages=%ld badpages=%d\n", getpid(), pages, bad);
    fflush(stdout);
    return bad ? 1 : 0;
}

int main(int argc, char **argv) {
    int par = argc > 1 && strcmp(argv[1], "par") == 0;
    int n = argc > 2 ? atoi(argv[2]) : 3;
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (par) {
            pid_t a = fork();
            if (a == 0) _exit(check_child());
            pid_t b = fork();
            if (b == 0) _exit(check_child());
            int sa = 0, sb = 0;
            waitpid(a, &sa, 0);
            waitpid(b, &sb, 0);
            printf("MC-PAIR %d sa=%x sb=%x\n", i, sa, sb);
            fflush(stdout);
            if (sa || sb) bad++;
        } else {
            pid_t a = fork();
            if (a == 0) _exit(check_child());
            int sa = 0;
            waitpid(a, &sa, 0);
            printf("MC-SINGLE %d sa=%x\n", i, sa);
            fflush(stdout);
            if (sa) bad++;
        }
    }
    printf("MC-ALL-DONE bad=%d\n", bad);
    fflush(stdout);
    return bad ? 1 : 0;
}
