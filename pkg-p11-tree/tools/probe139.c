/* probe139 - o110 (P6a tail): pixel present API.
 * Producer A creates a memfd frame (200x120 XRGB8888), fills pattern 1
 * (left red / right green), passes the fd to presenter B over a named
 * AF_UNIX socket with SCM_RIGHTS (o106) - the frame itself lives in the
 * shared memfd pages (o107). B verifies the pattern through its own
 * MAP_SHARED mapping, then PRESENTs it (ioctl 0xA100: kernel opens a
 * real window and copies the frame in), signals A; A rewrites the
 * frame (left blue / right yellow), B sees the update through the
 * shared mapping and REFRESHes (ioctl 0xA101). The harness screendumps
 * after PRESENT (pattern 1 on screen) and after DONE (pattern 2). */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <sys/ioctl.h>

#define W 200
#define H 120
#define STRIDE (W * 4)
#define SZ (STRIDE * H)
#define RED   0x00FF0000u
#define GREEN 0x0000FF00u
#define BLUE  0x000000FFu
#define YELLOW 0x00FFFF00u
#define IOC_PRESENT 0xA100
#define IOC_REFRESH 0xA101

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
  if(recvmsg(sock, &msg, 0) != 1) return -1;
  struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
  if(!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) return -2;
  memcpy(fd, CMSG_DATA(c), sizeof(int));
  return 0;
}
static void fill(unsigned int* px, unsigned int left, unsigned int right){
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
      px[y * W + x] = x < W / 2 ? left : right;
}
static int pxok(unsigned int* px, unsigned int left, unsigned int right){
  return px[60 * W + 10] == left && px[60 * W + 190] == right &&
         px[5 * W + 100] == right && px[115 * W + 99] == left;
}

int main(void){
  const char* path = "/tmp/wsock139";
  unlink(path);
  int mfd = (int)syscall(SYS_memfd_create, "p139frame", 0);
  if(mfd < 0){ printf("P139 FAIL memfd errno=%d\n", errno); return 1; }
  if(ftruncate(mfd, SZ) < 0){ printf("P139 FAIL ftruncate errno=%d\n", errno); return 1; }
  unsigned int* px = mmap(0, SZ, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
  if(px == MAP_FAILED){ printf("P139 FAIL mmap errno=%d\n", errno); return 1; }
  fill(px, RED, GREEN);

  int ctl[2];
  if(socketpair(AF_UNIX, SOCK_STREAM, 0, ctl) < 0){ printf("P139 FAIL socketpair errno=%d\n", errno); return 1; }
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, path);
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("P139 FAIL bind errno=%d\n", errno); return 1; }
  if(listen(ls, 4) < 0){ printf("P139 FAIL listen\n"); return 1; }

  pid_t ch = fork();
  if(ch == 0){
    int ok = 1;
    int cs = socket(AF_UNIX, SOCK_STREAM, 0);
    if(connect(cs, (struct sockaddr*)&un, sizeof un) < 0){ printf("P139 FAIL connect errno=%d\n", errno); _exit(1); }
    char byte = 0; int fd2 = -1;
    if(recv_fd(cs, &byte, &fd2) != 0 || fd2 < 0){ printf("P139 FAIL recv_fd\n"); _exit(1); }
    unsigned int* q = mmap(0, SZ, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, 0);
    if(q == MAP_FAILED){ printf("P139 FAIL child mmap errno=%d\n", errno); _exit(1); }
    if(!pxok(q, RED, GREEN)){ printf("P139 FAIL share pattern1\n"); ok = 0; }
    else printf("P139 SHARE-OK\n");
    struct { unsigned int w, h, stride, fmt, x, y; char title[28]; char pad[4]; } arg;
    memset(&arg, 0, sizeof arg);
    arg.w = W; arg.h = H; arg.stride = STRIDE; arg.fmt = 1; arg.x = 100; arg.y = 100;
    strcpy(arg.title, "P139");
    long win = ioctl(fd2, IOC_PRESENT, &arg);
    if(win < 0){ printf("P139 FAIL present errno=%d\n", errno); ok = 0; }
    else printf("P139 PRESENT win=%ld\n", win);
    fflush(stdout);
    if(send(ctl[1], "P", 1, 0) != 1){ printf("P139 FAIL send P\n"); ok = 0; }
    char u = 0;
    if(recv(ctl[1], &u, 1, 0) != 1 || u != 'U'){ printf("P139 FAIL wait U\n"); ok = 0; }
    if(!pxok(q, BLUE, YELLOW)){ printf("P139 FAIL share pattern2\n"); ok = 0; }
    else printf("P139 UPDATE-SEEN\n");
    long rr = ioctl(fd2, IOC_REFRESH, 0);
    if(rr != 0){ printf("P139 FAIL refresh rc=%ld errno=%d\n", rr, errno); ok = 0; }
    else printf("P139 REFRESH-OK\n");
    fflush(stdout);
    sleep(6);   /* hold the window open: harness screendumps pattern 2 here */
    if(send(ctl[1], "D", 1, 0) != 1) ok = 0;
    _exit(ok ? 0 : 1);
  }
  int cs = accept(ls, 0, 0);
  if(cs < 0){ printf("P139 FAIL accept errno=%d\n", errno); return 1; }
  if(send_fd(cs, 'F', mfd) != 0){ printf("P139 FAIL send_fd errno=%d\n", errno); return 1; }
  char b = 0;
  if(recv(ctl[0], &b, 1, 0) != 1 || b != 'P'){ printf("P139 FAIL wait P got=%c\n", b); return 1; }
  printf("P139 P-RECV\n"); fflush(stdout);
  sleep(9);   /* harness screendump window for pattern 1 */
  fill(px, BLUE, YELLOW);
  if(send(ctl[0], "U", 1, 0) != 1){ printf("P139 FAIL send U\n"); return 1; }
  printf("P139 U-SENT\n"); fflush(stdout);
  if(recv(ctl[0], &b, 1, 0) != 1 || b != 'D'){ printf("P139 FAIL wait D\n"); return 1; }
  printf("P139 D-RECV\n"); fflush(stdout);
  int st = 0; waitpid(ch, &st, 0);
  if(WIFEXITED(st) && WEXITSTATUS(st) == 0){ printf("P139 DONE OK\n"); return 0; }
  printf("P139 DONE FAIL status=%d\n", st);
  return 1;
}
