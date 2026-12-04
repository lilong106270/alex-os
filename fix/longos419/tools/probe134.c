/* probe134 - o107 (P6a step 2): memfd frame backing + MAP_SHARED.
 * 1) parent mmaps a memfd SHARED, writes via the mapping;
 *    fork child must see it through the inherited mapping and its
 *    own mapping writes must be visible to the parent (same frames).
 * 2) the Wayland flow: memfd passed over a socketpair (SCM_RIGHTS),
 *    the receiving process mmaps it SHARED and writes; the sender
 *    sees the bytes in its own mapping.
 * 3) MAP_PRIVATE stays copy-in: writes through it must NOT leak
 *    back into the memfd (pread unchanged). */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/syscall.h>

static int send_fd(int sock, int fd){
  char byte = 'K';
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
static int recv_fd(int sock, int* fd){
  char byte; struct iovec iov = { &byte, 1 };
  char ctrl[CMSG_SPACE(sizeof(int))];
  struct msghdr msg; memset(&msg, 0, sizeof msg);
  msg.msg_iov = &iov; msg.msg_iovlen = 1;
  msg.msg_control = ctrl; msg.msg_controllen = sizeof(ctrl);
  if(recvmsg(sock, &msg, 0) != 1) return -1;
  struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
  if(!c || c->cmsg_type != SCM_RIGHTS) return -2;
  memcpy(fd, CMSG_DATA(c), sizeof(int));
  return 0;
}

int main(void){
  int mfd = (int)syscall(SYS_memfd_create, "pool", 0);
  if(mfd < 0){ printf("P134 memfd FAIL %d\n", errno); return 1; }
  ftruncate(mfd, 8192);
  char* mp = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
  if(mp == MAP_FAILED){ printf("P134 mmap SHARED FAIL %d\n", errno); return 1; }
  memcpy(mp, "PARENT-MAP-WRITE", 17);
  pwrite(mfd, "PAGE1-PWRITE", 13, 4096);

  pid_t ch = fork();
  if(ch == 0){
    if(memcmp(mp, "PARENT-MAP-WRITE", 17)){ printf("P134 child sees parent FAIL\n"); _exit(2); }
    if(memcmp(mp + 4096, "PAGE1-PWRITE", 13)){ printf("P134 child page1 FAIL\n"); _exit(3); }
    memcpy(mp + 64, "CHILD-MAP-WRITE", 16);
    _exit(0);
  }
  int wst; waitpid(ch, &wst, 0);
  if(!WIFEXITED(wst) || WEXITSTATUS(wst) != 0){ printf("P134 stage1 child BAD %d\n", wst); return 1; }
  if(memcmp(mp + 64, "CHILD-MAP-WRITE", 16)){ printf("P134 parent sees child FAIL\n"); return 1; }
  printf("P134 stage1 fork-shared OK\n");

  int sp[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sp);
  pid_t c2 = fork();
  if(c2 == 0){
    int rfd = -1;
    if(recv_fd(sp[1], &rfd) < 0){ printf("P134 recv_fd FAIL\n"); _exit(4); }
    char* rp = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, rfd, 0);
    if(rp == MAP_FAILED){ printf("P134 recv mmap FAIL %d\n", errno); _exit(5); }
    if(memcmp(rp, "PARENT-MAP-WRITE", 17)){ printf("P134 recv sees FAIL\n"); _exit(6); }
    memcpy(rp + 128, "RECV-MAP-WRITE", 15);
    _exit(0);
  }
  if(send_fd(sp[0], mfd) < 0){ printf("P134 send_fd FAIL\n"); return 1; }
  waitpid(c2, &wst, 0);
  if(!WIFEXITED(wst) || WEXITSTATUS(wst) != 0){ printf("P134 stage2 child BAD %d\n", wst); return 1; }
  if(memcmp(mp + 128, "RECV-MAP-WRITE", 15)){ printf("P134 parent sees recv FAIL\n"); return 1; }
  printf("P134 stage2 rights-shared OK\n");

  char* pp = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, mfd, 0);
  if(pp == MAP_FAILED){ printf("P134 mmap PRIVATE FAIL\n"); return 1; }
  memcpy(pp, "PRIVATE-ONLY", 13);
  char rb[24] = {0}; pread(mfd, rb, 17, 0);
  if(memcmp(rb, "PARENT-MAP-WRITE", 17) != 0 && memcmp(rb, "PRIVATE-ONLY", 13) == 0){ printf("P134 private LEAKED\n"); return 1; }
  if(memcmp(rb, "PARENT-MAP-WRITE", 17)){ printf("P134 pread baseline FAIL '%s'\n", rb); return 1; }
  printf("P134 stage3 private-isolated OK\n");
  printf("P134-OK\n");
  return 0;
}
