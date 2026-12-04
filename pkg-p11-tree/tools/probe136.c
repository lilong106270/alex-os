/* probe136 — o109: isolate the p132 big-reservation cycle, single-threaded.
 * mmap 32MiB PROT_NONE -> mprotect first 4K RW -> write+verify -> munmap,
 * 2000 iterations. Any syscall failure prints P136 FAIL and exits 1.
 * A fault on the q[0] write kills the process (no DONE marker) — the
 * harness reports that as FAIL with the serial FAULT line as evidence. */
#define _GNU_SOURCE
#include <stdio.h>
#include <errno.h>
#include <sys/mman.h>
int main(void){
  setvbuf(stdout, NULL, _IONBF, 0);
  for(int i = 0; i < 2000; i++){
    unsigned char* q = (unsigned char*)mmap(0, 32u<<20, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if(q == MAP_FAILED){ printf("P136 FAIL iter=%d call=mmap errno=%d\n", i, errno); return 1; }
    if(mprotect(q, 4096, PROT_READ|PROT_WRITE) != 0){ printf("P136 FAIL iter=%d call=mprotect errno=%d\n", i, errno); return 1; }
    q[0] = 0x77;
    if(q[0] != 0x77){ printf("P136 FAIL iter=%d call=verify\n", i); return 1; }
    if(munmap(q, 32u<<20) != 0){ printf("P136 FAIL iter=%d call=munmap errno=%d\n", i, errno); return 1; }
    if(i % 200 == 199) printf("P136 PROGRESS iter=%d\n", i+1);
  }
  printf("P136 DONE iters=2000\n");
  return 0;
}
