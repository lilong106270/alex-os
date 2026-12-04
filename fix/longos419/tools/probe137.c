/* probe137 — o109 second isolation: p132's mmap worker EXACTLY, single
 * thread, no fork, no other workers. Small cycle (4K..256K eager,
 * pattern + mprotect toggles) + big cycle (32MiB PROT_NONE lazy,
 * mprotect 4K RW, write+verify) interleaved, 5000 iterations.
 * probe136 (big-only) ran 2000/2000 clean, so if this fails the leak
 * is in the small+big interleaving (free-list fragmentation/drop);
 * if it passes clean, the smoke failure needs the fork/concurrency mix.
 * Any syscall failure prints P137 FAIL and exits 1; DONE at 5000. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/mman.h>
int main(void){
  setvbuf(stdout, NULL, _IONBF, 0);
  unsigned seed = 12345;
  for(int i = 0; i < 5000; i++){
    size_t sz = 4096 * (1 + (rand_r(&seed) % 64));
    unsigned char* p = (unsigned char*)mmap(0, sz, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(p == MAP_FAILED){ printf("P137 FAIL iter=%d call=mmap-small errno=%d\n", i, errno); return 1; }
    p[0] = 0xA5; p[sz/2] = 0x5A; p[sz-1] = 0xC3;
    if(mprotect(p, sz, PROT_READ) != 0){ printf("P137 FAIL iter=%d call=mprotect-ro errno=%d\n", i, errno); return 1; }
    if(p[0] != 0xA5 || p[sz/2] != 0x5A || p[sz-1] != 0xC3){ printf("P137 FAIL iter=%d call=verify-small\n", i); return 1; }
    if(mprotect(p, sz, PROT_READ|PROT_WRITE) != 0){ printf("P137 FAIL iter=%d call=mprotect-rw errno=%d\n", i, errno); return 1; }
    p[0] = 0x11;
    if(munmap(p, sz) != 0){ printf("P137 FAIL iter=%d call=munmap-small errno=%d\n", i, errno); return 1; }
    unsigned char* q = (unsigned char*)mmap(0, 32u<<20, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(q == MAP_FAILED){ printf("P137 FAIL iter=%d call=mmap-big errno=%d\n", i, errno); return 1; }
    if(mprotect(q, 4096, PROT_READ|PROT_WRITE) != 0){ printf("P137 FAIL iter=%d call=mprotect-big errno=%d\n", i, errno); return 1; }
    q[0] = 0x77;
    if(q[0] != 0x77){ printf("P137 FAIL iter=%d call=verify-big\n", i); return 1; }
    if(munmap(q, 32u<<20) != 0){ printf("P137 FAIL iter=%d call=munmap-big errno=%d\n", i, errno); return 1; }
    if(i % 500 == 499) printf("P137 PROGRESS iter=%d\n", i+1);
  }
  printf("P137 DONE iters=5000\n");
  return 0;
}
