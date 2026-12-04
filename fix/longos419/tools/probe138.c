/* probe138 — o109 third isolation: p132's mmap worker + fork worker ONLY,
 * verbatim, two threads, 150 s. probe136 (big-only) and probe137
 * (small+big interleaved) both ran clean single-threaded, so the smoke
 * failure needs the fork mix. Error counters are split so the failure
 * mode reads off the ticks: e_sys = mmap/mprotect/munmap syscall
 * failures, e_pat = pattern-verify mismatches (page corruption),
 * e_fork = fork/wait status mismatches. P138 TICK every 5 s, P138 DONE
 * at the end (verdict = whether any counter is nonzero). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/wait.h>
static atomic_int stopflag;
static atomic_long e_sys, e_pat, e_fork, forks;
static void* mmap_worker(void* arg){
  (void)arg;
  unsigned seed = 12345;
  while(!atomic_load(&stopflag)){
    size_t sz = 4096 * (1 + (rand_r(&seed) % 64));
    unsigned char* p = (unsigned char*)mmap(0, sz, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(p == MAP_FAILED){ atomic_fetch_add(&e_sys, 1); continue; }
    p[0] = 0xA5; p[sz/2] = 0x5A; p[sz-1] = 0xC3;
    if(mprotect(p, sz, PROT_READ) != 0) atomic_fetch_add(&e_sys, 1);
    if(p[0] != 0xA5 || p[sz/2] != 0x5A || p[sz-1] != 0xC3) atomic_fetch_add(&e_pat, 1);
    if(mprotect(p, sz, PROT_READ|PROT_WRITE) != 0) atomic_fetch_add(&e_sys, 1);
    p[0] = 0x11;
    if(munmap(p, sz) != 0) atomic_fetch_add(&e_sys, 1);
    unsigned char* q = (unsigned char*)mmap(0, 32u<<20, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(q == MAP_FAILED){ atomic_fetch_add(&e_sys, 1); continue; }
    if(mprotect(q, 4096, PROT_READ|PROT_WRITE) != 0) atomic_fetch_add(&e_sys, 1);
    q[0] = 0x77; if(q[0] != 0x77) atomic_fetch_add(&e_pat, 1);
    if(munmap(q, 32u<<20) != 0) atomic_fetch_add(&e_sys, 1);
  }
  return 0;
}
static void* fork_worker(void* arg){
  (void)arg;
  for(int i = 0; !atomic_load(&stopflag); i++){
    pid_t p = fork();
    if(p < 0){ if(errno != EAGAIN) atomic_fetch_add(&e_fork, 1); usleep(1000); continue; }
    if(p == 0) _exit(i % 50);
    atomic_fetch_add(&forks, 1);
    int st; pid_t w = waitpid(p, &st, 0);
    if(w != p || !WIFEXITED(st) || WEXITSTATUS(st) != (int)(i % 50)) atomic_fetch_add(&e_fork, 1);
  }
  return 0;
}
int main(void){
  setvbuf(stdout, NULL, _IONBF, 0);
  pthread_t t1, t2;
  pthread_create(&t1, 0, mmap_worker, 0);
  pthread_create(&t2, 0, fork_worker, 0);
  for(int tick = 1; tick <= 30; tick++){
    sleep(5);
    printf("P138 tick=%d e_sys=%ld e_pat=%ld e_fork=%ld forks=%ld\n", tick,
      atomic_load(&e_sys), atomic_load(&e_pat), atomic_load(&e_fork), atomic_load(&forks));
  }
  atomic_store(&stopflag, 1);
  pthread_join(t1, 0); pthread_join(t2, 0);
  printf("P138 DONE e_sys=%ld e_pat=%ld e_fork=%ld forks=%ld\n",
    atomic_load(&e_sys), atomic_load(&e_pat), atomic_load(&e_fork), atomic_load(&forks));
  return 0;
}
