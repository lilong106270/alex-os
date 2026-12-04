/* uxstress - SMP race stress for the LX socket family leftovers of the
 * p6b1 hunt: (A) socketpair slot claim (upairs scan in case 53),
 * (B) named-datagram queue (ux_dg_enqueue/dequeue), (C) netlink slot
 * claim (nl_alloc) + nl_req scratch, (D) named-stream connect storm
 * (ux_stream_connect upair claim + listener pend queue vs accept).
 * Children are barrier-released so the claim windows overlap on
 * multiple CPUs. Every anomaly is counted; the summary line is
 * "UXS DONE fails=<n>". Anomaly detail lines are capped. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>

#define AF_UNIX_L 1
#define AF_NETLINK_L 16
struct sa_un { unsigned short family; char path[108]; };
struct sa_nl { unsigned short family; unsigned short pad; unsigned pid; unsigned groups; };
struct nlh { unsigned len; unsigned short type; unsigned short flags; unsigned seq; unsigned pid; };

static int detail_budget = 24;
static void note(const char* seg, const char* what, long a, long b){
  if(detail_budget > 0){ detail_budget--; printf("UXS %s ANOM %s %ld %ld\n", seg, what, a, b); fflush(stdout); }
}
static void barrier_wait(int fd){ char c; int r = read(fd, &c, 1); (void)r; }
static int read_full(int fd, unsigned char* buf, int n, int timeout_ms){
  int got = 0;
  while(got < n){
    struct pollfd p = { .fd = fd, .events = POLLIN };
    int pr = poll(&p, 1, timeout_ms);
    if(pr <= 0) return -1;
    int r = read(fd, buf + got, n - got);
    if(r <= 0) return -2;
    got += r;
  }
  return 0;
}

/* ---------------- A: socketpair claim ---------------- */
static int segA_child(int id, int bar){
  int fails = 0;
  barrier_wait(bar);
  for(int it = 0; it < 300; it++){
    int sv[2];
    if(socketpair(AF_UNIX_L, SOCK_STREAM, 0, sv) < 0){ note("A", "socketpair", id, errno); fails++; continue; }
    unsigned char pat[32], got[32];
    unsigned tag = 0xA5000000u | ((unsigned)id << 16) | (unsigned)it;
    memcpy(pat, &tag, 4);
    for(int i = 4; i < 32; i++) pat[i] = (unsigned char)(id * 7 + it + i);
    if(write(sv[0], pat, 32) != 32){ note("A", "write", id, it); fails++; }
    else if(read_full(sv[1], got, 32, 3000) != 0){ note("A", "read", id, it); fails++; }
    else if(memcmp(pat, got, 32) != 0){ note("A", "XTALK", id, it); fails++; }
    close(sv[0]); close(sv[1]);
  }
  return fails;
}

/* ---------------- B: datagram queue ---------------- */
#define B_MSGS 200
static int segB_sender(int id, int bar){
  int fails = 0;
  barrier_wait(bar);
  int fd = socket(AF_UNIX_L, SOCK_DGRAM, 0);
  if(fd < 0){ note("B", "socket", id, errno); return 1; }
  struct sa_un un; memset(&un, 0, sizeof un); un.family = AF_UNIX_L; strcpy(un.path, "/uxsdg");
  for(int s = 0; s < B_MSGS; s++){
    unsigned char m[24];
    unsigned tag = 0xB6000000u | ((unsigned)id << 16) | (unsigned)s;
    memcpy(m, &tag, 4);
    for(int i = 4; i < 24; i++) m[i] = (unsigned char)(id * 13 + s + i);
    int r = sendto(fd, m, 24, 0, (struct sockaddr*)&un, sizeof un);
    if(r != 24){ note("B", "sendto", id, s); fails++; }
  }
  close(fd);
  return fails;
}
static int segB_parent(int bar_r, int bar_w){
  int fd = socket(AF_UNIX_L, SOCK_DGRAM, 0);
  if(fd < 0){ printf("UXS B ANOM bindsocket %d\n", errno); return 1; }
  struct sa_un un; memset(&un, 0, sizeof un); un.family = AF_UNIX_L; strcpy(un.path, "/uxsdg");
  unlink("/uxsdg");
  if(bind(fd, (struct sockaddr*)&un, sizeof un) < 0){ printf("UXS B ANOM bind %d\n", errno); return 1; }
  /* release the senders */
  close(bar_r); char go[2] = { 'g', 'g' }; if(write(bar_w, go, 2) < 0){} close(bar_w);
  static unsigned char seen[2][B_MSGS];
  int total = 0, fails = 0;
  while(total < 2 * B_MSGS){
    struct pollfd p = { .fd = fd, .events = POLLIN };
    if(poll(&p, 1, 20000) <= 0){ note("B", "recv-timeout total", total, 0); fails++; break; }
    unsigned char m[64];
    int r = recv(fd, m, sizeof m, 0);
    if(r != 24){ note("B", "recvlen", r, total); fails++; continue; }
    unsigned tag; memcpy(&tag, m, 4);
    int id = (int)((tag >> 16) & 0xFF), s = (int)(tag & 0xFFFF);
    if((tag & 0xFF000000u) != 0xB6000000u || id < 0 || id > 1 || s >= B_MSGS){ note("B", "PHANTOM", (long)tag, total); fails++; continue; }
    int ok = 1;
    for(int i = 4; i < 24; i++) if(m[i] != (unsigned char)(id * 13 + s + i)) ok = 0;
    if(!ok){ note("B", "corrupt", id, s); fails++; continue; }
    if(seen[id][s]){ note("B", "dup", id, s); fails++; }
    seen[id][s] = 1; total++;
  }
  if(total != 2 * B_MSGS){ note("B", "missing", total, 2 * B_MSGS); fails++; }
  close(fd); unlink("/uxsdg");
  return fails;
}

