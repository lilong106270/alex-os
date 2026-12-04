/* o104: pause() + direct SIGKILL, generation split.
   G1: root forks a child that pause()s; root kill(pid, SIGKILL).
   G2: root forks M; M forks a worker that pause()s; root kills the
   worker directly by pid; then kills M directly too.
   Verdict via waitpid status (WTERMSIG) where reapable, and
   kill(pid,0) after orphan sweep for the worker. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <string.h>
#include <sys/wait.h>
static void settle(void){ usleep(300000); }
int main(void){
 int st;
 /* G1 */
 pid_t c = fork();
 if(c == 0){ pause(); _exit(0); }
 settle();
 kill(c, SIGKILL);
 pid_t r = waitpid(c, &st, 0);
 printf("P125 G1 wait=%d sig=%d %s\n", (int)r, WIFSIGNALED(st) ? WTERMSIG(st) : -1,
        (r == c && WIFSIGNALED(st) && WTERMSIG(st) == 9) ? "OK" : "BAD");
 /* G2 */
 int fds[2]; if(pipe(fds) != 0){ printf("P125 pipe fail\n"); return 1; }
 pid_t m = fork();
 if(m == 0){
  close(fds[0]);
  pid_t w = fork();
  if(w == 0){ close(fds[1]); pause(); _exit(0); }
  (void)!write(fds[1], &w, sizeof(w));
  close(fds[1]);
  pause();
  _exit(0);
 }
 close(fds[1]);
 pid_t w = -1; int got = 0;
 while(got < (int)sizeof(w)){ int n = read(fds[0], (char*)&w + got, sizeof(w) - got); if(n <= 0) break; got += n; }
 close(fds[0]);
 settle();
 kill(w, SIGKILL);
 settle();
 pid_t d = fork(); if(d == 0) _exit(0); if(d > 0) waitpid(d, &st, 0);   /* sweep trigger */
 int walive = (kill(w, 0) == 0);
 kill(m, SIGKILL);
 r = waitpid(m, &st, 0);
 printf("P125 G2 worker-alive=%d mgr-wait=%d mgr-sig=%d %s\n", walive, (int)r,
        WIFSIGNALED(st) ? WTERMSIG(st) : -1, !walive ? "OK" : "BAD");
 kill(w, SIGKILL);
 while(wait(&st) > 0){}
 printf("P125 DONE\n");
 return 0;
}
