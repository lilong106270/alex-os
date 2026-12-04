/* O38-3: payload for disk-loaded, argument-carrying Linux runs.
   Built with musl-gcc's DEFAULT -static output (a static PIE), placed
   on the data disk as MUSL2.ELF and executed via lxrun with args. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv){
    printf("MUSL2 argc=%d\n", argc);
    if(argc > 1) printf("ARGV1=%s\n", argv[1]);
    if(argc > 2) printf("ARGV2=%s\n", argv[2]);
    const char *p = getenv("PATH");
    printf("ENVPATH=%s\n", p ? p : "(null)");
    char *big = malloc(200000);
    if(!big){ puts("MUSL2 MALLOC FAIL"); return 2; }
    strcpy(big, "pie-malloc-ok");
    FILE *f = fopen("LMUSL2.TXT", "w");
    if(!f){ puts("MUSL2 FOPEN FAIL"); return 3; }
    fprintf(f, "MUSL2 FILE %s argc=%d\n", big, argc);
    fclose(f);
    free(big);
    puts("MUSL2 DONE");
    return 0;
}
