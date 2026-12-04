#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
static volatile unsigned long long magic = 0xA5A5AAAA11110001ULL;
static unsigned char bss[8192];
static unsigned long cksum(const unsigned char* p, int n){ unsigned long s = 0; for(int i = 0; i < n; i++) s = s * 131 + p[i]; return s; }
int main(void){
 unsigned char stk[4096];
 for(int i = 0; i < 4096; i++) stk[i] = (unsigned char)(i * 7 + 1);
 for(int i = 0; i < 8192; i++) bss[i] = (unsigned char)(i * 3 + 2);
 printf("A-START magic=%llx stk=%lu bss=%lu\n", (unsigned long long)magic, cksum(stk, 4096), cksum(bss, 8192));
 fflush(stdout);
 for(int k = 0; k < 8; k++){
  struct timespec ts; ts.tv_sec = 1; ts.tv_nsec = 0; nanosleep(&ts, 0);
  printf("A-T%d magic=%llx stk=%lu bss=%lu\n", k, (unsigned long long)magic, cksum(stk, 4096), cksum(bss, 8192));
  fflush(stdout);
 }
 printf("A-DONE\n"); fflush(stdout);
 return 0;
}