/* ---------------- C: netlink claim + scratch ---------------- */
static int segC_child(int id, int bar){
  int fails = 0;
  barrier_wait(bar);
  for(int it = 0; it < 150; it++){
    int fd = socket(AF_NETLINK_L, SOCK_RAW, 0);
    if(fd < 0){ note("C", "socket", id, errno); fails++; continue; }
    unsigned char req[32]; memset(req, 0, sizeof req);
    struct nlh* h = (struct nlh*)req;
    unsigned seq = 0xC7000000u | ((unsigned)id << 16) | (unsigned)it;
    h->len = 32; h->type = 18; h->flags = 0x1 | 0x300; h->seq = seq; h->pid = 0;
    *(unsigned*)(req + 20) = 0;   /* ifi index: dump all */
    if(send(fd, req, 32, 0) != 32){ note("C", "send", id, it); fails++; close(fd); continue; }
    int got_done = 0, bad = 0, any = 0;
    while(!got_done){
      struct pollfd p = { .fd = fd, .events = POLLIN };
      if(poll(&p, 1, 3000) <= 0) break;
      unsigned char buf[4096];
      int r = recv(fd, buf, sizeof buf, 0);
      if(r < 16) break;
      any = 1;
      for(int off = 0; off + 16 <= r; ){
        struct nlh* m = (struct nlh*)(buf + off);
        if(m->len < 16) break;
        if(m->seq != seq){ bad = 1; note("C", "seq", (long)m->seq, (long)seq); }
        if(m->type == 3) got_done = 1;
        off += (int)((m->len + 3) & ~3u);
      }
    }
    if(!any){ note("C", "noreply", id, it); fails++; }
    if(bad) fails++;
    close(fd);
  }
  return fails;
}

/* ---------------- D: connect storm / pend queue ---------------- */
#define D_PER 40
static int d_ready_w = -1;
static int segD_server(int ncli){
  int ls = socket(AF_UNIX_L, SOCK_STREAM, 0);
  if(ls < 0){ printf("UXS D ANOM socket %d\n", errno); return 1; }
  struct sa_un un; memset(&un, 0, sizeof un); un.family = AF_UNIX_L; strcpy(un.path, "/uxsstorm");
  unlink("/uxsstorm");
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("UXS D ANOM bind %d\n", errno); return 1; }
  if(listen(ls, 16) < 0){ printf("UXS D ANOM listen %d\n", errno); return 1; }
  if(d_ready_w >= 0){ if(write(d_ready_w, "R", 1) < 0){} close(d_ready_w); }
  int fails = 0, served = 0, total = ncli * D_PER;
  while(served < total){
    struct pollfd p = { .fd = ls, .events = POLLIN };
    if(poll(&p, 1, 30000) <= 0){ note("D", "accept-timeout", served, total); fails++; break; }
    int c = accept(ls, 0, 0);
    if(c < 0){ note("D", "accept", errno, served); fails++; continue; }
    unsigned char b = 0;
    if(read_full(c, &b, 1, 5000) != 0){ note("D", "srvread", served, 0); fails++; }
    else {
      unsigned char ack = (unsigned char)(b ^ 0xFF);
      if(write(c, &ack, 1) != 1){ note("D", "srvwrite", served, 0); fails++; }
    }
    close(c); served++;
  }
  if(served != total){ note("D", "served", served, total); fails++; }
  close(ls); unlink("/uxsstorm");
  return fails;
}
static int segD_client(int id, int bar){
  int fails = 0;
  barrier_wait(bar);
  struct sa_un un; memset(&un, 0, sizeof un); un.family = AF_UNIX_L; strcpy(un.path, "/uxsstorm");
  for(int it = 0; it < D_PER; it++){
    int fd = socket(AF_UNIX_L, SOCK_STREAM, 0);
    if(fd < 0){ note("D", "socket", id, errno); fails++; continue; }
    if(connect(fd, (struct sockaddr*)&un, sizeof un) < 0){ note("D", "connect", id, errno); fails++; close(fd); continue; }
    unsigned char b = (unsigned char)(id * 61 + it), ack = 0;
    if(write(fd, &b, 1) != 1){ note("D", "write", id, it); fails++; }
    else if(read_full(fd, &ack, 1, 5000) != 0){ note("D", "ackread", id, it); fails++; }
    else if(ack != (unsigned char)(b ^ 0xFF)){ note("D", "ackval", id, it); fails++; }
    close(fd);
  }
  return fails;
}

