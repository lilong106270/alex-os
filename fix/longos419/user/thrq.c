/* Alex OS native ABI probe (developer platform N5). No libc: raw
   int 0x80 syscalls. Exercises thread_create/thread_exit/thread_join/
   futex/set_tls/clock_ms (50-56) and the api_query feature bit3.
   Modes (argv[1], self-spawned via syscall 10):
     (none)    full suite: t1 futex mutex sum, t2 per-thread TLS,
               t3 join exit codes + join errors, t4 sibling exit
               survival (fd + window still usable), t9 futex
               wait/wake semantics, t8 clock_ms, t5 main-thread exit
               cleans up parked siblings (child mode mainkill),
               t6 200x create/join leak loop + per-proc cap probe
     fault     D7 disposition probe: a created thread dereferences
               NULL; main heartbeats and keeps writing to an open fd
               so the harness can see the CURRENT fault disposition
               (who dies, whose fds die) from the serial log
     mainkill  child for t5: park one thread in an infinite futex
               wait, one in a sleep loop, then exit(77) from main
     loop200   standalone t6 (200x create/join) for the D7 order:
               the leak loop runs alone before the full suite
   Output goes to fd 1 (the tty mirrors to serial). Worker thread
   functions never return; they end via thread_exit(51). */
typedef unsigned long u64;
typedef unsigned int u32;
typedef long i64;

static i64 sys1(u64 n, u64 a) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory");
    return r;
}
static i64 sys2(u64 n, u64 a, u64 b) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b) : "memory");
    return r;
}
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static i64 sys4(u64 n, u64 a, u64 b, u64 c, u64 d) {
    register u64 r8v __asm__("r8") = d;
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c), "r"(r8v) : "memory");
    return r;
}
static void puts1(const char *s) {
    u64 n = 0;
    while (s[n]) n++;
    sys3(1, 1, (u64)s, n);
}
static void putdec(u64 v) {
    char buf[24];
    int i = 23;
    buf[23] = 0;
    if (!v) buf[--i] = '0';
    while (v) { buf[--i] = (char)('0' + v % 10); v /= 10; }
    puts1(buf + i);
}
static void puti64(i64 v) {
    if (v < 0) { puts1("-"); putdec((u64)(-v)); }
    else putdec((u64)v);
}
static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void fail(const char *stage) {
    puts1("THRQ FAIL ");
    puts1(stage);
    puts1("\n");
    sys1(0, 1);
}

/* ---- shared state (one address space for all threads) ---- */
static volatile u32 fx_word;          /* t1 mutex word */
static volatile u64 fx_counter;       /* t1 counter, only touched under the mutex */
static volatile u32 t9_word;          /* t9 semantics word */
static u64 tls_pages[4];              /* t2 per-thread TLS page VAs */
static volatile u64 tls_seen[4];      /* t2: value each thread read back from its own fs:0 */
static volatile u32 mk_word;          /* t5 child: futex word (stays 1) */

