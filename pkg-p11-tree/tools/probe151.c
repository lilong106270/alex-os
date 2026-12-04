/* o123 probe151: pty layer.
 * posix_openpt/grantpt/unlockpt/ptsname flow, lock semantics,
 * bidirectional data, shared termios/winsize across the pair,
 * poll readiness, EOF/EIO rules, and a fork+setsid+TIOCSCTTY
 * session child talking through the master (the script/sshd
 * shape). */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <dirent.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>

static int fails = 0;
#define CK(cond, ...) do{ if(cond){ printf("ok: "); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } else { printf("FAIL: "); printf(__VA_ARGS__); printf(" (errno=%d)\n", errno); fflush(stdout); fails++; } }while(0)

static int read_full(int fd, char *buf, int want, int tries){
 int got = 0;
 for(int i = 0; i < tries && got < want; i++){
  struct pollfd p = { .fd = fd, .events = POLLIN };
  if(poll(&p, 1, 500) <= 0) continue;
  int n = read(fd, buf + got, want - got);
  if(n > 0) got += n;
 }
 buf[got] = 0;
 return got;
}

static int read_line(int fd, char *buf, int cap, int tries){
 int got = 0;
 for(int i = 0; i < tries && got < cap - 1; i++){
  struct pollfd p = { .fd = fd, .events = POLLIN };
  if(poll(&p, 1, 500) <= 0) continue;
  char c; int n = read(fd, &c, 1);
  if(n > 0){ buf[got++] = c; if(c == '\n') break; }
 }
 buf[got] = 0;
 return got;
}

