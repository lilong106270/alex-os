#define _GNU_SOURCE
#include <sys/signalfd.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

static void say(const char* s){ if(write(1, s, strlen(s)) < 0) _exit(90); }
static void num(const char* tag, long v){ char b[80]; snprintf(b, sizeof b, "%s %ld\n", tag, v); say(b); }

int main(void){
 /* fallocate on a vfs file */
 int fd = open("/fa.txt", O_CREAT | O_RDWR, 0644);
 if(fd < 0){ num("FA-OPEN-FAIL errno", errno); return 1; }
 if(write(fd, "AB", 2) != 2){ say("FA-WRITE-FAIL\n"); return 1; }
 errno = 0;
 int r = fallocate(fd, 0, 0, 100000);
 struct stat st;
 if(r == 0 && fstat(fd, &st) == 0 && st.st_size == 100000){
  char z = 0x55, ab[2] = {0, 0};
  if(pread(fd, &z, 1, 99999) == 1 && z == 0 && pread(fd, ab, 2, 0) == 2 && ab[0] == 'A' && ab[1] == 'B')
   say("FA-VFS-OK\n");
  else say("FA-VFS-DATA-BAD\n");
 } else { num("FA-VFS-BAD r", r); num("FA-VFS-BAD errno", errno); if(fstat(fd, &st) == 0) num("FA-VFS-BAD size", (long)st.st_size); }
 r = fallocate(fd, FALLOC_FL_KEEP_SIZE, 200000, 50000);
 if(r == 0 && fstat(fd, &st) == 0 && st.st_size == 100000) say("FA-KEEP-OK\n"); else { num("FA-KEEP-BAD r", r); num("FA-KEEP-BAD errno", errno); }
 errno = 0;
 r = fallocate(fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, 0, 10);
 if(r == -1 && errno == EOPNOTSUPP) say("FA-MODE-OK\n"); else { num("FA-MODE-BAD r", r); num("FA-MODE-BAD errno", errno); }
 close(fd);
 /* fallocate on a memfd */
 int mfd = syscall(SYS_memfd_create, "fa", 0);
 if(mfd >= 0){
  r = fallocate(mfd, 0, 0, 5000);
  if(r == 0 && fstat(mfd, &st) == 0 && st.st_size == 5000) say("FA-MFD-OK\n"); else { num("FA-MFD-BAD r", r); num("FA-MFD-BAD errno", errno); }
  close(mfd);
 } else say("FA-MFD-CREATE-BAD\n");
 /* signalfd: blocked signal consumed as siginfo */
 sigset_t m; sigemptyset(&m); sigaddset(&m, SIGUSR1);
 if(sigprocmask(SIG_BLOCK, &m, NULL) != 0){ say("SFD-BLOCK-FAIL\n"); return 1; }
 int sfd = signalfd(-1, &m, 0);
 if(sfd < 0){ num("SFD-CREATE-FAIL errno", errno); return 1; }
 raise(SIGUSR1);
 struct signalfd_siginfo info; memset(&info, 0, sizeof info);
 ssize_t n = read(sfd, &info, sizeof info);
 if(n == (ssize_t)sizeof info && info.ssi_signo == (unsigned)SIGUSR1) say("SFD-READ-OK\n");
 else { num("SFD-READ-BAD n", (long)n); num("SFD-READ-BAD signo", (long)info.ssi_signo); }
 sigset_t none; sigemptyset(&none);
 int sfd2 = signalfd(sfd, &none, 0);
 if(sfd2 == sfd) say("SFD-UPD-OK\n"); else num("SFD-UPD-BAD", sfd2);
 close(sfd);
 /* signalfd4 NONBLOCK with nothing pending -> EAGAIN */
 int sfd3 = syscall(SYS_signalfd4, -1, &m, 8, SFD_NONBLOCK | SFD_CLOEXEC);
 if(sfd3 >= 0){
  errno = 0;
  n = read(sfd3, &info, sizeof info);
  if(n == -1 && errno == EAGAIN) say("SFD-EAGAIN-OK\n"); else { num("SFD-EAGAIN-BAD n", (long)n); num("SFD-EAGAIN-BAD errno", errno); }
  close(sfd3);
 } else num("SFD4-CREATE-FAIL errno", errno);
 say("FDPROBE-DONE\n");
 return 0;
}
