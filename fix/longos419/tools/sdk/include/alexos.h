/* alexos.h — Alex OS native API 1.0, C bindings (developer platform v1, N7).
 *
 * Frozen ABI (see dev-platform-v1/alexos-api-1.0.md): int 0x80, call
 * number in rax, arguments in rcx/rdx/rsi (r8 for two calls). libalexos
 * shields that non-SysV order behind the plain C signatures below.
 *
 * Error convention: no errno. Syscall wrappers return the kernel value
 * verbatim: -1 on failure unless a call documents otherwise (negative
 * codes -2/-11/-12/-110 are meaningful for wait/thread_create/futex).
 * All timeouts are in TICKS (1 tick = 10 ms) unless a name says _ms.
 * Paths are resolved against the process cwd; max path 127 bytes.
 */
#ifndef ALEXOS_H
#define ALEXOS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int64_t  ax_long;
typedef uint64_t ax_ulong;

/* ---------------- version query (28) ---------------- */
#define AX_FEAT_MEMORY   (1u << 0)   /* mmap/munmap/mprotect      (N2) */
#define AX_FEAT_SOCKET   (1u << 1)   /* sockets 60-68             (N3) */
#define AX_FEAT_CANVAS   (1u << 2)   /* canvas + ext GUI events   (N4) */
#define AX_FEAT_THREADS  (1u << 3)   /* threads + futex + clock_ms(N5) */
#define AX_FEAT_DYNLINK  (1u << 4)   /* ld-alexos dynamic linking (N6) */

/* Returns (API_LEVEL << 32) | feature bits for type 0, else -1. */
ax_ulong ax_api_query(ax_ulong type);
static inline unsigned ax_api_level(void)  { return (unsigned)(ax_api_query(0) >> 32); }
static inline uint32_t ax_features(void)   { return (uint32_t)ax_api_query(0); }

/* ---------------- process & basics ---------------- */
void     ax_exit(int code) __attribute__((noreturn));            /* 0  */
ax_long  ax_write(int fd, const void *buf, size_t len);          /* 1  */
int      ax_read_key(void);                                      /* 2  */
ax_ulong ax_ticks(void);                                         /* 3  */
int      ax_getpid(void);                                        /* 7  */
ax_long  ax_sleep(ax_ulong ticks);                               /* 8  */
ax_long  ax_yield(void);                                         /* 9  */
ax_long  ax_spawn(const char *path, const char *args);           /* 10 */
/* wait: exit code, -2 = still running, -1 = no such/reaped. Non-blocking. */
ax_long  ax_wait(int tid);                                       /* 11 */
ax_long  ax_kill(int tid, int sig);                              /* 19 */

struct ax_uname { char field[5][32]; };  /* sysname,nodename,release,version,machine */
ax_long  ax_uname(struct ax_uname *out);                         /* 20 */
struct ax_time { uint32_t year, mon, day, hour, min, sec; };
ax_long  ax_time(struct ax_time *out);                           /* 21 */
struct ax_sysinfo { uint64_t mem_total, mem_free, uptime_ticks, nproc; };
ax_long  ax_sysinfo(struct ax_sysinfo *out);                     /* 22 */
/* Kernel HMAC-DRBG CSPRNG (P7 long tail): cryptographic. */
ax_long  ax_getrandom(void *buf, size_t len);                    /* 26 */
struct ax_procinfo { uint32_t tid, state; char name[12]; uint64_t switches; };
ax_long  ax_procinfo(ax_ulong index, struct ax_procinfo *out);   /* 33 */

/* spawn with redirected standard fds: stdpack has one byte per fd
 * (fd0 first); byte = child fd's source (parent fd + 1), 0 = default. */
ax_long  ax_spawn2(const char *path, const char *args, ax_ulong stdpack); /* 31 */
ax_long  ax_spawn3(const char *path, const char *args, ax_ulong stdpack,
                   const char *envblock);                                 /* 34 */

/* ---------------- files ---------------- */
/* open flags: only bits 0x643 are honoured. */
#define AX_O_RDONLY 0
#define AX_O_WRONLY 1
#define AX_O_RDWR   2
#define AX_O_CREAT  0x040
#define AX_O_TRUNC  0x200
#define AX_O_APPEND 0x400

ax_long  ax_open(const char *path, ax_ulong flags);              /* 4  */
ax_long  ax_read(int fd, void *buf, size_t len);                 /* 5  */
ax_long  ax_close(int fd);                                       /* 6  */
struct ax_stat { uint64_t size, is_dir, mode; };
ax_long  ax_stat(const char *path, struct ax_stat *out);         /* 12 */
ax_long  ax_mkdir(const char *path);                             /* 13 */
ax_long  ax_unlink(const char *path);                            /* 14 */
ax_long  ax_rmdir(const char *path);                             /* 15 */
ax_long  ax_rename(const char *oldp, const char *newp);          /* 16 */
ax_long  ax_chdir(const char *path);                             /* 17 */
ax_long  ax_getcwd(char *buf, size_t len);                       /* 18 */
struct ax_dirent { char name[64]; uint64_t size, is_dir; };
ax_long  ax_getdents(ax_ulong index, const char *path,
                     struct ax_dirent *out);                     /* 23 */
