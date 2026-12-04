#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
static volatile unsigned long long magic = 0xB5B5BBBB22220002ULL;
static unsigned char bss[8192];
static unsigned long cksum(const unsigned char* p, int n){ unsigned long s = 0; for(int i = 0; i < n; i++) s = s * 131 + p[i]; return s; }
int main(void){
 unsigned char stk[4096];
 for(int i = 0; i < 4096; i++) stk[i] = (unsigned char)(i * 11 + 5);
 for(int i = 0; i < 8192; i++) bss[i] = (unsigned char)(i * 13 + 7);
 printf("B-START magic=%llx stk=%lu bss=%lu\n", (unsigned long long)magic, cksum(stk, 4096), cksum(bss, 8192));
 fflush(stdout);
 for(int k = 0; k < 4; k++){
  struct timespec ts; ts.tv_sec = 1; ts.tv_nsec = 0; nanosleep(&ts, 0);
  printf("B-T%d magic=%llx stk=%lu bss=%lu\n", k, (unsigned long long)magic, cksum(stk, 4096), cksum(bss, 8192));
  fflush(stdout);
 }
 printf("B-DONE\n"); fflush(stdout);
 return 0;
}
