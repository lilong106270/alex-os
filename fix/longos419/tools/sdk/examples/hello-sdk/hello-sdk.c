/* hello-sdk — N7 acceptance example 1: a plain C program with only a
 * main(). No hand-rolled _start, no raw int 0x80: crt0 + libalexos do
 * all of it. Build:
 *   alexos-cc -o HELLOSDK.ELF hello-sdk.c        (static, default)
 * Markers are printed for the test harness; exit code 0 = all good.
 */
#include <alexos.h>

static int fails;
static void expect(const char *what, long got, long want) {
    ax_printf("SDKHELLO %s=%ld", what, got);
    if (got != want) { ax_printf(" WANT %ld FAIL", want); fails++; }
    ax_putchar('\n');
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    ax_printf("SDKHELLO main argc=%d argv0=%s\n", argc, argv[0]);

    /* version query through the wrapper */
    ax_ulong q = ax_api_query(0);
    ax_printf("SDKHELLO level=%lu bits=0x%08lx\n",
              q >> 32, q & 0xffffffffUL);
    expect("level-ok", (long)(q >> 32), 1);
    expect("bits-ok", (long)(q & 0xffffffffUL), 0x1f);

    /* uname wrapper */
    struct ax_uname un;
    ax_uname(&un);
    ax_printf("SDKHELLO sysname=%s release=%s machine=%s\n",
              un.field[0], un.field[2], un.field[4]);
    expect("uname-ok", strcmp(un.field[0], "Alex OS"), 0);

    /* clock + string/malloc from the SDK libc-lite */
    ax_ulong ms0 = ax_clock_ms();
    char *buf = (char *)malloc(64);
    if (!buf) { ax_printf("SDKHELLO malloc FAIL\n"); return 3; }
    strcpy(buf, "sdk-malloc-ok");
    expect("malloc-len", (long)strlen(buf), 13);
    expect("malloc-cmp", strcmp(buf, "sdk-malloc-ok"), 0);
    free(buf);
    char *big = (char *)calloc(4, 1024);
    expect("calloc-zero", big ? big[1234] : -1, 0);
    free(big);
    ax_sleep(2);
    ax_ulong ms1 = ax_clock_ms();
    ax_printf("SDKHELLO clock ms0=%lu ms1=%lu\n", ms0, ms1);
    expect("clock-adv", ms1 >= ms0 + 10, 1);

    /* file persistence through the wrappers: write, close, read back */
    const char *path = "/SDKHELLO.TXT";
    int fd = (int)ax_open(path, AX_O_WRONLY | AX_O_CREAT | AX_O_TRUNC);
    if (fd < 0) { ax_printf("SDKHELLO openw FAIL\n"); return 3; }
    const char *msg = "sdk-file-ok";
    ax_write(fd, msg, strlen(msg));
    ax_close(fd);
    fd = (int)ax_open(path, AX_O_RDONLY);
    char rb[32];
    long n = (long)ax_read(fd, rb, sizeof(rb) - 1);
    ax_close(fd);
    if (n < 0) n = 0;
    rb[n] = 0;
    ax_printf("SDKHELLO file=%s\n", rb);
    expect("file-ok", strcmp(rb, "sdk-file-ok"), 0);

    /* dynamic linking must be absent in a static binary */
    void *h = dlopen("LIBSDKB.SO");
    ax_printf("SDKHELLO dlopen-static=%d err=%s\n", h != NULL,
              h ? "-" : dlerror());
    expect("dlopen-static-null", h != NULL, 0);

    ax_printf("SDKHELLO DONE fails=%d\n", fails);
    return fails ? 3 : 0;
}