#define AX_SEEK_SET 0
#define AX_SEEK_CUR 1
#define AX_SEEK_END 2
ax_long  ax_lseek(int fd, ax_long off, ax_ulong whence);        /* 24 */
ax_long  ax_chmod(const char *path, ax_ulong mode);              /* 25 */
ax_long  ax_fstat(int fd, struct ax_stat *out);                  /* 27 */
ax_long  ax_pipe(int fds_out[2]);                                /* 30 */
ax_long  ax_dup2(int oldfd, int newfd);                          /* 32 */

/* ---------------- graphics ---------------- */
struct ax_gui_req { char title[28]; uint32_t x, y, w, h; };
ax_long  ax_gui_open(const struct ax_gui_req *req);              /* 40 */
struct ax_rect_req { int32_t x, y, w, h; uint32_t color; };
ax_long  ax_gui_rect(int win, const struct ax_rect_req *req);    /* 41 */
struct ax_text_req { int32_t x, y; uint32_t color; char s[48]; };
ax_long  ax_gui_text(int win, const struct ax_text_req *req);    /* 42 */
struct ax_event { uint32_t type, x, y; };
ax_long  ax_gui_event(int win, struct ax_event *out);            /* 43 */
ax_long  ax_gui_close(int win);                                  /* 44 */

/* event types (43: only 1/2; 84: all five) */
#define AX_EV_EXPOSE        1
#define AX_EV_CLICK         2
#define AX_EV_KEY           3
#define AX_EV_MOUSE         4
#define AX_EV_CLOSE_REQUEST 5

ax_long  ax_gui_canvas_set(int win, ax_ulong w, ax_ulong h);     /* 80 */
struct ax_canvas_req { int32_t x, y, w, h; };
ax_long  ax_gui_canvas_write(int win, const struct ax_canvas_req *req,
                             const uint32_t *pixels);            /* 81 */
ax_long  ax_gui_canvas_show(int win);                            /* 82 */
struct ax_text2_req { int32_t x, y, size; uint32_t color; char utf8[120]; };
ax_long  ax_gui_text2(int win, const struct ax_text2_req *req);  /* 83 */
struct ax_event2 { uint32_t type, x, y, key; };
/* First call switches the window into extended-event mode (see API doc
 * section 3.3). Returns event type, 0 on timeout, -1 on error. */
ax_long  ax_gui_event_wait(int win, struct ax_event2 *out,
                           ax_ulong timeout_ticks);              /* 84 */

/* ---------------- one-shot HTTP ---------------- */
/* Plain HTTP GET, body up to cap (<=16384) bytes into out. No HTTPS. */
ax_long  ax_http_get(ax_ulong cap, const char *url, void *out);  /* 45 */

/* ---------------- memory (46-48) ---------------- */
#define AX_PROT_NONE  0
#define AX_PROT_READ  1   /* placeholder: user pages are always readable */
#define AX_PROT_WRITE 2   /* enforced by the PTE RW bit */
#define AX_PROT_EXEC  4   /* accepted, not enforced (no NX) */
/* Anonymous private mapping, eagerly populated with zero pages; the
 * address is chosen by the kernel (hint ignored). NULL on failure. */
void    *ax_mmap(size_t len, int prot);                          /* 46 */
ax_long  ax_munmap(void *addr, size_t len);                      /* 47 */
ax_long  ax_mprotect(void *addr, size_t len, int prot);          /* 48 */

/* ---------------- sockets (60-68) ---------------- */
#define AX_SOCK_TCP 1
#define AX_SOCK_UDP 2
ax_long  ax_sock_socket(int kind);                               /* 60 */
/* ip as a u32 with the first octet in the most significant byte:
 * 127.0.0.1 = 0x7F000001 (the form dns_resolve returns, too). */
#define AX_IPV4(a,b,c,d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | \
                          ((uint32_t)(c) << 8) | ((uint32_t)(d)))
ax_long  ax_sock_connect(int fd, uint32_t ip, ax_ulong port);    /* 61 */
ax_long  ax_sock_bind(int fd, ax_ulong port);                    /* 62 */
ax_long  ax_sock_listen(int fd);                                 /* 63 */
ax_long  ax_sock_accept(int fd, ax_ulong timeout_ticks);         /* 64 */
/* TCP ignores ip/port (stream send). UDP sends one datagram. */
ax_long  ax_sock_sendto(int fd, uint32_t ip, uint32_t port,
                        const void *buf, size_t len);            /* 65 */
