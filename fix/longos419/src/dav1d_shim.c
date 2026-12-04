/* dav1d_shim.c — the libc/pthread surface the vendored dav1d needs
 * on Alex OS, beyond what lib.c + qjs_shim.c already provide.
 *
 * Threading: the port runs dav1d single-threaded by contract
 * (Dav1dSettings.n_threads = 1 in av1dec.c; lib.c only calls
 * pthread_create when n_tc > 1). Mutex/cond operations are no-ops —
 * semantically exact because every protected datum is only touched
 * by the calling thread in this configuration. pthread_create is a
 * loud stub: if a future settings change ever reaches it, the
 * serial log says so and dav1d_open fails cleanly.
 *
 * Aligned allocation: mem.h's DAV1D_ALIGNED_ALLOC_PORT branch.
 * dav1d's aligned buffers are released with plain free() semantics
 * on the dav1d side (dav1d_free_aligned_internal), and the kernel
 * free() (qjs_shim.c) requires its own header in front of the user
 * pointer. The shim therefore allocates through malloc() with
 * padding and stores the original malloc pointer in the 16 bytes
 * before the aligned pointer; the free hook recovers it.
 *
 * (qsort/llabs/abs already live in qjs_shim.c.) Also here: the
 * assert-fail sink for non-NDEBUG builds. */
#include "types.h"
#include "serial.h"

extern void *malloc(u64);
extern void free(void *);
extern void *memcpy(void *, const void *, u64);

/* ---------------- pthread (no-op surface) ---------------- */
typedef struct { int dummy; } pthread_mutex_t;
typedef struct { int dummy; } pthread_cond_t;
typedef struct { int dummy; } pthread_attr_t;
typedef struct { volatile int done; } pthread_once_t;
typedef unsigned long pthread_t;
typedef struct { int dummy; } pthread_mutexattr_t;
typedef struct { int dummy; } pthread_condattr_t;

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) { (void)m; (void)a; return 0; }
int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
int pthread_mutex_lock(pthread_mutex_t *m) { (void)m; return 0; }
int pthread_mutex_unlock(pthread_mutex_t *m) { (void)m; return 0; }
int pthread_mutex_trylock(pthread_mutex_t *m) { (void)m; return 0; }
int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a) { (void)c; (void)a; return 0; }
int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
int pthread_cond_signal(pthread_cond_t *c) { (void)c; return 0; }
int pthread_cond_broadcast(pthread_cond_t *c) { (void)c; return 0; }
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { (void)c; (void)m; return 0; }
int pthread_once(pthread_once_t *once, void (*init_routine)(void)) {
    if (!once->done) { init_routine(); once->done = 1; }
    return 0;
}
int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*start)(void *), void *arg) {
    (void)t; (void)a; (void)start; (void)arg;
    serial_text("[DAV1D] pthread_create called - port contract violated\r\n");
    return 11; /* EAGAIN */
}
int pthread_join(pthread_t t, void **res) { (void)t; if (res) *res = 0; return 0; }
pthread_t pthread_self(void) { return 0; }
int pthread_attr_init(pthread_attr_t *a) { (void)a; return 0; }
int pthread_attr_destroy(pthread_attr_t *a) { (void)a; return 0; }
int pthread_attr_setstacksize(pthread_attr_t *a, u64 sz) { (void)a; (void)sz; return 0; }
int pthread_setname_np(pthread_t t, const char *name) { (void)t; (void)name; return 0; }
int prctl(int option, ...) { (void)option; return 0; }

/* ---------------- aligned allocation (mem.h port hooks) ------- */
void *dav1d_port_alloc_aligned(const u64 sz, const u64 align) {
    u64 al = align < 16 ? 16 : align;
    void *raw = malloc(sz + al + 16);
    if (!raw) return 0;
    u64 a = ((u64)raw + 16 + al - 1) & ~(al - 1);
    ((void **)a)[-1] = raw;
    return (void *)a;
}
void dav1d_port_free_aligned(void *ptr) {
    if (ptr) free(((void **)ptr)[-1]);
}

/* ---------------- misc libc bits ---------------- */
/* llabs and qsort already exist in qjs_shim.c; do not duplicate. */

void dav1d_shim_assert_fail(const char *expr, const char *file, int line) {
    (void)expr; (void)file; (void)line;
    serial_text("[DAV1D] assert failed\r\n");
    for (;;) { }
}
