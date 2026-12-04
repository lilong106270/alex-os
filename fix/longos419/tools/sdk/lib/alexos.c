/* libalexos: C wrappers over the frozen Alex OS native ABI (API 1.0).
 *
 * The kernel side is int 0x80 with the call number in rax and arguments
 * in rcx/rdx/rsi (r8 for spawn3/thread_create) — NOT the SysV order.
 * These wrappers do the register shuffle once so application code sees
 * ordinary C signatures. Semantics follow alexos-api-1.0.md exactly;
 * see alexos.h for the per-call contract notes.
 */
#include <alexos.h>
#include <stdarg.h>

/* ---------------- raw syscall shims ---------------- */
static inline ax_long sys0(ax_ulong n) {
    ax_long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n) : "memory");
    return r;
}
static inline ax_long sys1(ax_ulong n, ax_ulong a) {
    ax_long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory");
    return r;
}
static inline ax_long sys3(ax_ulong n, ax_ulong a, ax_ulong b, ax_ulong c) {
    ax_long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static inline ax_long sys4(ax_ulong n, ax_ulong a, ax_ulong b, ax_ulong c, ax_ulong d) {
    ax_long r;
    register ax_ulong r8v __asm__("r8") = d;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c), "r"(r8v) : "memory");
    return r;
}

/* ---------------- version ---------------- */
ax_ulong ax_api_query(ax_ulong type) { return (ax_ulong)sys1(28, type); }

/* ---------------- process & basics ---------------- */
void ax_exit(int code) {
    sys1(0, (ax_ulong)(ax_long)code);
    __builtin_unreachable();
}
ax_long  ax_write(int fd, const void *buf, size_t len) { return sys3(1, (ax_ulong)fd, (ax_ulong)buf, len); }
int      ax_read_key(void)                             { return (int)sys0(2); }
ax_ulong ax_ticks(void)                                { return (ax_ulong)sys0(3); }
int      ax_getpid(void)                               { return (int)sys0(7); }
ax_long  ax_sleep(ax_ulong ticks)                      { return sys1(8, ticks); }
ax_long  ax_yield(void)                                { return sys0(9); }
ax_long  ax_spawn(const char *path, const char *args)  { return sys3(10, 0, (ax_ulong)path, (ax_ulong)args); }
ax_long  ax_wait(int tid)                              { return sys1(11, (ax_ulong)(ax_long)tid); }
ax_long  ax_kill(int tid, int sig)                     { return sys3(19, (ax_ulong)(ax_long)tid, (ax_ulong)(ax_long)sig, 0); }
ax_long  ax_uname(struct ax_uname *out)                { return sys3(20, 0, (ax_ulong)out, 0); }
ax_long  ax_time(struct ax_time *out)                  { return sys3(21, 0, (ax_ulong)out, 0); }
ax_long  ax_sysinfo(struct ax_sysinfo *out)            { return sys3(22, 0, (ax_ulong)out, 0); }
ax_long  ax_getrandom(void *buf, size_t len)           { return sys3(26, 0, (ax_ulong)buf, len); }
ax_long  ax_procinfo(ax_ulong index, struct ax_procinfo *out) { return sys3(33, index, (ax_ulong)out, 0); }
ax_long  ax_spawn2(const char *path, const char *args, ax_ulong stdpack) {
    return sys3(31, stdpack, (ax_ulong)path, (ax_ulong)args);
}
ax_long  ax_spawn3(const char *path, const char *args, ax_ulong stdpack, const char *envblock) {
    return sys4(34, stdpack, (ax_ulong)path, (ax_ulong)args, (ax_ulong)envblock);
}

