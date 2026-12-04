/* mp101.c - o101 probe: two low-address (ET_EXEC, 0x400000 layout)
 * processes alive at once must not see each other's memory.
 * Each worker fills a 32 KiB stack buffer, a 64 KiB .bss array and a
 * 1 MiB heap block with a seed-derived pattern, then re-verifies all
 * three every 100 ms for ~3 s while a sibling does the same with a
 * different seed. Any cross-process aliasing of stack/bss/heap pages
 * shows up as a BAD* line. Modes:
 *   mp101 <seed> <tag>   one worker (the test runs two concurrently)
 *   mp101 fork           fork(); parent and child verify concurrently
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/wait.h>

static unsigned char bss_pat[65536];

static void fill(unsigned char *p, size_t n, unsigned seed)
{
    for (size_t i = 0; i < n; i++) p[i] = (unsigned char)(seed + i * 131u);
}
static int check(const unsigned char *p, size_t n, unsigned seed)
{
    for (size_t i = 0; i < n; i++)
        if (p[i] != (unsigned char)(seed + i * 131u)) return (int)i;
    return -1;
}
static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, 0);
}

static int worker(unsigned seed, const char *tag)
{
    unsigned char stackbuf[32768];
    fill(stackbuf, sizeof stackbuf, seed);
    fill(bss_pat, sizeof bss_pat, seed ^ 0x5A);
    unsigned char *heap = malloc(1 << 20);
    if (!heap) { printf("MP101 %s NOHEAP\n", tag); fflush(stdout); return 2; }
    fill(heap, 1 << 20, seed ^ 0xA5);
    for (int round = 0; round < 30; round++) {
        sleep_ms(100);
        int b = check(stackbuf, sizeof stackbuf, seed);
        if (b >= 0) { printf("MP101 %s BADSTACK %d\n", tag, b); fflush(stdout); return 1; }
        b = check(bss_pat, sizeof bss_pat, seed ^ 0x5A);
        if (b >= 0) { printf("MP101 %s BADBSS %d\n", tag, b); fflush(stdout); return 1; }
        b = check(heap, 1 << 20, seed ^ 0xA5);
        if (b >= 0) { printf("MP101 %s BADHEAP %d\n", tag, b); fflush(stdout); return 1; }
    }
    printf("MP101 %s OK\n", tag);
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "fork")) {
        pid_t k = fork();
        if (k == 0) _exit(worker(0x77, "CHILD"));
        int rc = worker(0x11, "PARENT");
        int st = 0;
        waitpid(k, &st, 0);
        int crc = WIFEXITED(st) ? WEXITSTATUS(st) : 9;
        printf("MP101 FORKVERDICT parent=%d child=%d\n", rc, crc);
        fflush(stdout);
        return rc || crc;
    }
    unsigned seed = argc >= 2 ? (unsigned)strtoul(argv[1], 0, 0) : 0x42;
    const char *tag = argc >= 3 ? argv[2] : "SOLO";
    return worker(seed, tag);
}
