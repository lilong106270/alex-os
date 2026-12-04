/* wtest - P6b step 1: Wayland protocol skeleton round-trip.
 * One binary, forked: child = minimal compositor (binds /wayland-0,
 * answers wl_display.get_registry + sync), parent = minimal client
 * (connects, asks for the registry, prints every global + callback done).
 * No wl_shm / xdg-shell / seat yet - those are later steps.
 * Wire format (Wayland): u32 id, u16 opcode, u16 size (incl 8B header),
 * then args; string = u32 len (incl NUL) + bytes + zero pad to 4. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

static void put32(unsigned char* b, int* o, unsigned int v){
  memcpy(b + *o, &v, 4); *o += 4;
}
static void put16(unsigned char* b, int* o, unsigned int v){
  b[*o] = v & 0xff; b[*o + 1] = (v >> 8) & 0xff; *o += 2;
}
static void putstr(unsigned char* b, int* o, const char* s){
  unsigned int n = (unsigned int)strlen(s) + 1;
  put32(b, o, n); memcpy(b + *o, s, n); *o += n;
  while(*o % 4){ b[*o] = 0; (*o)++; }
}
static int sendall(int fd, const unsigned char* b, int n){
  while(n > 0){ int r = send(fd, b, n, 0); if(r <= 0) return -1; b += r; n -= r; }
  return 0;
}
static unsigned int get32(const unsigned char* b, int o){
  unsigned int v; memcpy(&v, b + o, 4); return v;
}

/* ---- compositor (child) ---- */
static const char* k_iface[4] = {"wl_compositor", "wl_shm", "wl_seat", "xdg_wm_base"};

static int serve(int cfd){
  unsigned char buf[8192]; int len = 0;
  int reg_id = 0;
  for(;;){
    int r = recv(cfd, buf + len, (int)sizeof buf - len, 0);
    if(r <= 0) return -1;
    len += r;
    while(len >= 8){
      unsigned int id = get32(buf, 0);
      unsigned int op = buf[4] | (buf[5] << 8);
      unsigned int sz = buf[6] | (buf[7] << 8);
      if(sz < 8 || sz > (unsigned int)len) break;   /* wait for the rest */
      if(id == 1 && op == 1 && sz >= 12){            /* get_registry */
        reg_id = (int)get32(buf, 8);
        unsigned char out[1024]; int o = 0;
        for(int g = 0; g < 4; g++){
          int h = o;
          put32(out, &o, (unsigned int)reg_id); put16(out, &o, 0); put16(out, &o, 0);
          put32(out, &o, (unsigned int)(g + 1)); putstr(out, &o, k_iface[g]); put32(out, &o, 1);
          int sz2 = o - h; out[h + 6] = sz2 & 0xff; out[h + 7] = (sz2 >> 8) & 0xff;
        }
        if(sendall(cfd, out, o) < 0) return -1;
      } else if(id == 1 && op == 0 && sz >= 12){    /* sync */
        unsigned int cb = get32(buf, 8);
        unsigned char out[12]; int o = 0;
        put32(out, &o, cb); put16(out, &o, 0); put16(out, &o, 12);
        put32(out, &o, 1);                          /* serial */
        if(sendall(cfd, out, 12) < 0) return -1;
        return 0;                                   /* served one client */
      }
      memmove(buf, buf + sz, len - sz); len -= sz;
    }
  }
  (void)reg_id;
}

static int compositor(void){
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  if(ls < 0){ printf("WTEST compositor socket FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, "/wayland-0");
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("WTEST compositor bind FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  if(listen(ls, 4) < 0){ printf("WTEST compositor listen FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  printf("WTEST compositor listening\n"); fflush(stdout);
  int cfd = accept(ls, 0, 0);
  if(cfd < 0){ printf("WTEST compositor accept FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  int rc = serve(cfd);
  close(cfd); close(ls);
  printf("WTEST compositor served rc=%d\n", rc); fflush(stdout);
  return rc ? 1 : 0;
}

/* ---- client (parent) ---- */
static int client(void){
  int fd = -1;
  for(int t = 0; t < 50 && fd < 0; t++){
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if(fd < 0) return 1;
    struct sockaddr_un un; memset(&un, 0, sizeof un);
    un.sun_family = AF_UNIX; strcpy(un.sun_path, "/wayland-0");
    if(connect(fd, (struct sockaddr*)&un, sizeof un) < 0){ close(fd); fd = -1; usleep(100000); }
  }
  if(fd < 0){ printf("WTEST client connect FAIL errno=%d\n", errno); fflush(stdout); return 1; }
  unsigned char out[32]; int o = 0;
  put32(out, &o, 1); put16(out, &o, 1); put16(out, &o, 12); put32(out, &o, 2);  /* get_registry -> id 2 */
  put32(out, &o, 1); put16(out, &o, 0); put16(out, &o, 12); put32(out, &o, 3);  /* sync -> id 3 */
  if(sendall(fd, out, o) < 0){ printf("WTEST client send FAIL\n"); fflush(stdout); return 1; }
  unsigned char buf[8192]; int len = 0, globals = 0, done = 0;
  while(!done){
    int r = recv(fd, buf + len, (int)sizeof buf - len, 0);
    if(r <= 0) break;
    len += r;
    while(len >= 8){
      unsigned int id = get32(buf, 0);
      unsigned int op = buf[4] | (buf[5] << 8);
      unsigned int sz = buf[6] | (buf[7] << 8);
      if(sz < 8 || sz > (unsigned int)len) break;
      if(id == 2 && op == 0 && sz >= 20){
        unsigned int name = get32(buf, 8);
        unsigned int sl = get32(buf, 12);
        char iface[128]; unsigned int cn = sl < 127 ? sl : 127;
        memcpy(iface, buf + 16, cn); iface[cn] = 0;
        unsigned int ver = get32(buf, 16 + ((sl + 3) & ~3));
        printf("WTEST GLOBAL %u %s %u\n", name, iface, ver); fflush(stdout);
        globals++;
      } else if(id == 3 && op == 0){
        printf("WTEST CALLBACK DONE serial=%u\n", get32(buf, 8)); fflush(stdout);
        done = 1;
      }
      memmove(buf, buf + sz, len - sz); len -= sz;
    }
  }
  close(fd);
  int ok = (globals == 4 && done);
  printf("WTEST DONE %s\n", ok ? "OK" : "FAIL"); fflush(stdout);
  return ok ? 0 : 1;
}

int main(void){
  pid_t ch = fork();
  if(ch == 0){ _exit(compositor()); }
  int rc = client();
  int st = 0; waitpid(ch, &st, 0);
  return rc;
}