/* ---------------- files ---------------- */
ax_long ax_open(const char *path, ax_ulong flags)      { return sys3(4, 0, (ax_ulong)path, flags); }
ax_long ax_read(int fd, void *buf, size_t len)         { return sys3(5, (ax_ulong)fd, (ax_ulong)buf, len); }
ax_long ax_close(int fd)                               { return sys1(6, (ax_ulong)fd); }
ax_long ax_stat(const char *path, struct ax_stat *out) { return sys3(12, 0, (ax_ulong)path, (ax_ulong)out); }
ax_long ax_mkdir(const char *path)                     { return sys3(13, 0, (ax_ulong)path, 0); }
ax_long ax_unlink(const char *path)                    { return sys3(14, 0, (ax_ulong)path, 0); }
ax_long ax_rmdir(const char *path)                     { return sys3(15, 0, (ax_ulong)path, 0); }
ax_long ax_rename(const char *o, const char *n)        { return sys3(16, 0, (ax_ulong)o, (ax_ulong)n); }
ax_long ax_chdir(const char *path)                     { return sys3(17, 0, (ax_ulong)path, 0); }
ax_long ax_getcwd(char *buf, size_t len)               { return sys3(18, 0, (ax_ulong)buf, len); }
ax_long ax_getdents(ax_ulong i, const char *p, struct ax_dirent *o) { return sys3(23, i, (ax_ulong)p, (ax_ulong)o); }
ax_long ax_lseek(int fd, ax_long off, ax_ulong whence) { return sys3(24, (ax_ulong)fd, (ax_ulong)off, whence); }
ax_long ax_chmod(const char *path, ax_ulong mode)      { return sys3(25, 0, (ax_ulong)path, mode); }
ax_long ax_fstat(int fd, struct ax_stat *out)          { return sys3(27, (ax_ulong)fd, 0, (ax_ulong)out); }
ax_long ax_pipe(int fds_out[2])                        { return sys3(30, 0, (ax_ulong)fds_out, 0); }
ax_long ax_dup2(int oldfd, int newfd)                  { return sys3(32, (ax_ulong)oldfd, (ax_ulong)newfd, 0); }

/* ---------------- graphics ---------------- */
ax_long ax_gui_open(const struct ax_gui_req *req)      { return sys3(40, 0, (ax_ulong)req, 0); }
ax_long ax_gui_rect(int w, const struct ax_rect_req *r)  { return sys3(41, (ax_ulong)w, (ax_ulong)r, 0); }
ax_long ax_gui_text(int w, const struct ax_text_req *r)  { return sys3(42, (ax_ulong)w, (ax_ulong)r, 0); }
ax_long ax_gui_event(int w, struct ax_event *out)      { return sys3(43, (ax_ulong)w, (ax_ulong)out, 0); }
ax_long ax_gui_close(int w)                            { return sys1(44, (ax_ulong)w); }
ax_long ax_gui_canvas_set(int w, ax_ulong cw, ax_ulong ch) { return sys3(80, (ax_ulong)w, cw, ch); }
ax_long ax_gui_canvas_write(int w, const struct ax_canvas_req *r, const uint32_t *px) {
    return sys3(81, (ax_ulong)w, (ax_ulong)r, (ax_ulong)px);
}
ax_long ax_gui_canvas_show(int w)                      { return sys1(82, (ax_ulong)w); }
ax_long ax_gui_text2(int w, const struct ax_text2_req *r) { return sys3(83, (ax_ulong)w, (ax_ulong)r, 0); }
ax_long ax_gui_event_wait(int w, struct ax_event2 *out, ax_ulong timeout) {
    return sys3(84, (ax_ulong)w, (ax_ulong)out, timeout);
}

/* ---------------- http ---------------- */
ax_long ax_http_get(ax_ulong cap, const char *url, void *out) {
    return sys3(45, cap, (ax_ulong)url, (ax_ulong)out);
}

/* ---------------- memory ---------------- */
void *ax_mmap(size_t len, int prot) {
    ax_long r = sys3(46, 0, len, (ax_ulong)(ax_long)prot);
    return r < 0 ? NULL : (void *)r;
}
ax_long ax_munmap(void *addr, size_t len)   { return sys3(47, (ax_ulong)addr, len, 0); }
ax_long ax_mprotect(void *addr, size_t len, int prot) {
    return sys3(48, (ax_ulong)addr, len, (ax_ulong)(ax_long)prot);
}

