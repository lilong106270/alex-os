/* o121 probe149: ioctl fidelity.
 *  - SIOCGIFCONF / SIOCGIFADDR / SIOCGIFNETMASK / SIOCGIFFLAGS /
 *    SIOCGIFHWADDR on a UDP socket (lo + eth0, live values)
 *  - SIOCGIF* on a regular file must be ENOTTY
 *  - TIOCGWINSZ default 80x24, TIOCSWINSZ round-trip (tty only)
 *  - TCGETS/TCSETS round-trip: a modified termios reads back (tty)
 *  - FIOCLEX / FIONCLEX toggle FD_CLOEXEC (checked via F_GETFD) */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <termios.h>

static int fails = 0;
#define CK(cond, ...) do{ if(cond){ printf("ok: "); printf(__VA_ARGS__); printf("\n"); } else { printf("FAIL: "); printf(__VA_ARGS__); printf(" (errno=%d)\n", errno); fails++; } }while(0)

int main(void){
 int s = socket(AF_INET, SOCK_DGRAM, 0);
 CK(s >= 0, "udp socket");

 /* --- interface enumeration --- */
 char buf[4096];
 struct ifconf ifc; ifc.ifc_len = sizeof(buf); ifc.ifc_buf = buf;
 int r = ioctl(s, SIOCGIFCONF, &ifc);
 CK(r == 0, "SIOCGIFCONF rc=%d", r);
 int n = ifc.ifc_len / (int)sizeof(struct ifreq);
 printf("ifconf: %d interfaces\n", n);
 struct ifreq *reqs = (struct ifreq *)buf;
 int have_lo = 0, have_eth = 0; char ethname[IFNAMSIZ] = "";
 for(int i = 0; i < n; i++){
  struct sockaddr_in *a = (struct sockaddr_in *)&reqs[i].ifr_addr;
  printf("  %s %s\n", reqs[i].ifr_name, inet_ntoa(a->sin_addr));
  if(!strcmp(reqs[i].ifr_name, "lo") && a->sin_addr.s_addr == inet_addr("127.0.0.1")) have_lo = 1;
  if(strcmp(reqs[i].ifr_name, "lo") && a->sin_addr.s_addr == inet_addr("10.0.2.15")){
   have_eth = 1; strcpy(ethname, reqs[i].ifr_name);
  }
 }
 CK(have_lo, "lo present with 127.0.0.1");
 CK(have_eth, "eth0-class iface present with 10.0.2.15 (name=%s)", ethname);

 if(have_eth){
  struct ifreq rq; memset(&rq, 0, sizeof(rq)); strcpy(rq.ifr_name, ethname);
  r = ioctl(s, SIOCGIFADDR, &rq);
  CK(r == 0 && ((struct sockaddr_in *)&rq.ifr_addr)->sin_addr.s_addr == inet_addr("10.0.2.15"),
     "SIOCGIFADDR %s", ethname);
  memset(&rq, 0, sizeof(rq)); strcpy(rq.ifr_name, ethname);
  r = ioctl(s, SIOCGIFNETMASK, &rq);
  CK(r == 0 && ((struct sockaddr_in *)&rq.ifr_addr)->sin_addr.s_addr == inet_addr("255.255.255.0"),
     "SIOCGIFNETMASK 255.255.255.0");
  memset(&rq, 0, sizeof(rq)); strcpy(rq.ifr_name, ethname);
  r = ioctl(s, SIOCGIFFLAGS, &rq);
  CK(r == 0 && (rq.ifr_flags & IFF_UP) && (rq.ifr_flags & IFF_RUNNING),
     "SIOCGIFFLAGS up+running (0x%x)", rq.ifr_flags);
  memset(&rq, 0, sizeof(rq)); strcpy(rq.ifr_name, ethname);
  r = ioctl(s, SIOCGIFHWADDR, &rq);
  int anynz = 0; for(int i = 0; i < 6; i++) if(rq.ifr_hwaddr.sa_data[i]) anynz = 1;
  CK(r == 0 && rq.ifr_hwaddr.sa_family == ARPHRD_ETHER && anynz,
     "SIOCGIFHWADDR ether + nonzero");
  memset(&rq, 0, sizeof(rq)); strcpy(rq.ifr_name, "nosuch0");
  errno = 0; r = ioctl(s, SIOCGIFADDR, &rq);
  CK(r == -1 && errno == ENODEV, "SIOCGIFADDR unknown iface -> ENODEV");
 }

 /* SIOCGIF* on a non-socket: ENOTTY */
 int f = open("/p149tmp", O_RDWR | O_CREAT | O_TRUNC, 0644);
 struct ifreq rq; memset(&rq, 0, sizeof(rq)); strcpy(rq.ifr_name, "lo");
 errno = 0; r = ioctl(f, SIOCGIFADDR, &rq);
 CK(r == -1 && errno == ENOTTY, "SIOCGIFADDR on regular file -> ENOTTY");
 close(f); unlink("/p149tmp");

 /* --- tty ioctls (guest console only) --- */
 if(isatty(0)){
  struct winsize ws; memset(&ws, 0, sizeof(ws));
  r = ioctl(0, TIOCGWINSZ, &ws);
  CK(r == 0 && ws.ws_col == 80 && ws.ws_row == 24, "TIOCGWINSZ default 80x24 (%dx%d)", ws.ws_col, ws.ws_row);
  struct winsize nw; memset(&nw, 0, sizeof(nw)); nw.ws_col = 132; nw.ws_row = 43;
  r = ioctl(0, TIOCSWINSZ, &nw);
  CK(r == 0, "TIOCSWINSZ rc");
  memset(&ws, 0, sizeof(ws));
  r = ioctl(0, TIOCGWINSZ, &ws);
  CK(r == 0 && ws.ws_col == 132 && ws.ws_row == 43, "TIOCGWINSZ reads back 132x43 (%dx%d)", ws.ws_col, ws.ws_row);

  struct termios t0, t1, t2;
  r = tcgetattr(0, &t0);
  CK(r == 0, "tcgetattr");
  t1 = t0; t1.c_lflag &= ~ECHO; t1.c_cc[VMIN] = 7;
  r = tcsetattr(0, TCSANOW, &t1);
  CK(r == 0, "tcsetattr");
  r = tcgetattr(0, &t2);
  CK(r == 0 && !(t2.c_lflag & ECHO) && t2.c_cc[VMIN] == 7,
     "termios round-trip (ECHO clear, VMIN=7)");
  tcsetattr(0, TCSANOW, &t0);
 } else {
  printf("skip: stdin not a tty on host\n");
 }

 /* --- FIOCLEX / FIONCLEX --- */
 r = ioctl(s, FIOCLEX, NULL);
 int fl = fcntl(s, F_GETFD);
 CK(r == 0 && (fl & FD_CLOEXEC), "FIOCLEX sets FD_CLOEXEC");
 r = ioctl(s, FIONCLEX, NULL);
 fl = fcntl(s, F_GETFD);
 CK(r == 0 && !(fl & FD_CLOEXEC), "FIONCLEX clears FD_CLOEXEC");

 printf("P149 %s (fails=%d)\n", fails ? "FAIL" : "PASS", fails);
 return fails != 0;
}
