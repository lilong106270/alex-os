/* probe140 - o111 (P6b step 1) diagnostic: plain byte flow over a
 * NAMED AF_UNIX stream connection. o110/run1 stalled silently when two
 * processes exchanged 1-byte signals on the same named connection that
 * had just carried an SCM_RIGHTS memfd pass. This probe separates the
 * variables with staged prints and poll() timeouts (a stall becomes a
 * TIMEOUT line, never a hang):
 *   S1 client->server 1 byte (plain send/recv)
 *   S2 server->client 1 byte
 *   S3 client->server 5000 bytes (crosses the 4096 ring)
 *   S4 SCM_RIGHTS memfd pass, THEN another plain round trip both ways
 * Every step prints rc/errno. Parent prints the final verdict. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/syscall.h>

static int fails = 0;
static void pr(const char* tag, const char* what, long rc){
  printf("P140 %s %s rc=%ld errno=%d\n", tag, what, rc, rc < 0 ? errno : 0);
  fflush(stdout);
}
/* recv exactly 1 byte with a 10s poll budget; returns recv rc or -100 on timeout */
static long recv1(int fd, char* out){
  struct pollfd p = { fd, POLLIN, 0 };
  int prc = poll(&p, 1, 10000);
  if(prc == 0) return -100;
  if(prc < 0) return -101;
  return recv(fd, out, 1, 0);
}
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

int main(void){
  const char* path = "/tmp/wsock140";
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
    long rc = connect(cs, (struct sockaddr*)&un, sizeof un);
    pr("C", "connect", rc); if(rc < 0) ok = 0;
    rc = send(cs, "A", 1, 0); pr("C", "S1 send A", rc); if(rc != 1) ok = 0;
    char b = 0; rc = recv1(cs, &b); pr("C", "S2 recv", rc);
    if(rc != 1 || b != 'B'){ printf("P140 C S2 byte=%c\n", b); ok = 0; }
    static char big[5000]; for(int i = 0; i < 5000; i++) big[i] = (char)(i * 7 + 3);
    long sent = 0; while(sent < 5000){ rc = send(cs, big + sent, 5000 - sent, 0); if(rc <= 0) break; sent += rc; }
    pr("C", "S3 send 5000", sent); if(sent != 5000) ok = 0;
    char fb = 0; int fd2 = -1; rc = recv_fd(cs, &fb, &fd2);
    pr("C", "S4 recv_fd", rc); if(rc != 0 || fd2 < 0) ok = 0;
    rc = send(cs, "C", 1, 0); pr("C", "S4 send C", rc); if(rc != 1) ok = 0;
    b = 0; rc = recv1(cs, &b); pr("C", "S4 recv", rc);
    if(rc != 1 || b != 'D'){ printf("P140 C S4 byte=%c\n", b); ok = 0; }
    printf("P140 C END ok=%d\n", ok); fflush(stdout);
    _exit(ok ? 0 : 1);
  }
  int cs = accept(ls, 0, 0);
  pr("S", "accept", cs); if(cs < 0) return 1;
  char b = 0; long rc = recv1(cs, &b); pr("S", "S1 recv", rc);
  if(rc != 1 || b != 'A'){ printf("P140 S S1 byte=%c\n", b); fails++; }
  rc = send(cs, "B", 1, 0); pr("S", "S2 send B", rc); if(rc != 1) fails++;
  long got = 0; unsigned sum = 0; static char buf[2048];
  while(got < 5000){
    struct pollfd p = { cs, POLLIN, 0 };
    if(poll(&p, 1, 10000) <= 0){ pr("S", "S3 poll-timeout", -100); fails++; break; }
    rc = recv(cs, buf, sizeof buf, 0);
    if(rc <= 0){ pr("S", "S3 recv", rc); fails++; break; }
    for(long i = 0; i < rc; i++) sum += (unsigned char)buf[i];
    got += rc;
  }
  pr("S", "S3 total", got);
  unsigned want = 0; for(int i = 0; i < 5000; i++) want += (unsigned char)(i * 7 + 3);
  if(got != 5000 || sum != want){ printf("P140 S S3 sum=%u want=%u\n", sum, want); fails++; }
  int mfd = (int)syscall(SYS_memfd_create, "p140", 0);
  rc = send_fd(cs, 'F', mfd); pr("S", "S4 send_fd", rc); if(rc != 0) fails++;
  b = 0; rc = recv1(cs, &b); pr("S", "S4 recv", rc);
  if(rc != 1 || b != 'C'){ printf("P140 S S4 byte=%c\n", b); fails++; }
  rc = send(cs, "D", 1, 0); pr("S", "S4 send D", rc); if(rc != 1) fails++;
  int st = 0; waitpid(ch, &st, 0);
  int cok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
  printf("P140 DONE %s (child ok=%d, server fails=%d)\n", (cok && !fails) ? "OK" : "FAIL", cok, fails);
  return (cok && !fails) ? 0 : 1;
}