/* ---------------- sockets ---------------- */
ax_long ax_sock_socket(int kind) { return sys1(60, (ax_ulong)kind); }
ax_long ax_sock_connect(int fd, uint32_t ip, ax_ulong port) {
    return sys3(61, (ax_ulong)fd, ip, port);
}
ax_long ax_sock_bind(int fd, ax_ulong port)   { return sys3(62, (ax_ulong)fd, port, 0); }
ax_long ax_sock_listen(int fd)                { return sys1(63, (ax_ulong)fd); }
ax_long ax_sock_accept(int fd, ax_ulong timeout_ticks) {
    return sys3(64, (ax_ulong)fd, timeout_ticks, 0);
}
struct sendto_req { uint32_t port, pad; uint64_t buf, len; };
ax_long ax_sock_sendto(int fd, uint32_t ip, uint32_t port, const void *buf, size_t len) {
    struct sendto_req req = { port, 0, (uint64_t)buf, (uint64_t)len };
    return sys3(65, (ax_ulong)fd, ip, (ax_ulong)&req);
}
struct recvfrom_blk { uint64_t buf, cap, timeout, out; };
ax_long ax_sock_recvfrom(int fd, void *buf, size_t cap, ax_ulong timeout_ticks,
                         struct ax_sockaddr *src_out) {
    struct recvfrom_blk blk = { (uint64_t)buf, (uint64_t)cap, (uint64_t)timeout_ticks,
                                (uint64_t)src_out };
    return sys3(66, (ax_ulong)fd, (ax_ulong)&blk, 0);
}
ax_long ax_dns_resolve(const char *name, uint32_t *ip_out) {
    return sys3(67, (ax_ulong)name, (ax_ulong)ip_out, 0);
}
ax_long ax_poll(struct ax_pollfd *items, ax_ulong n, ax_ulong timeout_ticks) {
    return sys3(68, (ax_ulong)items, n, timeout_ticks);
}

/* ---------------- threads & sync ---------------- */
ax_long ax_thread_create(ax_thread_fn fn, void *stack_top, ax_ulong arg, void *tls_ptr) {
    return sys4(50, (ax_ulong)fn, (ax_ulong)stack_top, arg, (ax_ulong)tls_ptr);
}
void ax_thread_exit(int code) {
    sys1(51, (ax_ulong)(ax_long)code);
    __builtin_unreachable();
}
ax_long ax_thread_join(ax_long handle, ax_long *code_out) {
    return sys3(52, (ax_ulong)handle, (ax_ulong)code_out, 0);
}
struct futex_req { uint32_t val, pad; uint64_t timeout_ticks, nwake; };
ax_long ax_futex(uint32_t *uaddr, int op, uint32_t val, ax_ulong timeout_ticks, ax_ulong nwake) {
    struct futex_req req = { val, 0, (uint64_t)timeout_ticks, (uint64_t)nwake };
    return sys3(53, (ax_ulong)uaddr, (ax_ulong)(ax_long)op, (ax_ulong)&req);
}
ax_long  ax_set_tls(void *ptr)  { return sys1(54, (ax_ulong)ptr); }
ax_ulong ax_clock_ms(void)      { return (ax_ulong)sys0(56); }

/* ---------------- dlopen family (via the crt0-saved table) ---------------- */
struct ax_svctab {
    void       *(*dlopen)(const char *);
    void       *(*dlsym)(void *, const char *);
    int         (*dlclose)(void *);
    const char *(*dlerror)(void);
};
static const char *g_dl_err;   /* SDK-side error (static-binary case) */

void *dlopen(const char *path) {
    struct ax_svctab *t = (struct ax_svctab *)ax_dl_table();
    if (!t) { g_dl_err = "dlopen: static binary (no dynamic linker)"; return NULL; }
    return t->dlopen(path);
}
void *dlsym(void *handle, const char *name) {
    struct ax_svctab *t = (struct ax_svctab *)ax_dl_table();
    if (!t) { g_dl_err = "dlsym: static binary (no dynamic linker)"; return NULL; }
    return t->dlsym(handle, name);
}
int dlclose(void *handle) {
    struct ax_svctab *t = (struct ax_svctab *)ax_dl_table();
    if (!t) { g_dl_err = "dlclose: static binary (no dynamic linker)"; return -1; }
    return t->dlclose(handle);
}
const char *dlerror(void) {
    struct ax_svctab *t = (struct ax_svctab *)ax_dl_table();
    if (!t) {
        const char *e = g_dl_err;
        g_dl_err = NULL;
        return e;
    }
    return t->dlerror();
}

