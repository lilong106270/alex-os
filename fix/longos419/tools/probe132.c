/* probe132 — o105 multithread stress + soak worker (musl static).
 * Mixed load, everything self-verifying; prints progress ticks and a
 * final verdict. Usage: p132 [seconds]
 * Workers:
 *  - 4 mutex-counter threads: shared counter must end exact
 *  - 2 futex ping-pong pairs: sequence must strictly advance
 *  - 1 fork-churn thread: children exit with code i%50, parent verifies
 *  - 1 mmap churn thread: rsv/mprotect/munmap cycles with pattern verify
 *  - 1 file churn thread: write/readback checksum on ext2 files
 *  - 1 pipe churn thread: socketpair/pipe byte-stream checksum
 *  - detached-thread spawner: atomic completion count must match spawns
 * Any mismatch increments errs (printed on ticks). Exit 0 iff errs==0.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/socket.h>
#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#include <sys/syscall.h>
#include <time.h>

static _Atomic long errs = 0;
static _Atomic int stopflag = 0;
static long t_end;

static long now_s(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec; }

/* --- mutex counter --- */
static pthread_mutex_t cmut = PTHREAD_MUTEX_INITIALIZER;
static long ccounter = 0;
static _Atomic long cexpected = 0;
static void* counter_worker(void*){
  while(!atomic_load(&stopflag)){
    for(int k = 0; k < 200; k++){
      pthread_mutex_lock(&cmut); ccounter++; pthread_mutex_unlock(&cmut);
      atomic_fetch_add(&cexpected, 1);
    }
  }
  return 0;
}

/* --- cond ping-pong (futex via glibc mutex/cond) --- */
static pthread_mutex_t ppmut = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ppcond = PTHREAD_COND_INITIALIZER;
static long pp_turn = 0;
static _Atomic long pp_rounds = 0;
static void* pp_worker(void* arg){
  long parity = (long)arg;
  pthread_mutex_lock(&ppmut);
  while(!atomic_load(&stopflag)){
    while(pp_turn % 2 != parity && !atomic_load(&stopflag)) pthread_cond_wait(&ppcond, &ppmut);
    if(atomic_load(&stopflag)) break;
    pp_turn++;
    if(parity == 1) atomic_fetch_add(&pp_rounds, 1);
    pthread_cond_broadcast(&ppcond);
  }
  pthread_mutex_unlock(&ppmut);
  return 0;
}

/* --- fork churn --- */
static void* fork_worker(void*){
  long i = 0;
  while(!atomic_load(&stopflag)){
    i++;
    pid_t p = fork();
    if(p == 0){ _exit((int)(i % 50)); }
    if(p < 0){ if(errno != EAGAIN) atomic_fetch_add(&errs, 1); usleep(1000); continue; }
    int st; pid_t w = waitpid(p, &st, 0);
    if(w != p || !WIFEXITED(st) || WEXITSTATUS(st) != (int)(i % 50)) atomic_fetch_add(&errs, 1);
  }
  return 0;
}

