/* uxprobe - p6b1 hunt diagnostic: loop the wtest scenario (fork; child
 * socket/bind/listen on a fresh unix path; parent connect-retry loop)
 * N times in one boot, printing per-step fd/errno so a timing race in
 * the LX named-UX path shows itself with context. On listen failure the
 * child also retries listen after 50 ms and tries a second socket on a
 * different path, to separate entry-state corruption from a global
 * listen breakage. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

static void mksa(struct sockaddr_un* un, const char* path){
  memset(un, 0, sizeof *un);
  un->sun_family = AF_UNIX;
  strcpy(un->sun_path, path);
}

static int child_comp(const char* path, const char* path2){
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  if(ls < 0){ printf("UXP child socket FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  struct sockaddr_un un; mksa(&un, path);
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){
    printf("UXP child bind FAIL fd=%d errno=%d\n", ls, errno); fflush(stdout); return 1;
  }
  /* NOTE: no syscalls between bind and listen - that window is the
   * suspect race surface; all diagnostics happen after a failure. */
  if(listen(ls, 4) < 0){
    int e1 = errno;
    struct sockaddr_un got; socklen_t gl = sizeof got;
    int grc = getsockname(ls, (struct sockaddr*)&got, &gl);
    printf("UXP child listen FAIL fd=%d errno=%d getsockname rc=%d path=%s\n",
           ls, e1, grc, grc == 0 ? got.sun_path : "?"); fflush(stdout);
    usleep(50000);
    int r2 = listen(ls, 4);
    printf("UXP child listen retry rc=%d errno=%d\n", r2, errno); fflush(stdout);
    int ls2 = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un un2; mksa(&un2, path2);
    int b2 = bind(ls2, (struct sockaddr*)&un2, sizeof un2);
    int l2 = (b2 == 0) ? listen(ls2, 4) : -99;
    printf("UXP child second socket fd=%d bind rc=%d errno=%d listen rc=%d errno=%d\n",
           ls2, b2, errno, l2, errno); fflush(stdout);
    if(r2 < 0 && l2 < 0) return 1;
    if(r2 < 0){ close(ls); ls = ls2; }  /* serve on whichever listened */
    else close(ls2);
    if(r2 == 0) unlink(path2);
  } else {
    printf("UXP child listening fd=%d\n", ls); fflush(stdout);
  }
  int cfd = accept(ls, 0, 0);
  if(cfd < 0){ printf("UXP child accept FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  char b[8]; int r = recv(cfd, b, sizeof b, 0);
  printf("UXP child served recv=%d\n", r); fflush(stdout);
  close(cfd); close(ls);
  return r > 0 ? 0 : 1;
}

static int parent_client(const char* path){
  int fd = -1;
  for(int t = 0; t < 50 && fd < 0; t++){
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if(fd < 0){ printf("UXP parent socket FAIL errno=%d\n", errno); fflush(stdout); return 1; }
    struct sockaddr_un un; mksa(&un, path);
    if(connect(fd, (struct sockaddr*)&un, sizeof un) < 0){ close(fd); fd = -1; usleep(100000); }
  }
  if(fd < 0){ printf("UXP parent connect FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  if(send(fd, "Z", 1, 0) < 0){ printf("UXP parent send FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  close(fd);
  return 0;
}

int main(int argc, char** argv){
  int n = argc > 1 ? atoi(argv[1]) : 30;
  int fails = 0;
  for(int i = 0; i < n; i++){
    char path[64], path2[64];
    snprintf(path, sizeof path, "/uxp-%d", i);
    snprintf(path2, sizeof path2, "/uxq-%d", i);
    unlink(path); unlink(path2);
    pid_t ch = fork();
    if(ch == 0){ _exit(child_comp(path, path2)); }
    int prc = parent_client(path);
    int st = 0; waitpid(ch, &st, 0);
    int crc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    if(prc || crc){ fails++; printf("UXP iter %d FAIL parent=%d child=%d\n", i, prc, crc); }
    else printf("UXP iter %d OK\n", i);
    fflush(stdout);
    unlink(path); unlink(path2);
  }
  printf("UXP DONE fails=%d of %d\n", fails, n);
  fflush(stdout);
  return fails ? 1 : 0;
}
