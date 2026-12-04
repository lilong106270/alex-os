/* hello-sdk-dyn — N7 acceptance example 2: the full SDK chain.
 *   alexos-cc --shared  -o LIBSDKA.SO libsdka.c
 *   alexos-cc --shared  -o LIBSDKB.SO libsdkb.c
 *   alexos-cc --dynamic -o SDKDYN.ELF hello-sdk-dyn.c LIBSDKA.SO
 * The executable NEEDs LIBSDKA.SO (link-time), and dlopen()s LIBSDKB.SO
 * at run time through the crt0-saved ld-alexos service table — plain C
 * throughout, no hand-written trampoline. Exit code 0 = all good.
 */
#include <alexos.h>

extern long sdka_data;
long sdka_fn(long);

static int fails;
static void expect(const char *what, long got, long want) {
    ax_printf("SDKDYN %s=%ld", what, got);
    if (got != want) { ax_printf(" WANT %ld FAIL", want); fails++; }
    ax_putchar('\n');
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    ax_printf("SDKDYN main argc=%d argv0=%s\n", argc, argv[0]);
    expect("svc-present", ax_dl_table() != NULL, 1);

    /* link-time library: function + data symbol */
    expect("sdka_fn(2)", sdka_fn(2), 131);
    expect("sdka_data", sdka_data, 111);

    /* run-time library through the SDK dlopen wrappers */
    void *h = dlopen("LIBSDKB.SO");
    expect("dlopen-ok", h != NULL, 1);
    if (!h) { ax_printf("SDKDYN dlopen err=%s\n", dlerror()); return 3; }
    long (*sdkb_fn)(long) = (long (*)(long))dlsym(h, "sdkb_fn");
    long *sdkb_data = (long *)dlsym(h, "sdkb_data");
    expect("dlsym-fn", sdkb_fn != NULL, 1);
    expect("dlsym-data", sdkb_data != NULL, 1);
    if (sdkb_fn) expect("sdkb_fn(3)", sdkb_fn(3), 377);
    if (sdkb_data) expect("sdkb_data", *sdkb_data, 77);

    /* missing symbol: NULL + dlerror naming it */
    void *miss = dlsym(h, "nope_fn");
    expect("dlsym-miss-null", miss != NULL, 0);
    const char *err = dlerror();
    ax_printf("SDKDYN miss-err=%s\n", err ? err : "(null)");
    expect("miss-err-names", err && strchr(err, 'n') && strstr(err, "nope_fn") != NULL, 1);

    expect("dlclose", dlclose(h), 0);
    expect("dlclose-bogus", dlclose((void *)0x1234), -1);

    ax_printf("SDKDYN DONE fails=%d\n", fails);
    return fails ? 3 : 0;
}
