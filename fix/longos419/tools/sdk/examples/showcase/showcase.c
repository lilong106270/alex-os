/* showcase — N10 acceptance example: one complete SDK application.
 *
 * A dynamic executable (PT_INTERP=/LDALEXOS.ELF) that walks every
 * platform capability a real GUI application needs, in order, each
 * with a serial marker and a self-check:
 *   1. ax_api_query feature bitmap                 (API 1.0, N1)
 *   2. dlopen plugin LIBPLUG.SO, dlsym fn/data/str (N6 service table)
 *   3. worker thread + futex wait + thread join    (N5, cases 50-56)
 *   4. bundled resource read, data file write/read (file wrappers)
 *   5. window + rect + canvas + text + text2       (N4, cases 40-44/80-83)
 *   6. extended events: expose / mouse / close     (N4, case 84)
 *
 * Build (see README.md for the full walkthrough):
 *   alexos-cc --shared  -o LIBPLUG.SO libplug.c
 *   alexos-cc --dynamic -o SHOWCASE.ELF showcase.c
 *
 * "SHOWCASE DONE fails=0" and exit code 0 = every self-check passed.
 */
#include <alexos.h>

static int fails;
static void expect(const char *what, long got, long want) {
    ax_printf("SHOWCASE %s=%ld", what, got);
    if (got != want) { ax_printf(" WANT %ld FAIL", want); fails++; }
    ax_putchar('\n');
}

/* ---------------- worker thread (N5) ---------------- */
static volatile uint32_t g_flag;
static volatile long     g_result;

static void worker(ax_ulong arg) {
    (void)arg;
    long sum = 0;
    for (long i = 1; i <= 2000; i++) sum += i;
    g_result = sum;
    __sync_synchronize();
    g_flag = 1;
    ax_futex_wake((uint32_t *)&g_flag, 1);
    ax_thread_exit(7);
}

/* ---------------- install-dir location ---------------- */
/* The app reads/writes files next to its executable. The directory
 * comes from argv[0]; if that carries no directory (or the files are
 * not there), fall back to the registry install path. */
static char g_base[128];

static int try_join(char *out, size_t cap, const char *base, const char *name) {
    size_t n = 0;
    for (const char *p = base; *p && n + 1 < cap; p++) out[n++] = *p;
    if (n && out[n - 1] != '/' && n + 1 < cap) out[n++] = '/';
    for (const char *p = name; *p && n + 1 < cap; p++) out[n++] = *p;
    out[n] = 0;
    return (int)n;
}

static int file_exists(const char *path) {
    struct ax_stat st;
    return ax_stat(path, &st) == 0 && !st.is_dir;
}

static void locate_base(const char *argv0) {
    char cand[128];
    /* candidate 1: directory part of argv[0] */
    size_t n = 0;
    const char *slash = NULL;
    for (const char *p = argv0; *p; p++) if (*p == '/') slash = p;
    if (slash) {
        for (const char *p = argv0; p < slash && n + 1 < sizeof cand; p++)
            cand[n++] = *p;
        cand[n] = 0;
        char probe[160];
        try_join(probe, sizeof probe, cand, "NOTE.TXT");
        if (file_exists(probe)) { strcpy(g_base, cand); return; }
    }
    /* candidate 2: registry install path */
    if (file_exists("/APPS/SHOWCASE/NOTE.TXT")) { strcpy(g_base, "/APPS/SHOWCASE"); return; }
    /* candidate 3: current directory */
    strcpy(g_base, ".");
}

