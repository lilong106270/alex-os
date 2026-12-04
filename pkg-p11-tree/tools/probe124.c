/* o104: kill10/kill08 leak isolation, verdict AFTER manager reaped.
   Parent forks manager M, setpgid(M,M); M forks 4 workers that
   pause(); parent kill(-M, sig); parent reaps M; settle; dummy fork
   (triggers the orphan sweep); verdict = workers still answering
   kill(pid, 0). Host: init reaps reparented zombies -> 0 left. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <sys/wait.h>
#include <string.h>
static int alive(pid_t p){ return kill(p, 0) == 0; }
int main(void){
 for(int r = 0; r < 2; r++){
  int sig = r == 0 ? SIGQUIT : SIGKILL;
  int fds[2]; if(pipe(fds) != 0){ printf("P124 pipe fail\n"); return 1; }
  pid_t m = fork();
  if(m == 0){
   close(fds[0]);
   while(getpgrp() != getpid()) usleep(1000);   /* wait until parent's setpgid lands: workers must be born into M's group */
   pid_t w[4];
   for(int i = 0; i < 4; i++){ pid_t p = fork(); if(p == 0){ close(fds[1]); pause(); _exit(0); } w[i] = p; }
   (void)!write(fds[1], w, sizeof(w));
   close(fds[1]);
   pause();
   _exit(0);
  }
  close(fds[1]);
  if(setpgid(m, m) != 0) printf("P124 R%d setpgid errno=%d\n", r, errno);
  pid_t w[4]; int got = 0;
  while(got < (int)sizeof(w)){ int n = read(fds[0], (char*)w + got, sizeof(w) - got); if(n <= 0) break; got += n; }
  close(fds[0]);
  usleep(200000);
  int kr = kill(-m, sig);
  int st; waitpid(m, &st, 0);
  usleep(300000);
  pid_t d = fork(); if(d == 0) _exit(0); if(d > 0) waitpid(d, &st, 0);
  usleep(100000);
  int left = 0; for(int i = 0; i < 4; i++) if(alive(w[i])){ left++;
   char path[64], buf[256]; snprintf(path, sizeof(path), "/proc/%d/stat", (int)w[i]);
   FILE* fp = fopen(path, "r");
   if(fp){ if(fgets(buf, sizeof(buf), fp)){ char* rp = strrchr(buf, ')'); printf("P124 R%d w%d stat: %.60s\n", r, i, rp ? rp + 2 : buf); } fclose(fp); }
   else printf("P124 R%d w%d stat unreadable errno=%d\n", r, i, errno);
  }
  printf("P124 R%d sig=%d kr=%d workers-left=%d %s\n", r, sig, kr, left, left == 0 ? "OK" : "LEAK");
  for(int i = 0; i < 4; i++) kill(w[i], SIGKILL);
  while(wait(&st) > 0){}
 }
 printf("P124 DONE\n");
 return 0;
}
