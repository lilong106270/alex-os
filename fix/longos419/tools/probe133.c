/* probe133 - o106 (P6a step 1): SCM_RIGHTS generalized.
 * Parent listens on a NAMED AF_UNIX stream socket; child connects.
 * Parent memfd_create + pattern, passes the memfd over the named
 * socket with SCM_RIGHTS; child must read the pattern through the
 * received fd and write back through it; parent verifies the write
 * landed in ITS memfd (same backing store, both directions).
 * A pipe fd pass attempt is printed as NEG info (guest v1: EINVAL). */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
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
  if(recvmsg(sock, &msg, 0) != 1) return -1;
  struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
  if(!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) return -2;
  memcpy(fd, CMSG_DATA(c), sizeof(int));
  return 0;
}

int main(void){
  const char* path = "/tmp/wsock133";
  unlink(path);
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, path);
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("P133 bind FAIL %d\n", errno); return 1; }
  if(listen(ls, 4) < 0){ printf("P133 listen FAIL\n"); return 1; }

  /* NEG info: passing a pipe fd (guest v1 rejects with EINVAL) */
  int sp[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sp);
  int pf[2]; pipe(pf);
  int negr = send_fd(sp[0], 'X', pf[0]);
  printf("P133 NEG pipe-pass: %s errno=%d\n", negr == 0 ? "allowed" : "rejected", negr == 0 ? 0 : errno);

  pid_t ch = fork();
  if(ch == 0){
    int cs = socket(AF_UNIX, SOCK_STREAM, 0);
    if(connect(cs, (struct sockaddr*)&un, sizeof un) < 0){ printf("P133 connect FAIL %d\n", errno); _exit(2); }
    char b; int rfd = -1;
    if(recv_fd(cs, &b, &rfd) < 0 || b != 'K'){ printf("P133 recv_fd FAIL\n"); _exit(3); }
    char buf[32] = {0};
    if(pread(rfd, buf, 24, 0) != 24 || memcmp(buf, "POOL-PATTERN-0123456789", 24)){ printf("P133 pattern MISMATCH '%s'\n", buf); _exit(4); }
    if(pwrite(rfd, "CHILD-WAS-HERE", 14, 2048) != 14){ printf("P133 pwrite FAIL\n"); _exit(5); }
    if(write(cs, "D", 1) != 1) _exit(6);
    _exit(0);
  }
  int acc = accept(ls, 0, 0);
  if(acc < 0){ printf("P133 accept FAIL\n"); return 1; }
  int mfd = (int)syscall(SYS_memfd_create, "pool", 0);
  if(mfd < 0){ printf("P133 memfd FAIL %d\n", errno); return 1; }
  ftruncate(mfd, 4096);
  pwrite(mfd, "POOL-PATTERN-0123456789", 24, 0);
  if(send_fd(acc, 'K', mfd) < 0){ printf("P133 send_fd FAIL %d\n", errno); return 1; }
  char d; if(read(acc, &d, 1) != 1 || d != 'D'){ printf("P133 no D\n"); return 1; }
  char back[16] = {0};
  pread(mfd, back, 14, 2048);
  int wst; waitpid(ch, &wst, 0);
  if(memcmp(back, "CHILD-WAS-HERE", 14)){ printf("P133 writeback MISMATCH '%s'\n", back); return 1; }
  if(!WIFEXITED(wst) || WEXITSTATUS(wst) != 0){ printf("P133 child BAD status=%d\n", wst); return 1; }
  printf("P133-OK\n");
  return 0;
}