int main(void){
 char b[128];
 errno = 0;
 int pre = open("/dev/pts/0", O_RDWR);
 CK(pre == -1 && errno == ENOENT, "slave open before ptmx -> ENOENT");

 int m = posix_openpt(O_RDWR);
 CK(m >= 0, "posix_openpt");
 if(m < 0){ printf("P151 FAIL\n"); return 1; }
 CK(grantpt(m) == 0, "grantpt");
 char *nm = ptsname(m);
 CK(nm && !strncmp(nm, "/dev/pts/", 9), "ptsname = %s", nm ? nm : "(null)");
 char name[64]; strcpy(name, nm);

 errno = 0;
 int early = open(name, O_RDWR);
 CK(early == -1 && errno == EIO, "slave open before unlock -> EIO (got %d)", early);
 if(early >= 0) close(early);

 CK(unlockpt(m) == 0, "unlockpt");
 int s = open(name, O_RDWR);
 CK(s >= 0, "slave open after unlock");
 if(s < 0){ printf("P151 FAIL\n"); return 1; }
 CK(isatty(s) == 1 && isatty(m) == 1, "isatty both ends");

 CK(write(m, "hello\n", 6) == 6, "master write");
 int n = read_full(s, b, 6, 10);
 CK(n == 6 && !strcmp(b, "hello\n"), "slave reads '%s'", b);
 CK(write(s, "reply\n", 6) == 6, "slave write");
 n = read_full(m, b, 6, 10);
 CK(n == 6 && !strcmp(b, "reply\n"), "master reads '%s'", b);

 struct winsize ws = { .ws_row = 33, .ws_col = 111 };
 CK(ioctl(m, TIOCSWINSZ, &ws) == 0, "TIOCSWINSZ on master");
 struct winsize rd = { 0, 0, 0, 0 };
 CK(ioctl(s, TIOCGWINSZ, &rd) == 0 && rd.ws_row == 33 && rd.ws_col == 111,
    "TIOCGWINSZ on slave reads back %dx%d", rd.ws_col, rd.ws_row);

 struct termios t0, t1;
 CK(tcgetattr(s, &t0) == 0 && (t0.c_lflag & ICANON) && (t0.c_lflag & ECHO), "default termios cooked+echo");
 t1 = t0; t1.c_lflag &= ~ECHO;
 CK(tcsetattr(s, TCSANOW, &t1) == 0, "tcsetattr slave");
 struct termios t2;
 CK(tcgetattr(m, &t2) == 0 && !(t2.c_lflag & ECHO), "termios shared: master sees ECHO clear");

 /* o123b: /proc/self/fd machinery + ttyname through it */
 {
  char lp[64], tgt[128];
  char *tn = ttyname(s);
  CK(tn && !strcmp(tn, name), "ttyname(slave) = %s", tn ? tn : "(null)");
  snprintf(lp, sizeof lp, "/proc/self/fd/%d", s);
  ssize_t tl = readlink(lp, tgt, sizeof tgt - 1);
  if(tl >= 0) tgt[tl] = 0;
  CK(tl > 0 && !strcmp(tgt, name), "readlink %s -> %s", lp, tl > 0 ? tgt : "?");
  snprintf(lp, sizeof lp, "/proc/self/fd/%d", m);
  tl = readlink(lp, tgt, sizeof tgt - 1);
  if(tl >= 0) tgt[tl] = 0;
  CK(tl > 0 && !strcmp(tgt, "/dev/ptmx"), "readlink master -> %s", tl > 0 ? tgt : "?");
  int pfd[2]; pipe(pfd);
  snprintf(lp, sizeof lp, "/proc/self/fd/%d", pfd[0]);
  tl = readlink(lp, tgt, sizeof tgt - 1);
  if(tl >= 0) tgt[tl] = 0;
  CK(tl > 0 && !strncmp(tgt, "pipe:[", 6), "readlink pipe -> %s", tl > 0 ? tgt : "?");
  close(pfd[0]); close(pfd[1]);
  DIR *dd = opendir("/proc/self/fd");
  CK(dd != NULL, "opendir /proc/self/fd");
  if(dd){
   struct dirent *de; int found = 0; char want[8]; snprintf(want, sizeof want, "%d", s);
   while((de = readdir(dd))) if(!strcmp(de->d_name, want)) found = 1;
   closedir(dd);
   CK(found, "fd dir lists slave fd %s", want);
  }
  snprintf(lp, sizeof lp, "/proc/self/fd/%d", s);
  int dupfd = open(lp, O_RDWR);
  CK(dupfd >= 0, "open /proc/self/fd/N dups");
  if(dupfd >= 0){
   CK(write(dupfd, "viadup\n", 7) == 7, "write via dup fd");
   int n2 = read_full(m, b, 7, 10);
   CK(n2 == 7 && !strcmp(b, "viadup\n"), "master reads via-dup bytes");
   close(dupfd);
  }
 }

 /* session child: setsid + controlling tty + stdio on the slave */
 pid_t pid = fork();
 if(pid == 0){
  setsid();
  ioctl(s, TIOCSCTTY, 0);
  dup2(s, 0); dup2(s, 1);
  if(s > 2) close(s);
  printf("CHILD-ON-PTY tty=%s\n", ttyname(0));
  fflush(stdout);
  char lb[32]; int ln = 0; char c;
  while(ln < 31 && read(0, &c, 1) == 1){ lb[ln++] = c; if(c == '\n') break; }
  lb[ln] = 0;
  dprintf(1, "CHILD-GOT:%s", lb);
  _exit(0);
 }
 n = read_line(m, b, sizeof b, 40);   /* o123c: line-based - the banner grew when ttyname started working ((null) -> /dev/pts/0); fixed-length reads left tail bytes that poisoned the reply + EIO checks */
 CK(n >= 13 && !strncmp(b, "CHILD-ON-PTY", 12), "child banner via master: %s", b);
 CK(write(m, "ping\n", 5) == 5, "master sends ping");
 n = read_line(m, b, sizeof b, 40);
 CK(n >= 15 && !strncmp(b, "CHILD-GOT:ping", 14), "child reply: %s", b);
 int st; waitpid(pid, &st, 0);

 /* EOF/EIO rules */
 close(s);
 errno = 0;
 char z; int r1 = read(m, &z, 1);
 CK(r1 == -1 && errno == EIO, "master read after slave close -> EIO");
 close(m);

 int m2 = posix_openpt(O_RDWR); grantpt(m2); unlockpt(m2);
 int s2 = open(ptsname(m2), O_RDWR);
 close(m2);
 errno = 0;
 int r2 = read(s2, &z, 1);
 CK(r2 == 0, "slave read after master close -> EOF (got %d)", r2);
 close(s2);

 printf("P151 %s (fails=%d)\n", fails ? "FAIL" : "PASS", fails);
 fflush(stdout);
 return fails != 0;
}