struct ax_sockaddr { uint32_t ip, port; };
/* Returns bytes, 0 = no data within budget (NOT eof for TCP), -1 err. */
ax_long  ax_sock_recvfrom(int fd, void *buf, size_t cap,
                          ax_ulong timeout_ticks,
                          struct ax_sockaddr *src_out);          /* 66 */
ax_long  ax_dns_resolve(const char *name, uint32_t *ip_out);     /* 67 */
struct ax_pollfd { int32_t fd, events, revents, pad; };
#define AX_POLLIN  1
#define AX_POLLOUT 4
ax_long  ax_poll(struct ax_pollfd *items, ax_ulong n,
                 ax_ulong timeout_ticks);                        /* 68 */

/* ---------------- threads & sync (50-56) ---------------- */
/* Thread entry: receives arg in the first parameter. It must NOT
 * return (the entry frame has no return address); end with
 * ax_thread_exit(). */
typedef void (*ax_thread_fn)(ax_ulong arg);
/* stack_top 0 = kernel maps a fresh 1 MiB stack (no guard page).
 * Returns handle, -11 full/over the 16-per-process cap, -12 alloc
 * failure, -1 bad fn/stack_top. */
ax_long  ax_thread_create(ax_thread_fn fn, void *stack_top,
                          ax_ulong arg, void *tls_ptr);          /* 50 */
void     ax_thread_exit(int code) __attribute__((noreturn));     /* 51 */
/* Blocks until the thread exits, then reclaims it and stores its exit
 * code. v1 has NO join timeout: a thread that never exits blocks the
 * joiner forever. Joining the main thread returns -1. */
ax_long  ax_thread_join(ax_long handle, ax_long *code_out);      /* 52 */

#define AX_FUTEX_WAIT 0
#define AX_FUTEX_WAKE 1
/* Raw form. WAIT: -11 if *uaddr != val on entry, 0/-110 (timeout) on
 * wake paths; spurious wakeups are legal — the WORD is the only truth,
 * always loop on it. WAKE returns the real number woken. */
ax_long  ax_futex(uint32_t *uaddr, int op, uint32_t val,
                  ax_ulong timeout_ticks, ax_ulong nwake);       /* 53 */
static inline ax_long ax_futex_wait(uint32_t *uaddr, uint32_t val,
                                    ax_ulong timeout_ticks) {
    return ax_futex(uaddr, AX_FUTEX_WAIT, val, timeout_ticks, 0);
}
static inline ax_long ax_futex_wake(uint32_t *uaddr, ax_ulong nwake) {
    return ax_futex(uaddr, AX_FUTEX_WAKE, 0, 0, nwake);
}
ax_long  ax_set_tls(void *ptr);                                  /* 54 */
/* Monotonic milliseconds (tick count x 10). Not wall-clock time. */
ax_ulong ax_clock_ms(void);                                      /* 56 */

/* ---------------- dynamic linking (N6, user-space) ---------------- */
/* Provided by ld-alexos through the service table crt0 saves at entry.
 * In a static binary (or before crt0 runs) dlopen returns NULL and
 * dlerror reports "static binary". dlclose only drops the reference
 * count; objects are never unmapped in v1. RTLD_* flags do not exist:
 * binding is always eager and scope always global. */
void       *dlopen(const char *path);
void       *dlsym(void *handle, const char *name);   /* NULL handle = global */
int         dlclose(void *handle);
const char *dlerror(void);                           /* read clears */
/* Non-NULL in dynamically linked programs, NULL in static ones. */
void       *ax_dl_table(void);

/* ---------------- minimal libc ---------------- */
void  *memcpy(void *dst, const void *src, size_t n);
void  *memmove(void *dst, const void *src, size_t n);
void  *memset(void *dst, int c, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t max);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
char  *strcpy(char *dst, const char *src);
char  *strncpy(char *dst, const char *src, size_t n);
char  *strcat(char *dst, const char *src);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);
char  *strstr(const char *hay, const char *needle);

/* malloc over ax_mmap arenas. free() of a large block unmaps it;
 * small blocks go to a coalescing free list. Not thread-safe in v1
 * (guard it with a futex mutex if several threads allocate). */
void  *malloc(size_t n);
void  *calloc(size_t n, size_t sz);
void  *realloc(void *p, size_t n);
void   free(void *p);

/* stdio-lite: writes to fd 1 (the console). Supports %d %i %u %x %X
 * %p %s %c %%, an optional '0'/'-' flag, a decimal field width and the
 * 'l' length modifier. Returns the number of bytes written. */
int    ax_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int    ax_snprintf(char *buf, size_t cap, const char *fmt, ...)
           __attribute__((format(printf, 3, 4)));
int    ax_puts(const char *s);          /* no trailing newline added */
int    ax_putchar(int c);

#ifdef __cplusplus
}
#endif
#endif /* ALEXOS_H */
