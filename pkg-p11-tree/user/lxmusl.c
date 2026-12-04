/* O38-2: a real musl-libc static program. Built with musl-gcc -static.
   Exercises the libc runtime for real: TLS setup (arch_prctl FS),
   set_tid_address/robust_list, malloc via brk (small) and mmap
   (300 KB > musl's mmap threshold), stdio via writev/readv, fopen via
   openat, buffered output flushed at exit. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void){
    printf("MUSL HELLO %d\n", 42);
    char *small = malloc(1000);
    char *big = malloc(300000);
    if(!small || !big){ puts("MUSL MALLOC FAIL"); return 2; }
    strcpy(small, "brk-ok");
    strcpy(big, "musl-malloc-ok");
    FILE *f = fopen("LMUSL.TXT", "w");
    if(!f){ puts("MUSL FOPEN FAIL"); return 3; }
    fprintf(f, "MUSL FILE %s %s\n", small, big);
    fclose(f);
    free(small);
    free(big);
    puts("MUSL DONE");
    return 0;
}
