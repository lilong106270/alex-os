/* probe127 - o104: full FASYNC protocol replica of LTP fcntl31's core:
 * block SIGUSR1+SIGIO, pipe + O_ASYNC + F_SETOWN(self) + F_SETSIG(SIGUSR1),
 * child writes the pipe, parent sigtimedwait must reap SIGUSR1 (10). */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
int main(void){
  sigset_t ss; sigemptyset(&ss); sigaddset(&ss, SIGUSR1); sigaddset(&ss, SIGIO);
  if(sigprocmask(SIG_BLOCK, &ss, 0)){ printf("P127 block FAIL\n"); return 1; }
  int p[2]; if(pipe(p)){ printf("P127 pipe FAIL\n"); return 1; }
  int fl = fcntl(p[0], F_GETFL);
  if(fcntl(p[0], F_SETFL, fl | O_ASYNC) ){ printf("P127 setfl FAIL errno=%d\n", errno); return 1; }
  if(fcntl(p[0], F_SETOWN, getpid()) < 0){ printf("P127 setown FAIL errno=%d\n", errno); return 1; }
  if(fcntl(p[0], F_SETSIG, SIGUSR1) < 0){ printf("P127 setsig FAIL errno=%d\n", errno); return 1; }
  pid_t c = fork();
  if(c == 0){ if(write(p[1], "x", 1) != 1) _exit(2); _exit(0); }
  siginfo_t si; struct timespec ts = { 5, 0 };
  int s = sigtimedwait(&ss, &si, &ts);
  printf("P127 sigtimedwait=%d si_pid=%d\n", s, s > 0 ? (int)si.si_pid : -1);
  printf(s == SIGUSR1 ? "P127-OK\n" : "P127-BAD\n");
  return s == SIGUSR1 ? 0 : 1;
}