/* futex helpers: req block {u32 val; u32 pad; u64 timeout_ticks; u64 nwake} */
static i64 fx_wait(volatile u32 *ua, u32 val, u64 timeout_ticks) {
    u64 req[3];
    req[0] = val; req[1] = timeout_ticks; req[2] = 0;
    return sys3(53, (u64)ua, 0, (u64)req);
}
static i64 fx_wake(volatile u32 *ua, u64 nwake) {
    u64 req[3];
    req[0] = 0; req[1] = 0; req[2] = nwake;
    return sys3(53, (u64)ua, 1, (u64)req);
}
static int cas_lock(volatile u32 *w) {
    u32 exp = 0;
    return __atomic_compare_exchange_n(w, &exp, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

/* ---- workers ---- */
static void w_futex(void *arg) {
    u64 idx = (u64)arg;
    for (int i = 0; i < 2500; i++) {
        while (!cas_lock(&fx_word))
            fx_wait(&fx_word, 1, 50);        /* any return just re-checks the word */
        fx_counter++;
        fx_word = 0;
        fx_wake(&fx_word, 1);
    }
    sys1(51, (u64)(idx + 1));                /* exit code 1..4 */
}
static void w_tls(void *arg) {
    u64 idx = (u64)arg;
    sys1(54, tls_pages[idx]);                /* set_tls(my page) */
    u64 magic = 0x51D00000ULL + idx;
    __asm__ volatile("mov %0, %%fs:0" :: "r"(magic) : "memory");
    for (int k = 0; k < 20; k++) sys1(9, 0); /* yield: force switch-outs */
    u64 v;
    __asm__ volatile("mov %%fs:0, %0" : "=r"(v) :: "memory");
    tls_seen[idx] = v;
    sys1(51, 0);
}
static void w_code(void *arg) {
    sys1(51, (u64)arg);                      /* exit with the arg as code */
}
static void w_quick(void *arg) {
    (void)arg;
    sys1(51, 3);
}
static void w_t9wait(void *arg) {
    (void)arg;
    i64 rc = fx_wait(&t9_word, 1, (u64)-1);  /* released by a bare wake (word unchanged) */
    sys1(51, rc == 0 ? 9 : 90);
}
static void w_park(void *arg) {              /* t5 child: park in futex forever */
    (void)arg;
    fx_wait(&mk_word, 1, (u64)-1);
    sys1(51, 0);                             /* only reached if woken (must not happen) */
}
static void w_sleeploop(void *arg) {         /* t5 child: sleep forever */
    (void)arg;
    for (;;) sys1(8, 100);
}
static void w_fault(void *arg) {             /* fault-mode worker: deref NULL */
    (void)arg;
    *(volatile u32 *)0 = 0xdead;
    for (;;) sys1(8, 100);                   /* unreached */
}

/* wait for a spawned child (case 11 poll), deadline in ticks */
static i64 wait_child(i64 tid, u64 timeout_ticks) {
    u64 waited = 0;
    for (;;) {
        i64 rc = sys1(11, (u64)tid);
        if (rc != -2) return rc;
        if (waited >= timeout_ticks) return -999;
        sys1(8, 10);
        waited += 10;
    }
}
static i64 join(i64 h, u64 *out) { return sys2(52, (u64)h, (u64)out); }
static i64 create(void *fn, u64 stack_top, u64 arg, u64 tls) {
    return sys4(50, (u64)fn, stack_top, arg, tls);
}
static u64 pmm_free(void) {
    u64 out[4];
    sys2(22, 0, (u64)out);
    return out[1];
}

static void mode_fault(void) {
    /* D7 disposition probe, file-channel edition: fd 1 itself may be
       gutted by the disposition under test, so the durable evidence
       goes to /THRQFD.TXT via FRESH opens each heartbeat (a fresh
       open works on a live proc even if its old fds were closed).
       File alphabet: "pre" = written before the fault; 'A' = a
       heartbeat completed; 'G' = the pre-fault fd was found gutted
       (write failed); 'S' = the pre-fault fd still worked. */
    puts1("THRQ FAULT START\n");
    i64 fd = sys3(4, 0, (u64)"/THRQFD.TXT", 0x241);   /* WRONLY|CREAT|TRUNC */
    puts1("THRQ FD="); puti64(fd); puts1("\n");
    if (fd >= 0) sys3(1, (u64)fd, (u64)"pre", 3);
    i64 h = create(w_fault, 0, 0, 0);
    puts1("THRQ CREATED h="); puti64(h); puts1("\n");
    for (int i = 1; i <= 24; i++) {
        sys1(8, 20);
        puts1("THRQ MAIN ALIVE "); putdec((u64)i); puts1("\n");
        char mark = 'A';
        if (fd >= 0 && sys3(1, (u64)fd, (u64)"x", 1) < 0) mark = 'G';
        else if (fd >= 0) mark = 'S';
        i64 f2 = sys3(4, 0, (u64)"/THRQFD.TXT", 0x401);   /* WRONLY|APPEND, fresh */
        if (f2 >= 0) { sys3(1, (u64)f2, (u64)&mark, 1); sys1(6, (u64)f2); }
    }
    puts1("THRQ MAIN DONE\n");
    sys1(0, 0);
}

static void mode_readback(void) {
    char buf[256];
    i64 fd = sys3(4, 0, (u64)"/THRQFD.TXT", 0);
    if (fd < 0) { puts1("THRQ READBACK NOFILE\n"); sys1(0, 0); }
    i64 n = sys3(5, (u64)fd, (u64)buf, 200);
    puts1("THRQ READBACK [");
    if (n > 0) sys3(1, 1, (u64)buf, (u64)n);
    puts1("]\n");
    sys1(0, 0);
}

static void t6_body(void) {
    /* warm-up: absorb any first-use allocations on the thread path
       (heap growth etc.) so the sampled window measures only the
       steady-state create/join cycle */
    for (int i = 0; i < 10; i++) {
        i64 h = create(w_quick, 0, 0, 0);
        if (h < 0) fail("t6 warmup");
        u64 out = 0;
        if (join(h, &out) != 0 || out != 3) fail("t6 warmupjoin");
    }
    u64 free0 = pmm_free();
    for (int i = 0; i < 200; i++) {
        i64 h = create(w_quick, 0, 0, 0);
        if (h < 0) fail("t6 create");
        u64 out = 0;
        if (join(h, &out) != 0 || out != 3) fail("t6 join");
        if (i % 50 == 49) { puts1("THRQ t6 progress "); putdec((u64)(i + 1)); puts1("\n"); }
    }
    u64 free1 = pmm_free();
    puts1("THRQ t6 free0="); putdec(free0); puts1(" free1="); putdec(free1); puts1("\n");
    if (free0 != free1) fail("t6 leak");
    /* per-proc cap probe: main + 15 created = 16 (cap) -> next is -11 */
    i64 hs[16]; int n = 0;
    for (;;) {
        i64 h = create(w_quick, 0, 0, 0);
        if (h == -11) break;
        if (h < 0 || n >= 16) fail("t6 cap");
        hs[n++] = h;
    }
    puts1("THRQ t6 cap="); putdec((u64)n); puts1("\n");
    if (n != 15) fail("t6 capn");
    for (int i = 0; i < n; i++) {
        u64 out = 0;
        if (join(hs[i], &out) != 0 || out != 3) fail("t6 capjoin");
    }
    i64 h = create(w_quick, 0, 0, 0);        /* slots reclaimed: works again */
    if (h < 0) fail("t6 reuse");
    u64 out = 0;
    if (join(h, &out) != 0 || out != 3) fail("t6 reusejoin");
    puts1("THRQ t6 ok\n");
}

static void mode_mainkill(void) {
    mk_word = 1;
    i64 a = create(w_park, 0, 0, 0);
    i64 b = create(w_sleeploop, 0, 0, 0);
    puts1("THRMK READY a="); puti64(a); puts1(" b="); puti64(b); puts1("\n");
    sys1(8, 30);                             /* let A park in futex, B in sleep */
    puts1("THRMK EXITING\n");
    sys1(0, 77);                             /* process exit from the main thread */
}

void _start(u64 argc, char **argv) {
    const char *mode = (argc >= 2) ? argv[1] : "";
    if (streq(mode, "fault")) mode_fault();
    if (streq(mode, "readback")) mode_readback();
    if (streq(mode, "mainkill")) mode_mainkill();
    if (streq(mode, "loop200")) { t6_body(); puts1("THRQ LOOP200 DONE\n"); sys1(0, 0); }

    u64 bits = (u64)sys1(28, 0);
    puts1("THRQ bits=0x");
    {
        char buf[9]; const char *hx = "0123456789abcdef"; u64 v = bits & 0xffffffffULL;
        for (int i = 7; i >= 0; i--) { buf[i] = hx[v & 15]; v >>= 4; }
        buf[8] = 0; puts1(buf);
    }
    puts1("\n");

    /* ---- t1: 4 threads x 2500 futex-mutex increments = 10000 ---- */
    fx_word = 0; fx_counter = 0;
    {
        i64 hs[4];
        for (int i = 0; i < 4; i++) {
            hs[i] = create(w_futex, 0, (u64)i, 0);
            if (hs[i] < 0) fail("t1 create");
        }
        for (int i = 0; i < 4; i++) {
            u64 out = 0;
            if (join(hs[i], &out) != 0) fail("t1 join");
            if (out != (u64)(i + 1)) fail("t1 code");
        }
    }
    puts1("THRQ t1 counter="); putdec(fx_counter); puts1("\n");
    if (fx_counter != 10000) fail("t1 sum");
    puts1("THRQ t1 ok\n");

    /* ---- t2: per-thread TLS ---- */
    for (int i = 0; i < 4; i++) {
        i64 va = sys3(46, 0, 4096, 3);       /* mmap one RW page per thread */
        if (va < 0) fail("t2 mmap");
        tls_pages[i] = (u64)va;
        tls_seen[i] = 0;
    }
    {
        i64 hs[4];
        for (int i = 0; i < 4; i++) {
            hs[i] = create(w_tls, 0, (u64)i, 0);
            if (hs[i] < 0) fail("t2 create");
        }
        for (int i = 0; i < 4; i++) {
            u64 out = 0;
            if (join(hs[i], &out) != 0) fail("t2 join");
        }
    }
    for (int i = 0; i < 4; i++)
        if (tls_seen[i] != 0x51D00000ULL + (u64)i) fail("t2 tls");
    puts1("THRQ t2 ok\n");

    /* ---- t3: join exit codes + join error paths ---- */
    {
        u64 codes[3] = {11, 22, 33};
        i64 hs[3];
        for (int i = 0; i < 3; i++) {
            hs[i] = create(w_code, 0, codes[i], 0);
            if (hs[i] < 0) fail("t3 create");
        }
        for (int i = 0; i < 3; i++) {
            u64 out = 0;
            if (join(hs[i], &out) != 0 || out != codes[i]) fail("t3 code");
        }
        u64 out = 0;
        if (join(hs[0], &out) != -1) fail("t3 rejoin");       /* already reclaimed */
        i64 self = sys1(7, 0);
        if (join(self, &out) != -1) fail("t3 joinmain");      /* main thread: parent's wait(11) owns it */
        if (join(9999, &out) != -1) fail("t3 joinbogus");
    }
    puts1("THRQ t3 ok\n");

    /* ---- t4: sibling exit leaves the process fully usable ---- */
    {
        i64 h = create(w_code, 0, 5, 0);
        if (h < 0) fail("t4 create");
        u64 out = 0;
        if (join(h, &out) != 0 || out != 5) fail("t4 join");
        i64 fd = sys3(4, 0, (u64)"/THRQ4.TXT", 0x241);        /* WRONLY|CREAT|TRUNC */
        if (fd < 0) fail("t4 open");
        if (sys3(1, (u64)fd, (u64)"alive", 5) != 5) fail("t4 write");
        sys1(6, (u64)fd);
        fd = sys3(4, 0, (u64)"/THRQ4.TXT", 0);               /* RDONLY */
        if (fd < 0) fail("t4 reopen");
        char rb[8];
        if (sys3(5, (u64)fd, (u64)rb, 5) != 5) fail("t4 read");
        if (rb[0] != 'a' || rb[4] != 'e') fail("t4 content");
        sys1(6, (u64)fd);
        /* window open/close still works (gui_open req in rdx) */
        struct { char title[28]; u32 x, y, w, h; } req;
        for (int i = 0; i < 28; i++) req.title[i] = 0;
        req.title[0] = 'T'; req.title[1] = '4';
        req.x = 60; req.y = 60; req.w = 200; req.h = 120;
        i64 win = sys2(40, 0, (u64)&req);
        if (win < 9) fail("t4 gui_open");
        if (sys1(44, (u64)win) != 0) fail("t4 gui_close");
    }
    puts1("THRQ t4 ok\n");

    /* ---- t9: futex wait/wake semantics ---- */
    {
        t9_word = 5;
        u64 t0 = (u64)sys1(3, 0);
        i64 rc = fx_wait(&t9_word, 6, 100);                  /* word != val -> -11 at once */
        if (rc != -11) fail("t9 eagain");
        rc = fx_wait(&t9_word, 5, 20);                       /* nobody wakes -> -110 after ~20 ticks */
        u64 t1 = (u64)sys1(3, 0);
        if (rc != -110) fail("t9 timeout");
        if (t1 - t0 < 20 || t1 - t0 > 200) fail("t9 elapsed");
        if (fx_wake(&t9_word, 1) != 0) fail("t9 wake0");     /* no waiters -> 0 */
        t9_word = 1;
        i64 h = create(w_t9wait, 0, 0, 0);
        if (h < 0) fail("t9 create");
        sys1(8, 15);                                         /* let it park */
        if (fx_wake(&t9_word, 1) != 1) fail("t9 wake1");     /* bare wake releases it, word untouched */
        u64 out = 0;
        if (join(h, &out) != 0 || out != 9) fail("t9 join");
    }
    puts1("THRQ t9 ok\n");

    /* ---- t8: clock_ms = ticks x 10, monotonic ---- */
    {
        u64 tk0 = (u64)sys1(3, 0), ms0 = (u64)sys1(56, 0);
        sys1(8, 30);
        u64 tk1 = (u64)sys1(3, 0), ms1 = (u64)sys1(56, 0);
        puts1("THRQ t8 ms0="); putdec(ms0); puts1(" ms1="); putdec(ms1); puts1("\n");
        if (ms1 < ms0) fail("t8 mono");
        if (ms1 - ms0 != (tk1 - tk0) * 10) fail("t8 scale");
    }
    puts1("THRQ t8 ok\n");

    /* ---- t5: main-thread exit cleans up parked siblings ---- */
    {
        i64 tid = sys3(10, 0, (u64)"/THRQ.ELF", (u64)"thrq mainkill");
        if (tid < 0) fail("t5 spawn");
        i64 rc = wait_child(tid, 6000);
        puts1("THRQ t5 childrc="); puti64(rc); puts1("\n");
        if (rc != 77) fail("t5 rc");
    }
    puts1("THRQ t5 ok\n");

    /* ---- t6: 200x create/join leak loop + cap probe ---- */
    t6_body();

    puts1("THRQ DONE\n");
    sys1(0, 0);
}