static int run_kids(const char* seg, int nkids, int (*fn)(int, int), int with_barrier){
  int bar[2] = { -1, -1 };
  if(with_barrier && pipe(bar) < 0){ printf("UXS %s ANOM pipe\n", seg); return 1; }
  pid_t kids[8]; int spawned = 0;
  for(int i = 0; i < nkids; i++){
    pid_t ch = fork();
    if(ch == 0){ if(with_barrier) close(bar[1]); _exit(fn(i, with_barrier ? bar[0] : -1)); }
    if(ch > 0) kids[spawned++] = ch;
  }
  if(with_barrier){ close(bar[0]); for(int i = 0; i < spawned; i++) if(write(bar[1], "g", 1) < 0){} close(bar[1]); }
  int fails = 0;
  for(int i = 0; i < spawned; i++){ int st = 0; waitpid(kids[i], &st, 0); if(WIFEXITED(st)) fails += WEXITSTATUS(st); else { note(seg, "kidcrash", i, st); fails++; } }
  printf("UXS %s fails=%d\n", seg, fails); fflush(stdout);
  return fails;
}

int main(int argc, char** argv){
  const char* only = argc > 1 ? argv[1] : "ABCD";
  alarm(560);
  int fails = 0;
  if(strchr(only, 'A')) fails += run_kids("A", 2, segA_child, 1);
  if(strchr(only, 'B')){
    int bar[2]; if(pipe(bar) < 0){ printf("UXS B ANOM pipe\n"); fails++; }
    else {
      pid_t k[2]; int sp = 0;
      for(int i = 0; i < 2; i++){ pid_t ch = fork(); if(ch == 0){ close(bar[1]); _exit(segB_sender(i, bar[0])); } if(ch > 0) k[sp++] = ch; }
      int pf = segB_parent(bar[0], bar[1]);
      int cf = 0; for(int i = 0; i < sp; i++){ int st = 0; waitpid(k[i], &st, 0); if(WIFEXITED(st)) cf += WEXITSTATUS(st); else cf++; }
      printf("UXS B fails=%d\n", pf + cf); fflush(stdout); fails += pf + cf;
    }
  }
  if(strchr(only, 'C')) fails += run_kids("C", 3, segC_child, 1);
  if(strchr(only, 'D')){
    int rp[2];
    if(pipe(rp) < 0){ printf("UXS D ANOM pipe\n"); fails++; }
    else {
      d_ready_w = rp[1];
      pid_t srv = fork();
      if(srv == 0){ close(rp[0]); _exit(segD_server(3)); }
      close(rp[1]);
      char rc = 0; int rr = read(rp[0], &rc, 1); close(rp[0]);
      if(rr != 1 || rc != 'R'){ printf("UXS D ANOM noready\n"); fails++; }
      else fails += run_kids("D", 3, segD_client, 1);
      int st = 0; waitpid(srv, &st, 0);
      if(WIFEXITED(st)) fails += WEXITSTATUS(st); else { note("D", "srvcrash", st, 0); fails++; }
    }
  }
  printf("UXS DONE fails=%d\n", fails);
  fflush(stdout);
  return fails ? 1 : 0;
}
