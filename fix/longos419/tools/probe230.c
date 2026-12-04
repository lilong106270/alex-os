/* o230 acceptance probe: native-face getrandom (syscall 26, SDK
 * ax_getrandom) over the kernel HMAC-DRBG CSPRNG (rng.c, P7 long tail).
 *
 * The native ABI is getrandom(buf, len) -> len or -1 (no flags arg);
 * the old 4096 length cap and the private xorshift64* are gone.
 * Checks: basic draw, distinct streams, a 100000-byte single call
 * (the old cap), len==0, bad-range NULL buf, and a 1 MiB statistical
 * sanity pass (byte-uniformity window + no repeated 8-byte block in
 * the first 4096 blocks). The statistics are a soundness check only,
 * NOT a cryptographic proof.
 *
 * /dev/urandom and /dev/random are LX-only devices (the native open
 * path has no EP_NULL handling): the probe records the native open
 * result as INFO only, not a verdict.
 *
 * Build: tools/sdk/alexos-cc -o /tmp/p230bin tools/probe230.c
 * (maker hook copies /tmp/p230bin -> /p230; run from the kernel shell
 * as `run /p230` - a bare `/p230` is NOT a shell command and only
 * prints "command not found" to the screen, with zero serial trace).
 * Verdicts are the probe's own P230 lines on serial.
 */
#include <alexos.h>

static unsigned char big[1048576];
static unsigned char a[64], b[64], c[32];

static int fails;
static void verdict(const char *name, int ok) {
    ax_printf("P230 %s: %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) fails++;
}

static int all_zero(const unsigned char *p, unsigned n) {
    unsigned i;
    for (i = 0; i < n; i++) if (p[i]) return 0;
    return 1;
}

int main(int argc, char **argv, char **envp) {
    long r;
    int i;

    (void)argc; (void)argv; (void)envp;

    /* 1. basic 32-byte draw returns 32 and is not all zeros */
    r = ax_getrandom(a, 32);
    verdict("BASIC-32", r == 32 && !all_zero(a, 32));

    /* 2. two consecutive 64-byte draws differ */
    r = ax_getrandom(a, 64);
    if (r != 64) { verdict("DISTINCT", 0); }
    else {
        r = ax_getrandom(b, 64);
        verdict("DISTINCT", r == 64 && memcmp(a, b, 64) != 0);
    }

    /* 3. 100000-byte single call: the old 4096 cap is gone */
    r = ax_getrandom(big, 100000);
    verdict("BIGLEN-100K", r == 100000);

    /* 4. len==0 returns 0 without touching the buffer */
    c[0] = 0x5a;
    r = ax_getrandom(c, 0);
    verdict("LEN0", r == 0 && c[0] == 0x5a);

    /* 5. bad range: NULL buf with len>0 returns -1 */
    r = ax_getrandom((void *)0, 32);
    verdict("BAD-RANGE", r == -1);

    /* 6. /dev nodes are LX-only on the native face: record, don't gate */
    {
        int fd = (int)ax_open("/dev/urandom", AX_O_RDONLY);
        ax_printf("P230 INFO dev-urandom-native-open=%d (LX-only device, expected -1)\n", fd);
        if (fd >= 0) ax_close(fd);
        fd = (int)ax_open("/dev/random", AX_O_RDONLY);
        ax_printf("P230 INFO dev-random-native-open=%d (LX-only device, expected -1)\n", fd);
        if (fd >= 0) ax_close(fd);
    }

    /* 7. 1 MiB statistical sanity pass (soundness only) */
    {
        unsigned counts[256];
        unsigned blocks_seen = 0, dup = 0, j;
        /* 1 MiB in 512-byte chunks through the native face */
        for (i = 0; i < 2048; i++) {
            r = ax_getrandom(big + (unsigned)i * 512, 512);
            if (r != 512) break;
        }
        if (i < 2048) {
            verdict("STATS-UNIFORM", 0);
            verdict("STATS-NOPERIOD", 0);
        } else {
            for (i = 0; i < 256; i++) counts[i] = 0;
            for (i = 0; i < 1048576; i++) counts[big[i]]++;
            /* each byte value should land in [3072, 5120] for 1 MiB
             * (mean 4096, ~5 sigma window) */
            {
                int ok = 1;
                for (i = 0; i < 256; i++)
                    if (counts[i] < 3072 || counts[i] > 5120) ok = 0;
                verdict("STATS-UNIFORM", ok);
            }
            /* no repeated 8-byte block among the first 4096 blocks */
            for (i = 0; i < 4096 && !dup; i++) {
                for (j = 0; j < (unsigned)i; j++) {
                    if (memcmp(big + i * 8, big + j * 8, 8) == 0) { dup = 1; break; }
                }
                blocks_seen++;
            }
            ax_printf("P230 INFO stats-blocks=%u dup=%d\n", blocks_seen, dup);
            verdict("STATS-NOPERIOD", !dup);
        }
    }

    ax_printf("P230 DONE fails=%d\n", fails);
    return fails ? 3 : 0;
}
