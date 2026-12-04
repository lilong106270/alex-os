/* probe143 - o111 isolation #3: whose clock stops in probe142's M3?
 * Same shape (named connection, server sends at ~12s, child waits),
 * but both sides advance in 1s slices and print each slice:
 *   child: poll(1000) x15, prints "C slice k rc=.." each time, recv at end
 *   server: sleep(1) x12, prints "S slice k" each time, then sends 'Z'
 * If one side's slices stop while the other's continue -> that side's
 * sleep primitive is stuck. If both stop together -> tick/scheduler. */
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

int main(void){
  const char* path = "/tmp/wsock143";
  unlink(path);
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, path);
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("P143 bind FAIL\n"); return 1; }
  if(listen(ls, 4) < 0){ printf("P143 listen FAIL\n"); return 1; }
  pid_t ch = fork();
  if(ch == 0){
    int cs = socket(AF_UNIX, SOCK_STREAM, 0);
    if(connect(cs, (struct sockaddr*)&un, sizeof un) < 0){ printf("P143 C connect FAIL\n"); _exit(1); }
    printf("P143 C connected\n"); fflush(stdout);
    char b = 0; int got = 0;
    for(int k = 1; k <= 15 && !got; k++){
      struct pollfd p = { cs, POLLIN, 0 };
      int rc = poll(&p, 1, 1000);
      printf("P143 C slice %d rc=%d\n", k, rc); fflush(stdout);
      if(rc > 0){ long rr = recv(cs, &b, 1, 0); printf("P143 C recv rr=%ld byte=%c\n", rr, b ? b : '?'); fflush(stdout); got = (rr == 1 && b == 'Z'); }
      if(rc < 0){ printf("P143 C poll errno=%d\n", errno); break; }
    }
    printf("P143 C END got=%d\n", got); fflush(stdout);
    _exit(got ? 0 : 1);
  }
  int cs = accept(ls, 0, 0);
  if(cs < 0){ printf("P143 accept FAIL\n"); return 1; }
  printf("P143 S accepted\n"); fflush(stdout);
  for(int k = 1; k <= 12; k++){ sleep(1); printf("P143 S slice %d\n", k); fflush(stdout); }
  long sr = send(cs, "Z", 1, 0);
  printf("P143 S sent rc=%ld\n", sr); fflush(stdout);
  int st = 0; waitpid(ch, &st, 0);
  int cok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
  printf("P143 DONE %s\n", cok ? "OK" : "FAIL");
  return cok ? 0 : 1;
}