/* --- mmap churn --- */
static void* mmap_worker(void*){
  unsigned seed = 12345;
  while(!atomic_load(&stopflag)){
    size_t sz = 4096 * (1 + (rand_r(&seed) % 64));           /* 4K..256K */
    unsigned char* p = (unsigned char*)mmap(0, sz, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(p == MAP_FAILED){ atomic_fetch_add(&errs, 1); continue; }
    p[0] = 0xA5; p[sz/2] = 0x5A; p[sz-1] = 0xC3;
    if(mprotect(p, sz, PROT_READ) != 0) atomic_fetch_add(&errs, 1);
    if(p[0] != 0xA5 || p[sz/2] != 0x5A || p[sz-1] != 0xC3) atomic_fetch_add(&errs, 1);
    if(mprotect(p, sz, PROT_READ|PROT_WRITE) != 0) atomic_fetch_add(&errs, 1);
    p[0] = 0x11;
    if(munmap(p, sz) != 0) atomic_fetch_add(&errs, 1);
    /* big lazy reservation cycle */
    unsigned char* q = (unsigned char*)mmap(0, 32u<<20, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(q == MAP_FAILED){ atomic_fetch_add(&errs, 1); continue; }
    if(mprotect(q, 4096, PROT_READ|PROT_WRITE) != 0) atomic_fetch_add(&errs, 1);
    q[0] = 0x77; if(q[0] != 0x77) atomic_fetch_add(&errs, 1);
    if(munmap(q, 32u<<20) != 0) atomic_fetch_add(&errs, 1);
  }
  return 0;
}

/* --- file churn --- */
static void* file_worker(void*){
  char path[64]; snprintf(path, sizeof path, "/tmp/soak-file-%ld", (long)getpid());
  unsigned char buf[8192], rb[8192];
  long iter = 0;
  while(!atomic_load(&stopflag)){
    iter++;
    for(size_t i = 0; i < sizeof buf; i++) buf[i] = (unsigned char)((i * 31 + iter) & 0xFF);
    int fd = open(path, O_CREAT|O_TRUNC|O_WRONLY, 0644);
    if(fd < 0){ atomic_fetch_add(&errs, 1); continue; }
    if(write(fd, buf, sizeof buf) != (ssize_t)sizeof buf) atomic_fetch_add(&errs, 1);
    if(close(fd) != 0) atomic_fetch_add(&errs, 1);
    fd = open(path, O_RDONLY);
    if(fd < 0){ atomic_fetch_add(&errs, 1); continue; }
    ssize_t n = read(fd, rb, sizeof rb);
    if(n != (ssize_t)sizeof rb || memcmp(buf, rb, sizeof buf) != 0) atomic_fetch_add(&errs, 1);
    close(fd);
  }
  unlink(path);
  return 0;
}

/* --- pipe churn --- */
static void* pipe_worker(void*){
  unsigned char buf[4096], rb[4096];
  long iter = 0;
  while(!atomic_load(&stopflag)){
    iter++;
    int sv[2];
    if(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0){ atomic_fetch_add(&errs, 1); continue; }
    for(size_t i = 0; i < sizeof buf; i++) buf[i] = (unsigned char)((i * 17 + iter) & 0xFF);
    if(write(sv[0], buf, sizeof buf) != (ssize_t)sizeof buf) atomic_fetch_add(&errs, 1);
    ssize_t got = 0;
    while(got < (ssize_t)sizeof rb){ ssize_t n = read(sv[1], rb + got, sizeof rb - got); if(n <= 0) break; got += n; }
    if(got != (ssize_t)sizeof rb || memcmp(buf, rb, sizeof buf) != 0) atomic_fetch_add(&errs, 1);
    close(sv[0]); close(sv[1]);
  }
  return 0;
}

/* --- detached spawner --- */
static _Atomic long det_done = 0, det_spawned = 0;
static void* det_worker(void*){ atomic_fetch_add(&det_done, 1); return 0; }
static void* spawner_worker(void*){
  while(!atomic_load(&stopflag)){
    pthread_t t; pthread_attr_t a; pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if(pthread_create(&t, &a, det_worker, 0) == 0) atomic_fetch_add(&det_spawned, 1);
    else atomic_fetch_add(&errs, 1);
    pthread_attr_destroy(&a);
    usleep(200);
  }
  return 0;
}

int main(int argc, char** argv){
  long secs = argc > 1 ? atol(argv[1]) : 600;
  t_end = now_s() + secs;
  printf("SOAK-START secs=%ld\n", secs); fflush(stdout);
  pthread_t th[16]; int n = 0;
  for(int i = 0; i < 4; i++) pthread_create(&th[n++], 0, counter_worker, 0);
  pthread_create(&th[n++], 0, pp_worker, (void*)0);
  pthread_create(&th[n++], 0, pp_worker, (void*)1);
  pthread_create(&th[n++], 0, fork_worker, 0);
  pthread_create(&th[n++], 0, mmap_worker, 0);
  pthread_create(&th[n++], 0, file_worker, 0);
  pthread_create(&th[n++], 0, pipe_worker, 0);
  pthread_create(&th[n++], 0, spawner_worker, 0);
  long tick = 0;
  long last_mono = 0;
  while(now_s() < t_end){
    sleep(5);
    tick++;
    long m = now_s();
    if(m < last_mono) atomic_fetch_add(&errs, 1);          /* monotonic must never go backwards */
    last_mono = m;
    printf("SOAK tick=%ld errs=%ld pp=%ld det=%ld/%ld ctr=%ld\n", tick, atomic_load(&errs), atomic_load(&pp_rounds), atomic_load(&det_done), atomic_load(&det_spawned), atomic_load(&cexpected));
    fflush(stdout);
  }
  atomic_store(&stopflag, 1);
  pthread_mutex_lock(&ppmut); pthread_cond_broadcast(&ppcond); pthread_mutex_unlock(&ppmut);
  for(int i = 0; i < n; i++) pthread_join(th[i], 0);
  /* detached stragglers: give them a moment, then compare */
  for(int i = 0; i < 50 && atomic_load(&det_done) < atomic_load(&det_spawned); i++) usleep(20000);
  pthread_mutex_lock(&cmut); long final_ctr = ccounter; pthread_mutex_unlock(&cmut);
  if(final_ctr != atomic_load(&cexpected)){ printf("SOAK counter MISMATCH final=%ld expected=%ld\n", final_ctr, atomic_load(&cexpected)); atomic_fetch_add(&errs, 1); }
  if(atomic_load(&det_done) != atomic_load(&det_spawned)){ printf("SOAK detached MISMATCH done=%ld spawned=%ld\n", atomic_load(&det_done), atomic_load(&det_spawned)); atomic_fetch_add(&errs, 1); }
  if(atomic_load(&pp_rounds) < 100){ printf("SOAK pingpong starved rounds=%ld\n", atomic_load(&pp_rounds)); atomic_fetch_add(&errs, 1); }
  printf("SOAK-END errs=%ld pp=%ld det=%ld ctr=%ld\n", atomic_load(&errs), atomic_load(&pp_rounds), atomic_load(&det_done), final_ctr);
  printf(atomic_load(&errs) == 0 ? "SOAK-VERDICT: PASS\n" : "SOAK-VERDICT: FAIL\n");
  fflush(stdout);
  return atomic_load(&errs) == 0 ? 0 : 1;
}
