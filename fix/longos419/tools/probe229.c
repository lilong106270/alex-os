/* o229 acceptance probe: getrandom cryptographic hardening.
 *
 * Covers the Linux flag semantics of syscall 318 over the kernel
 * HMAC-DRBG (rng.c): pre-init GRND_NONBLOCK (EAGAIN, or the pool was
 * already seeded by boot activity - reported distinctly), EINVAL for
 * undefined flag bits (checked before len), len==0, GRND_INSECURE and
 * GRND_RANDOM service, distinct streams across calls / processes /
 * fork, /dev/urandom + /dev/random consistency, a >4096 single call,
 * and a 1 MiB sanity pass (byte-uniformity window + no repeated
 * 8-byte block in the first 4096 blocks). The statistics are a
 * soundness check only, NOT a cryptographic proof.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>

#ifndef SYS_getrandom
#define SYS_getrandom 318
#endif
#define GRND_RANDOM   0x1
#define GRND_NONBLOCK 0x2
#define GRND_INSECURE 0x4

static int fails;
static void verdict(const char *name, int ok) {
    printf("P229 %s: %s\n", name, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!ok) fails++;
}
static long gr(void *buf, unsigned len, unsigned flags) {
    return syscall(SYS_getrandom, buf, len, flags);
}
static int same(const unsigned char *a, const unsigned char *b, int n) {
    return memcmp(a, b, n) == 0;
}

int main(void) {
    unsigned char a[64], b[64], c[64];

    /* 1. NONBLOCK first, before anything can seed the pool via us.
     * Either EAGAIN (pool still uninitialized - the strict Linux
     * answer) or a full draw (boot activity seeded it first). */
    errno = 0;
    long r = gr(a, 32, GRND_NONBLOCK);
    if (r == -1 && errno == EAGAIN) {
        printf("P229 INFO nonblock-first=eagain\n");
        verdict("NONBLOCK-FIRST", 1);
    } else if (r == 32) {
        printf("P229 INFO nonblock-first=seeded\n");
        verdict("NONBLOCK-FIRST", 1);
    } else {
        printf("P229 INFO nonblock-first r=%ld errno=%d\n", r, errno);
        verdict("NONBLOCK-FIRST", 0);
    }

    /* 2. EINVAL: undefined flag bits, and flags checked before len. */
    errno = 0; r = gr(a, 32, 0x8);
    verdict("EINVAL-FLAG8", r == -1 && errno == EINVAL);
    errno = 0; r = gr(a, 32, 0x80000000u);
    verdict("EINVAL-FLAGHIGH", r == -1 && errno == EINVAL);
    errno = 0; r = gr(a, 0, 0x8);
    verdict("EINVAL-BEFORE-LEN0", r == -1 && errno == EINVAL);
    errno = 0; r = gr(a, 0, 0);
    verdict("LEN0", r == 0);

    /* 3. Basic service: consecutive draws differ. */
    memset(a, 0, sizeof a); memset(b, 0, sizeof b);
    long r1 = gr(a, 32, 0), r2 = gr(b, 32, 0);
    verdict("BASIC-DISTINCT", r1 == 32 && r2 == 32 && !same(a, b, 32));

    /* 4. INSECURE + RANDOM flags serve full, distinct draws. */
    memset(c, 0, sizeof c);
    long r3 = gr(c, 32, GRND_INSECURE);
    int ok_ins = (r3 == 32 && !same(c, a, 32) && !same(c, b, 32));
    memset(c, 0, sizeof c);
    long r4 = gr(c, 32, GRND_RANDOM);
    verdict("FLAG-INSECURE", ok_ins);
    verdict("FLAG-RANDOM", r4 == 32 && !same(c, a, 32) && !same(c, b, 32));

    /* 5. Cross-process + fork: child stream differs from the parent's
     * draws before and after the fork (kernel-side DRBG state cannot
     * be duplicated by fork). */
    unsigned char pre[32], post[32], childb[32];
    gr(pre, 32, 0);
    int pfd[2];
    if (pipe(pfd) != 0) { verdict("FORK-STREAM", 0); }
    else {
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]);
            unsigned char cb[32];
            gr(cb, 32, 0);
            if (write(pfd[1], cb, 32) < 0) { }
            _exit(0);
        }
        close(pfd[1]);
        int got = 0;
        while (got < 32) {
            int n = read(pfd[0], childb + got, 32 - got);
            if (n <= 0) break;
            got += n;
        }
        close(pfd[0]);
        int st; waitpid(pid, &st, 0);
        gr(post, 32, 0);
        verdict("FORK-STREAM", got == 32 && !same(childb, pre, 32) &&
                !same(childb, post, 32) && !same(pre, post, 32));
    }

    /* 6. /dev/urandom and /dev/random: same DRBG, full reads. */
    int fd = open("/dev/urandom", O_RDONLY);
    memset(c, 0, sizeof c);
    long n1 = fd >= 0 ? read(fd, c, 32) : -1;
    if (fd >= 0) close(fd);
    verdict("DEV-URANDOM", n1 == 32 && !same(c, a, 32) && !same(c, b, 32));
    fd = open("/dev/random", O_RDONLY);
    memset(c, 0, sizeof c);
    long n2 = fd >= 0 ? read(fd, c, 32) : -1;
    if (fd >= 0) close(fd);
    verdict("DEV-RANDOM", n2 == 32 && !same(c, a, 32));

    /* 7. One large call (100000 bytes) served whole. */
    unsigned char *big = malloc(100000);
    if (!big) { verdict("BIGLEN", 0); }
    else {
        long rb = gr(big, 100000, 0);
        verdict("BIGLEN", rb == 100000);
        free(big);
    }

    /* 8. Sanity statistics over 1 MiB: byte histogram inside a loose
     * window (expected 4096/value; bounds are +-17 sigma) and no
     * repeated 8-byte block among the first 4096 blocks. Soundness
     * check only - not a cryptographic proof. */
    const int TOTAL = 1 << 20;
    unsigned char *buf = malloc(TOTAL);
    if (!buf) { verdict("STATS-UNIFORM", 0); verdict("STATS-NOPERIOD", 0); }
    else {
        int filled = 0;
        while (filled < TOTAL) {
            long n = gr(buf + filled, 65536, 0);
            if (n <= 0) break;
            filled += (int)n;
        }
        if (filled != TOTAL) { verdict("STATS-UNIFORM", 0); verdict("STATS-NOPERIOD", 0); }
        else {
            static unsigned hist[256];
            for (int i = 0; i < TOTAL; i++) hist[buf[i]]++;
            int unif = 1;
            for (int i = 0; i < 256; i++)
                if (hist[i] < 3000 || hist[i] > 5600) unif = 0;
            verdict("STATS-UNIFORM", unif);
            int noper = 1;
            for (int i = 0; i < 4096 && noper; i++)
                for (int j = i + 1; j < 4096; j++)
                    if (!memcmp(buf + i * 8, buf + j * 8, 8)) { noper = 0; break; }
            verdict("STATS-NOPERIOD", noper);
        }
        free(buf);
    }

    printf("P229 DONE fails=%d\n", fails);
    fflush(stdout);
    return fails ? 1 : 0;
}
