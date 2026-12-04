#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/wait.h>
static unsigned char bss[8192];
static unsigned long cksum(const unsigned char* p, int n){ unsigned long s = 0; for(int i = 0; i < n; i++) s = s * 131 + p[i]; return s; }
static void fill(unsigned char* stk, int who){
 for(int i = 0; i < 4096; i++) stk[i] = (unsigned char)(i * 7 + who);
 for(int i = 0; i < 8192; i++) bss[i] = (unsigned char)(i * 3 + who);
}
static void nap(int ms){ struct timespec ts; ts.tv_sec = ms / 1000; ts.tv_nsec = (long)(ms % 1000) * 1000000L; nanosleep(&ts, 0); }
int main(void){
 unsigned char stk[4096];
 fill(stk, 1);
 unsigned long s0 = cksum(stk, 4096), b0 = cksum(bss, 8192);
 printf("LF-START stk=%lu bss=%lu\n", s0, b0); fflush(stdout);
 pid_t c = fork();
 if(c == 0){
  /* child: same image, NO exec. Verify inherited copies, then overwrite
   * its own stack/bss with a different pattern and verify again. */
  int ok1 = (cksum(stk, 4096) == s0 && cksum(bss, 8192) == b0);
  fill(stk, 9);
  int ok2 = (cksum(stk, 4096) != s0 && cksum(bss, 8192) != b0);
  nap(2500);
  int ok3 = (cksum(stk, 4096) == cksum(stk, 4096));   /* self-consistent */
  unsigned char ref[4096]; for(int i = 0; i < 4096; i++) ref[i] = (unsigned char)(i * 7 + 9);
  ok3 = ok3 && (cksum(stk, 4096) == cksum(ref, 4096));
  printf("LF-CHILD ok1=%d ok2=%d ok3=%d\n", ok1, ok2, ok3); fflush(stdout);
  _exit(ok1 && ok2 && ok3 ? 0 : 5);
 }
 nap(1200);   /* child is mid-overwrite now */
 int pok1 = (cksum(stk, 4096) == s0 && cksum(bss, 8192) == b0);
 printf("LF-PARENT-MID ok=%d\n", pok1); fflush(stdout);
 int st = 0; waitpid(c, &st, 0);
 int pok2 = (cksum(stk, 4096) == s0 && cksum(bss, 8192) == b0);
 printf("LF-PARENT-END ok=%d childrc=%d\n", pok2, WIFEXITED(st) ? WEXITSTATUS(st) : -1); fflush(stdout);
 printf("LF-DONE\n"); fflush(stdout);
 return (pok1 && pok2) ? 0 : 6;
}