/* ---------------- stdio-lite ---------------- */
struct fmt_out {
    char *buf;          /* NULL = direct to fd 1 */
    size_t cap, len;
};
static void fmt_putc(struct fmt_out *o, char c) {
    if (o->buf) {
        if (o->len + 1 < o->cap) o->buf[o->len] = c;
        o->len++;
    } else {
        char b = c;
        ax_write(1, &b, 1);
        o->len++;
    }
}
static void fmt_puts(struct fmt_out *o, const char *s) {
    if (!s) s = "(null)";
    while (*s) fmt_putc(o, *s++);
}
static void fmt_num(struct fmt_out *o, uint64_t v, int base, int neg,
                    int width, int zero, int upper) {
    char tmp[24];
    int i = 0;
    const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (!v) tmp[i++] = '0';
    while (v) { tmp[i++] = dg[v % (uint64_t)base]; v /= (uint64_t)base; }
    int total = i + (neg ? 1 : 0);
    if (!zero) while (total < width) { fmt_putc(o, ' '); total++; }
    if (neg) fmt_putc(o, '-');
    if (zero) while (total < width) { fmt_putc(o, '0'); total++; }
    while (i > 0) fmt_putc(o, tmp[--i]);
}
static int ax_vformat(struct fmt_out *o, const char *fmt, va_list ap) {
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { fmt_putc(o, *p); continue; }
        p++;
        int zero = 0, left = 0, width = 0, lng = 0;
        if (*p == '0') { zero = 1; p++; }
        if (*p == '-') { left = 1; zero = 0; p++; }
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        if (*p == 'l') { lng = 1; p++; if (*p == 'l') p++; }
        char c = *p;
        if (left) width = -width;
        switch (c) {
        case '%': fmt_putc(o, '%'); break;
        case 'c': fmt_putc(o, (char)va_arg(ap, int)); break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t n = strlen(s);
            if (!left) for (size_t k = n; k < (size_t)width; k++) fmt_putc(o, ' ');
            fmt_puts(o, s);
            if (left) for (size_t k = n; k < (size_t)(-width); k++) fmt_putc(o, ' ');
            break;
        }
        case 'd': case 'i': {
            int64_t v = lng ? va_arg(ap, int64_t) : va_arg(ap, int);
            fmt_num(o, v < 0 ? (uint64_t)(-v) : (uint64_t)v, 10, v < 0, width, zero, 0);
            break;
        }
        case 'u':
            fmt_num(o, lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned), 10, 0, width, zero, 0);
            break;
        case 'x': case 'X':
            fmt_num(o, lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned), 16, 0, width, zero, c == 'X');
            break;
        case 'p':
            fmt_puts(o, "0x");
            fmt_num(o, (uint64_t)va_arg(ap, void *), 16, 0, width, zero, 0);
            break;
        default:
            fmt_putc(o, '%');
            if (c) fmt_putc(o, c);
            break;
        }
        if (left) width = 0;
    }
    return (int)o->len;
}
int ax_printf(const char *fmt, ...) {
    struct fmt_out o = { NULL, 0, 0 };
    va_list ap;
    va_start(ap, fmt);
    int n = ax_vformat(&o, fmt, ap);
    va_end(ap);
    return n;
}
int ax_snprintf(char *buf, size_t cap, const char *fmt, ...) {
    struct fmt_out o = { buf, cap, 0 };
    va_list ap;
    va_start(ap, fmt);
    int n = ax_vformat(&o, fmt, ap);
    va_end(ap);
    if (buf && cap) buf[o.len < cap ? o.len : cap - 1] = 0;
    return n;
}
int ax_puts(const char *s) {
    size_t n = strlen(s);
    ax_write(1, s, n);
    return (int)n;
}
int ax_putchar(int c) {
    char b = (char)c;
    ax_write(1, &b, 1);
    return c;
}
