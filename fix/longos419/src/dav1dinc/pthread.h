/* pthread.h shim for the Alex OS dav1d port.
 * The port runs dav1d with Dav1dSettings.n_threads = 1, under which
 * dav1d never calls pthread_create (guarded by n_tc > 1 in lib.c).
 * Mutexes/conds are still initialized and locked around data that is
 * only ever touched by the calling thread, so no-op implementations
 * are semantically exact here. pthread_create/join are provided as
 * loud stubs (return EAGAIN) so an accidental multi-thread request
 * fails visibly instead of silently corrupting state.
 * Implementations live in src/dav1d_shim.c. */
#ifndef DAV1DINC_PTHREAD_H
#define DAV1DINC_PTHREAD_H

#include <stddef.h>

typedef struct { int dummy; } pthread_mutex_t;
typedef struct { int dummy; } pthread_cond_t;
typedef struct { int dummy; } pthread_attr_t;
typedef struct { volatile int done; } pthread_once_t;
typedef unsigned long pthread_t;
typedef struct { int dummy; } pthread_mutexattr_t;
typedef struct { int dummy; } pthread_condattr_t;

#define PTHREAD_MUTEX_INITIALIZER { 0 }
#define PTHREAD_COND_INITIALIZER { 0 }
#define PTHREAD_ONCE_INIT { 0 }

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a);
int pthread_mutex_destroy(pthread_mutex_t *m);
int pthread_mutex_lock(pthread_mutex_t *m);
int pthread_mutex_unlock(pthread_mutex_t *m);
int pthread_mutex_trylock(pthread_mutex_t *m);

int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a);
int pthread_cond_destroy(pthread_cond_t *c);
int pthread_cond_signal(pthread_cond_t *c);
int pthread_cond_broadcast(pthread_cond_t *c);
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);

int pthread_once(pthread_once_t *once, void (*init_routine)(void));
int pthread_create(pthread_t *t, const pthread_attr_t *a,
                   void *(*start)(void *), void *arg);
int pthread_join(pthread_t t, void **res);
pthread_t pthread_self(void);
int pthread_attr_init(pthread_attr_t *a);
int pthread_attr_destroy(pthread_attr_t *a);
int pthread_attr_setstacksize(pthread_attr_t *a, size_t stacksize);
int pthread_setname_np(pthread_t t, const char *name);

#endif /* DAV1DINC_PTHREAD_H */
