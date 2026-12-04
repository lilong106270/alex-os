/* probe163: fcntl17 block-1 clone, delayed deadlock.
   C1 locks [2,7); C2 locks [9,14); C3 locks [17,22).
   C2 SETLKW [17,22) (waits on C3); C3 SETLKW [2,16) (waits on C1);
   C1 unlocks all -> C3 must now wait on C2 -> 2<->3 cycle -> C3 EDEADLK. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <sys/wait.h>

static int fd;
static int rp[2];   /* children report one byte + errno via separate pipes */
static int g1[2], g2[2], g3[2], g1u[2];

static void report(const char* who, int r, int e){
 char buf[64]; int n = snprintf(buf, sizeof buf, "%s -> %d errno=%d\n", who, r, e);
 write(rp[1], buf, n);
}
static void waitgo(int p){ char b; read(p, &b, 1); }

static void setlk(const char* who, int start, int len, int wait){
 struct flock fl; fl.l_type = F_WRLCK; fl.l_whence = SEEK_SET; fl.l_start = start; fl.l_len = len; fl.l_pid = 0;
 int r = fcntl(fd, wait ? F_SETLKW : F_SETLK, &fl);
 report(who, r, r < 0 ? errno : 0);
}

int main(void){
 fd = open("/dlk3", O_RDWR | O_CREAT | O_TRUNC, 0644);
 if(fd < 0){ printf("open err=%d\n", errno); return 1; }
 write(fd, "012345678901234567890123456789", 30);
 pipe(rp); pipe(g1); pipe(g2); pipe(g3); pipe(g1u);
 pid_t c1 = fork();
 if(c1 == 0){
  setlk("C1 lock", 2, 5, 0); waitgo(g1[0]);
  struct flock fl; fl.l_type = F_UNLCK; fl.l_whence = SEEK_SET; fl.l_start = 0; fl.l_len = 0; fl.l_pid = 0;
  int r = fcntl(fd, F_SETLK, &fl); report("C1 unlock", r, r < 0 ? errno : 0);
  _exit(0);
 }
 pid_t c2 = fork();
 if(c2 == 0){
  setlk("C2 lock", 9, 5, 0); waitgo(g2[0]);
  setlk("C2 SETLKW", 17, 5, 1);
  _exit(0);
 }
 pid_t c3 = fork();
 if(c3 == 0){
  setlk("C3 lock", 17, 5, 0); waitgo(g3[0]);
  setlk("C3 SETLKW", 2, 14, 1);
  _exit(0);
 }
 /* parent: collect the three SETLK reports, then release in fcntl17 order.
    Reports may arrive coalesced in one read: count newlines, not reads. */
 char buf[256]; int got = 0;
 while(got < 3){ int n = read(rp[0], buf, sizeof buf - 1); if(n <= 0) break; buf[n] = 0; fputs(buf, stdout); fflush(stdout); for(int i = 0; i < n; i++) if(buf[i] == '\n') got++; }
 printf("parent: all locked, go C2 C3 then C1 unlock\n"); fflush(stdout);
 write(g2[1], "g", 1); write(g3[1], "g", 1);
 usleep(500000);
 write(g1[1], "g", 1);
 /* collect up to 2 more reports (unlock + one SETLKW verdict) for 8s */
 for(int t = 0; t < 80; t++){
  pid_t w = waitpid(-1, NULL, WNOHANG);
  if(w == c2 || w == c3) break;
  int n = 0;
  fd_set rf; FD_ZERO(&rf); FD_SET(rp[0], &rf);
  struct timeval tv = { 0, 100000 };
  if(select(rp[0] + 1, &rf, NULL, NULL, &tv) > 0){ n = read(rp[0], buf, sizeof buf - 1); if(n > 0){ buf[n] = 0; fputs(buf, stdout); fflush(stdout); } }
 }
 printf("P163 DONE\n"); fflush(stdout);
 kill(c1, 9); kill(c2, 9); kill(c3, 9);
 return 0;
}