/* ---------------- main ---------------- */
int main(int argc, char **argv, char **envp) {
    (void)argc; (void)envp;

    /* 1. API query */
    ax_ulong q = ax_api_query(0);
    ax_printf("SHOWCASE start pid=%d level=%u bits=0x%x\n",
              ax_getpid(), (unsigned)(q >> 32), (unsigned)q);
    expect("feat-bits", (long)(uint32_t)q, 0x1f);

    /* 2. dlopen plugin */
    void *h = dlopen("LIBPLUG.SO");
    if (!h) {
        char p[160];
        locate_base(argv[0]);
        try_join(p, sizeof p, g_base, "LIBPLUG.SO");
        h = dlopen(p);
    }
    expect("dlopen-ok", h != NULL, 1);
    if (!h) { ax_printf("SHOWCASE dlopen err=%s\n", dlerror()); return 3; }
    long (*plug_fn)(long) = (long (*)(long))dlsym(h, "plug_fn");
    long *plug_data = (long *)dlsym(h, "plug_data");
    const char *(*plug_name)(void) =
        (const char *(*)(void))dlsym(h, "plug_name");
    expect("plug_fn(5)", plug_fn ? plug_fn(5) : -1, 22);
    expect("plug_data", plug_data ? *plug_data : -1, 4242);
    ax_printf("SHOWCASE plug_name=%s\n", plug_name ? plug_name() : "(null)");
    expect("plug_name-ok", plug_name && strcmp(plug_name(), "libplug-1.0") == 0, 1);
    expect("dlclose", dlclose(h), 0);

    /* 3. worker thread + futex + join */
    g_flag = 0; g_result = 0;
    ax_long th = ax_thread_create(worker, NULL, 0, NULL);
    expect("thread-create-ok", th >= 0, 1);
    ax_ulong t0 = ax_clock_ms();
    while (g_flag == 0 && ax_clock_ms() - t0 < 20000)
        ax_futex_wait((uint32_t *)&g_flag, 0, 200);
    expect("worker-result", g_result, 2001000);
    ax_long code = -99;
    ax_long jr = (th >= 0) ? ax_thread_join(th, &code) : -1;
    expect("join-rc", jr, 0);
    expect("worker-code", code, 7);

    /* 4. files: bundled resource read + data write/read-back */
    locate_base(argv[0]);
    ax_printf("SHOWCASE base=%s\n", g_base);
    char path[160];
    char buf[128];
    try_join(path, sizeof path, g_base, "NOTE.TXT");
    ax_long fd = ax_open(path, AX_O_RDONLY);
    expect("note-open-ok", fd >= 0, 1);
    long n = (fd >= 0) ? (long)ax_read((int)fd, buf, sizeof buf - 1) : -1;
    if (fd >= 0) ax_close((int)fd);
    if (n < 0) n = 0;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) n--;
    buf[n] = 0;
    ax_printf("SHOWCASE note=%s\n", buf);
    expect("note-ok", strcmp(buf, "showcase-note-1.0") == 0, 1);

    char want[64];
    ax_snprintf(want, sizeof want, "showcase-data sum=%ld\n", g_result);
    try_join(path, sizeof path, g_base, "DATA.TXT");
    fd = ax_open(path, AX_O_WRONLY | AX_O_CREAT | AX_O_TRUNC);
    expect("data-open-ok", fd >= 0, 1);
    long wn = (fd >= 0) ? (long)ax_write((int)fd, want, strlen(want)) : -1;
    if (fd >= 0) ax_close((int)fd);
    expect("data-write", wn, (long)strlen(want));
    fd = ax_open(path, AX_O_RDONLY);
    n = (fd >= 0) ? (long)ax_read((int)fd, buf, sizeof buf - 1) : -1;
    if (fd >= 0) ax_close((int)fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    expect("file-rw-ok", strcmp(buf, want) == 0, 1);
    ax_printf("SHOWCASE file-rw bytes=%ld\n", n);

    /* 5. GUI: window, rect, canvas, text, text2 */
    struct ax_gui_req rq;
    memset(rq.title, 0, sizeof rq.title);
    strcpy(rq.title, "Showcase");
    rq.x = 120; rq.y = 90; rq.w = 480; rq.h = 300;
    ax_long win = ax_gui_open(&rq);
    expect("gui-open-ok", win >= 0, 1);
    if (win < 0) { ax_printf("SHOWCASE DONE fails=%d\n", fails + 1); return 3; }

    struct ax_rect_req rr = { 0, 0, 480, 300, 0x203040 };
    ax_gui_rect((int)win, &rr);
    enum { CW = 240, CH = 120 };
    static uint32_t px[CW * CH];
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++)
            px[y * CW + x] = ((uint32_t)(x & 0xFF) << 16) |
                             ((uint32_t)(y & 0xFF) << 8) | 0x40;
    ax_gui_canvas_set((int)win, CW, CH);
    struct ax_canvas_req cr = { 16, 48, CW, CH };
    ax_gui_canvas_write((int)win, &cr, px);
    ax_gui_canvas_show((int)win);
    struct ax_text_req tr = { 16, 12, 0xFFFFFF, "SHOWCASE" };
    ax_gui_text((int)win, &tr);
    struct ax_text2_req t2;
    memset(&t2, 0, sizeof t2);
    t2.x = 16; t2.y = 190; t2.size = 24; t2.color = 0xFFE080;
    strcpy(t2.utf8, "Alex OS Showcase 平台示例");
    ax_gui_text2((int)win, &t2);
    ax_printf("SHOWCASE gui drawn win=%ld\n", win);

    /* 6. extended events: expose, mouse, close-request */
    int got_expose = 0, got_mouse = 0, got_close = 0;
    ax_ulong deadline = ax_clock_ms() + 120000;
    while (ax_clock_ms() < deadline) {
        struct ax_event2 ev;
        ax_long r = ax_gui_event_wait((int)win, &ev, 100);
        if (r == 1 && !got_expose) {
            got_expose = 1;
            ax_printf("SHOWCASE ev expose\n");
        } else if (r == 4 && !got_mouse) {
            got_mouse = 1;
            ax_printf("SHOWCASE ev mouse x=%u y=%u\n", ev.x, ev.y);
        } else if (r == 3) {
            ax_printf("SHOWCASE ev key key=%u\n", ev.key);
        } else if (r == 5) {
            got_close = 1;
            ax_printf("SHOWCASE ev close\n");
            break;
        } else if (r < 0) {
            ax_printf("SHOWCASE ev ERROR\n");
            fails++;
            break;
        }
    }
    expect("ev-expose", got_expose, 1);
    expect("ev-mouse", got_mouse, 1);
    expect("ev-close", got_close, 1);
    ax_gui_close((int)win);

    ax_printf("SHOWCASE DONE fails=%d\n", fails);
    return fails ? 1 : 0;
}
