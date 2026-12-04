/* probe162: minimal POSIX lock deadlock cycle.
   C1 locks [0,10); C2 locks [20,30); then C1 SETLKW [20,30) (blocks),
   C2 SETLKW [0,10) must return EDEADLK immediately. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <sys/wait.h>

static int fd;
static int p1[2], p2[2], go1[2], go2[2];

static void lock(int type, int start, int len, int wait){
 struct flock fl;
 fl.l_type = type; fl.l_whence = SEEK_SET; fl.l_start = start; fl.l_len = len; fl.l_pid = 0;
 int r = fcntl(fd, wait ? F_SETLKW : F_SETLK, &fl);
 if(r < 0){ printf("fcntl err=%d\n", errno); fflush(stdout); _exit(2); }
}

int main(void){
 fd = open("/dlk", O_RDWR | O_CREAT | O_TRUNC, 0644);
 if(fd < 0){ printf("open err=%d\n", errno); return 1; }
 write(fd, "012345678901234567890123456789", 30);
 pipe(p1); pipe(p2); pipe(go1); pipe(go2);
 pid_t c1 = fork();
 if(c1 == 0){
  lock(F_WRLCK, 0, 10, 0); write(p1[1], "1", 1);
  char b; read(go1[0], &b, 1);
  struct flock fl; fl.l_type = F_WRLCK; fl.l_whence = SEEK_SET; fl.l_start = 20; fl.l_len = 10; fl.l_pid = 0;
  int r = fcntl(fd, F_SETLKW, &fl);
  printf("C1 SETLKW -> %d errno=%d\n", r, r < 0 ? errno : 0); fflush(stdout);
  _exit(0);
 }
 pid_t c2 = fork();
 if(c2 == 0){
  lock(F_WRLCK, 20, 10, 0); write(p2[1], "1", 1);
  char b; read(go2[0], &b, 1);
  struct flock fl; fl.l_type = F_WRLCK; fl.l_whence = SEEK_SET; fl.l_start = 0; fl.l_len = 10; fl.l_pid = 0;
  int r = fcntl(fd, F_SETLKW, &fl);
  printf("C2 SETLKW -> %d errno=%d\n", r, r < 0 ? errno : 0); fflush(stdout);
  _exit(0);
 }
 char b; read(p1[0], &b, 1); read(p2[0], &b, 1);
 printf("both locked, releasing waiters\n"); fflush(stdout);
 write(go1[1], "g", 1);
 usleep(200000);   /* let C1 block on C2's lock first */
 write(go2[1], "g", 1);
 int st; pid_t w; int got = 0;
 for(int i = 0; i < 2; i++){
  /* wait up to ~5s total for children */
  for(int t = 0; t < 50; t++){ w = waitpid(-1, &st, WNOHANG); if(w > 0) break; usleep(100000); }
  if(w > 0) got++;
 }
 printf("P162 DONE reaped=%d (want C2 EDEADLK=35, C1 still blocked then killed)\n", got); fflush(stdout);
 kill(c1, 9); kill(c2, 9);
 return 0;
}
