#include <time.h>
/* probe144 - o111 isolation #4: wait4 reap timing variants.
 *   V1 child exits at once; parent sleeps 12s (sliced), then waitpid
 *      (zombie is ~12s old when wait4 starts)
 *   V2 parent waitpids at once; child sleeps 12s (sliced), then exits
 *      (parent waits ~12s for a live child)
 *   V3 like probe143: parent sleeps 12s (sliced), sends 'Z', waitpids;
 *      child polls (sliced) for 'Z' and exits on receipt
 * Parent prints waitpid's raw return + status before DONE. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

int main(int argc, char** argv){
  int mode = argc > 1 ? atoi(argv[1]) : 1;
  char path[64]; snprintf(path, sizeof path, "/tmp/wsock144_%d", mode);
  unlink(path);
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, path);
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("P144 bind FAIL\n"); return 1; }
  if(listen(ls, 4) < 0){ printf("P144 listen FAIL\n"); return 1; }
  pid_t ch = fork();
  if(ch == 0){
    int cs = socket(AF_UNIX, SOCK_STREAM, 0);
    if(connect(cs, (struct sockaddr*)&un, sizeof un) < 0) _exit(2);
    if(mode == 1){ printf("P144 C exiting now\n"); fflush(stdout); _exit(0); }
    if(mode == 2){
      for(int k = 1; k <= 12; k++){ sleep(1); printf("P144 C slice %d\n", k); fflush(stdout); }
      printf("P144 C exiting now\n"); fflush(stdout); _exit(0);
    }
    /* mode 3 */
    char b = 0;
    for(int k = 1; k <= 20; k++){
      struct pollfd p = { cs, POLLIN, 0 };
      int rc = poll(&p, 1, 1000);
      printf("P144 C slice %d rc=%d\n", k, rc); fflush(stdout);
      if(rc > 0 && recv(cs, &b, 1, 0) == 1 && b == 'Z'){ printf("P144 C got Z, exiting\n"); fflush(stdout); _exit(0); }
    }
    _exit(3);
  }
  int cs = accept(ls, 0, 0);
  if(cs < 0){ printf("P144 accept FAIL\n"); return 1; }
  printf("P144 S accepted\n"); fflush(stdout);
  if(mode == 1){ for(int k = 1; k <= 12; k++){ sleep(1); printf("P144 S slice %d\n", k); fflush(stdout); } }
  if(mode == 3){ for(int k = 1; k <= 12; k++){ sleep(1); printf("P144 S slice %d\n", k); fflush(stdout); } long sr = send(cs, "Z", 1, 0); printf("P144 S sent rc=%ld\n", sr); fflush(stdout); }
  printf("P144 S waitpid enter\n"); fflush(stdout);
  int st = 0; pid_t r = waitpid(ch, &st, 0);
  printf("P144 S waitpid rc=%d status=%d errno=%d\n", (int)r, st, errno); fflush(stdout);
  if(mode == 3){ struct timespec q2 = {2, 0}; nanosleep(&q2, 0); }  /* o111: mode 3's DONE print coincides with the child's exit prints by construction; user tty writes shred against kernel serial prints on SMP, so let the line go quiet first and the marker lands whole */
  int ok = (r == ch && WIFEXITED(st) && WEXITSTATUS(st) == 0);
  printf("P144 V%d DONE %s\n", mode, ok ? "OK" : "FAIL");
  return ok ? 0 : 1;
}
