/* probe142 - o111 isolation #2: poll() timeout accounting on a named
 * AF_UNIX stream connection. probe140's child vanished inside/around a
 * 10s poll whose deadline coincided with the peer's late send.
 *   M1 poll(5s), no data ever      -> expect rc=0 at ~5s
 *   M2 poll(10s), data at ~2s      -> expect rc=1 at ~2s, then recv ok
 *   M3 poll(10s), data at ~12s     -> expect rc=0 at ~10s; a second
 *      poll(10s) then returns rc=1 at ~12s and recv gets the byte.
 * Elapsed times come from CLOCK_MONOTONIC in-process. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

static double now(void){
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(int argc, char** argv){
  int mode = argc > 1 ? atoi(argv[1]) : 1;
  char path[64]; snprintf(path, sizeof path, "/tmp/wsock142_%d", mode);
  unlink(path);
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, path);
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("P142 bind FAIL\n"); return 1; }
  if(listen(ls, 4) < 0){ printf("P142 listen FAIL\n"); return 1; }
  pid_t ch = fork();
  if(ch == 0){
    int cs = socket(AF_UNIX, SOCK_STREAM, 0);
    if(connect(cs, (struct sockaddr*)&un, sizeof un) < 0){ printf("P142 C connect FAIL\n"); _exit(1); }
    struct pollfd p = { cs, POLLIN, 0 };
    double t0 = now();
    int rc;
    if(mode == 1){
      rc = poll(&p, 1, 5000);
      printf("P142 C M1 poll rc=%d elapsed=%.2f revents=%d\n", rc, now() - t0, p.revents); fflush(stdout);
      _exit(rc == 0 ? 0 : 1);
    }
    if(mode == 2){
      rc = poll(&p, 1, 10000);
      double el = now() - t0;
      char b = 0; long rr = rc > 0 ? recv(cs, &b, 1, 0) : -99;
      printf("P142 C M2 poll rc=%d elapsed=%.2f recv=%ld byte=%c\n", rc, el, rr, b ? b : '?'); fflush(stdout);
      _exit(rc == 1 && rr == 1 && b == 'Z' ? 0 : 1);
    }
    /* mode 3 */
    rc = poll(&p, 1, 10000);
    double el1 = now() - t0;
    printf("P142 C M3 poll1 rc=%d elapsed=%.2f\n", rc, el1); fflush(stdout);
    int ok = (rc == 0 && el1 > 8.0 && el1 < 14.0);
    p.revents = 0;
    double t1 = now();
    rc = poll(&p, 1, 10000);
    double el2 = now() - t1;
    char b = 0; long rr = rc > 0 ? recv(cs, &b, 1, 0) : -99;
    printf("P142 C M3 poll2 rc=%d elapsed=%.2f recv=%ld byte=%c\n", rc, el2, rr, b ? b : '?'); fflush(stdout);
    _exit(ok && rc == 1 && rr == 1 && b == 'Z' ? 0 : 1);
  }
  int cs = accept(ls, 0, 0);
  if(cs < 0){ printf("P142 accept FAIL\n"); return 1; }
  if(mode == 2){ sleep(2); if(send(cs, "Z", 1, 0) != 1) printf("P142 S send FAIL\n"); }
  if(mode == 3){ sleep(12); if(send(cs, "Z", 1, 0) != 1) printf("P142 S send FAIL\n"); }
  int st = 0; waitpid(ch, &st, 0);
  int cok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
  printf("P142 M%d DONE %s\n", mode, cok ? "OK" : "FAIL");
  return cok ? 0 : 1;
}
