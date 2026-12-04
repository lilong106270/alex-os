/* probe135 - o108: mmap VA exhaustion & the o105 tick-2061 freeze hunt.
 * Mode A (fix verifier): mmap/mprotect/touch/munmap churn, 32MB
 *   reservations - burns VA at the o105 rate; only survives long if
 *   the kernel recycles freed VA. Prints progress; main ends it.
 * Mode B (freeze reproducer): one thread leaks 32MB mappings until
 *   ENOMEM, then hammers failing mmaps with no backoff (the o105
 *   spin state); a heartbeat thread prints HB every second. If the
 *   guest wedges like tick-2061, HB stops and the harness times out. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/mman.h>

static volatile int stopf = 0;
static volatile long iters = 0, hbn = 0;

static void* churn(void*){
  while(!stopf){
    unsigned char* q = mmap(0, 32u<<20, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(q == MAP_FAILED){ iters = -1; return 0; }
    if(mprotect(q, 4096, PROT_READ|PROT_WRITE) == 0){ q[0] = 0x77; }
    munmap(q, 32u<<20);
    unsigned char* p = mmap(0, 12288, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(p == MAP_FAILED){ iters = -2; return 0; }
    p[0] = 0xA5; munmap(p, 12288);
    iters++;
  }
  return 0;
}
static void* hammer(void*){
  long n = 0;
  for(;;){
    unsigned char* q = mmap(0, 32u<<20, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(q == MAP_FAILED) break;
    n++;
  }
  printf("P135B EXHAUSTED after %ld chunks\n", n); fflush(stdout);
  for(;;){ mmap(0, 32u<<20, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0); }
  return 0;
}
static void* hb(void*){
  while(!stopf){ sleep(1); hbn++; printf("HB %ld it=%ld\n", hbn, iters); fflush(stdout); }
  return 0;
}
int main(int argc, char** argv){
  int secs = argc > 2 ? atoi(argv[2]) : 120;
  pthread_t t, h;
  if(argc > 1 && argv[1][0] == 'B'){
    printf("P135B START secs=%d\n", secs); fflush(stdout);
    pthread_create(&t, 0, hammer, 0);
    pthread_create(&h, 0, hb, 0);
    sleep(secs);
    stopf = 1;
    printf("P135B-SURVIVED hb=%ld\n", hbn);
    return 0;
  }
  printf("P135A START secs=%d\n", secs); fflush(stdout);
  pthread_create(&t, 0, churn, 0);
  pthread_create(&h, 0, hb, 0);
  sleep(secs);
  stopf = 1;
  sleep(2);
  printf("P135A-DONE iters=%ld hb=%ld\n", iters, hbn);
  return iters > 10000 ? 0 : 1;
}
