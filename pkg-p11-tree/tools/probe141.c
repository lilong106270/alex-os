/* probe141 - o111 isolation for the kernel #GP seen in probe140's S4.
 * Modes (argv[1]):
 *   1 = S1/S2 small bytes, then S4 (rights pass + post bytes)
 *   2 = S3 bulk 5000 (send returns whatever it returns), then S4
 *   3 = S4 only (rights pass first thing, then post bytes)
 * Prints staged lines like probe140; parent prints P141 M<mode> DONE. */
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
#include <sys/syscall.h>

static int send_fd(int sock, char byte, int fd){
  struct iovec iov = { &byte, 1 };
  char ctrl[CMSG_SPACE(sizeof(int))];
  struct msghdr msg; memset(&msg, 0, sizeof msg);
  msg.msg_iov = &iov; msg.msg_iovlen = 1;
  msg.msg_control = ctrl; msg.msg_controllen = sizeof(ctrl);
  struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
  c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(c), &fd, sizeof(int));
  return sendmsg(sock, &msg, 0) == 1 ? 0 : -1;
}
static int recv_fd(int sock, char* byte, int* fd){
  struct iovec iov = { byte, 1 };
  char ctrl[CMSG_SPACE(sizeof(int))];
  struct msghdr msg; memset(&msg, 0, sizeof msg);
  msg.msg_iov = &iov; msg.msg_iovlen = 1;
  msg.msg_control = ctrl; msg.msg_controllen = sizeof(ctrl);
  struct pollfd p = { sock, POLLIN, 0 };
  if(poll(&p, 1, 10000) <= 0) return -100;
  if(recvmsg(sock, &msg, 0) != 1) return -1;
  struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
  if(!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) return -2;
  memcpy(fd, CMSG_DATA(c), sizeof(int));
  return 0;
}
static void pr(const char* T, const char* w, long rc){ printf("P141 %s %s rc=%ld errno=%d\n", T, w, rc, rc < 0 ? errno : 0); fflush(stdout); }

int main(int argc, char** argv){
  int mode = argc > 1 ? atoi(argv[1]) : 1;
  char path[64]; snprintf(path, sizeof path, "/tmp/wsock141_%d", mode);
  unlink(path);
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, path);
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ pr("S0", "bind", -1); return 1; }
  if(listen(ls, 4) < 0){ pr("S0", "listen", -1); return 1; }
  pid_t ch = fork();
  if(ch == 0){
    int ok = 1;
    int cs = socket(AF_UNIX, SOCK_STREAM, 0);
    if(connect(cs, (struct sockaddr*)&un, sizeof un) < 0){ pr("C", "connect", -1); _exit(1); }
    if(mode == 1){
      if(send(cs, "A", 1, 0) != 1) ok = 0;
      char b = 0; struct pollfd p = { cs, POLLIN, 0 };
      if(poll(&p, 1, 10000) <= 0 || recv(cs, &b, 1, 0) != 1 || b != 'B') ok = 0;
      pr("C", "S12", ok);
    }
    if(mode == 2){
      static char big[5000]; for(int i = 0; i < 5000; i++) big[i] = (char)(i * 7 + 3);
      long sent = 0; while(sent < 5000){ long rc = send(cs, big + sent, 5000 - sent, 0); if(rc <= 0) break; sent += rc; }
      pr("C", "S3 sent", sent);
    }
    char fb = 0; int fd2 = -1; long rc = recv_fd(cs, &fb, &fd2);
    pr("C", "S4 recv_fd", rc); if(rc != 0 || fd2 < 0) ok = 0;
    rc = send(cs, "C", 1, 0); pr("C", "S4 send C", rc); if(rc != 1) ok = 0;
    char b = 0; struct pollfd p = { cs, POLLIN, 0 };
    rc = poll(&p, 1, 10000); pr("C", "S4 poll", rc);
    rc = recv(cs, &b, 1, 0); pr("C", "S4 recv", rc);
    if(rc != 1 || b != 'D') ok = 0;
    printf("P141 C END ok=%d\n", ok); fflush(stdout);
    _exit(ok ? 0 : 1);
  }
  int cs = accept(ls, 0, 0);
  if(cs < 0){ pr("S", "accept", -1); return 1; }
  int fails = 0;
  if(mode == 1){
    char b = 0; struct pollfd p = { cs, POLLIN, 0 };
    if(poll(&p, 1, 10000) <= 0 || recv(cs, &b, 1, 0) != 1 || b != 'A') fails++;
    if(send(cs, "B", 1, 0) != 1) fails++;
    pr("S", "S12", fails == 0);
  }
  if(mode == 2){
    long got = 0; static char buf[2048];
    while(got < 5000){
      struct pollfd p = { cs, POLLIN, 0 };
      if(poll(&p, 1, 3000) <= 0) break;
      long rc = recv(cs, buf, sizeof buf, 0);
      if(rc <= 0) break;
      got += rc;
    }
    pr("S", "S3 got", got);
  }
  int mfd = (int)syscall(SYS_memfd_create, "p141", 0);
  long rc = send_fd(cs, 'F', mfd); pr("S", "S4 send_fd", rc); if(rc != 0) fails++;
  char b = 0; struct pollfd p = { cs, POLLIN, 0 };
  rc = poll(&p, 1, 10000); pr("S", "S4 poll", rc);
  rc = recv(cs, &b, 1, 0); pr("S", "S4 recv", rc);
  if(rc != 1 || b != 'C') fails++;
  rc = send(cs, "D", 1, 0); pr("S", "S4 send D", rc); if(rc != 1) fails++;
  int st = 0; waitpid(ch, &st, 0);
  int cok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
  printf("P141 M%d DONE %s (child ok=%d, server fails=%d)\n", mode, (cok && !fails) ? "OK" : "FAIL", cok, fails);
  return (cok && !fails) ? 0 : 1;
}
