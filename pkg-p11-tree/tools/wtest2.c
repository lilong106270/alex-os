/* wtest2 - P6b step 2: first wl_shm client on screen.
 * One binary, forked: child = compositor, parent = client.
 * Client: registry -> bind wl_compositor + wl_shm -> create_surface ->
 * create_pool (memfd via SCM_RIGHTS) -> create_buffer -> attach ->
 * commit frame 1 (left red / right green), then frame 2 (left blue /
 * right yellow). Compositor: composites the attached shm buffer into
 * its own canvas memfd and PRESENTs (frame 1) / REFRESHes (frame 2)
 * it into a real WM window via the o110 ioctls.
 * Geometry + colors mirror probe139 (200x120, window at 100,100) so
 * the harness samples the same pixels (150,180) / (250,180).
 * Server read discipline (o111 fdq sharp edge): data reads are strictly
 * header-then-body via plain recv, never bulk; the ONE fd-carrying
 * message (create_pool) reads its body via recvmsg, so the popped fd
 * is exactly that message's (fdq order == message order, pops happen
 * in message order, and plain recvfrom never pops). NOTE: this is
 * guest-correct but host-Linux-incompatible - Linux attaches the fd
 * to the first byte read and discards it if that read is plain recv,
 * so a host run stops at "pool fd missing" while the guest run works;
 * the host baseline therefore validates framing/registry/bind only,
 * fd delivery is guest-validated (o106 already proved the fdq path). */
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

static void put32(unsigned char* b, int* o, unsigned int v){ memcpy(b + *o, &v, 4); *o += 4; }
static void put16(unsigned char* b, int* o, unsigned int v){ b[*o] = v & 0xff; b[*o + 1] = (v >> 8) & 0xff; *o += 2; }
static void putstr(unsigned char* b, int* o, const char* s){
  unsigned int n = (unsigned int)strlen(s) + 1;
  put32(b, o, n); memcpy(b + *o, s, n); *o += n;
  while(*o % 4){ b[*o] = 0; (*o)++; }
}
static unsigned int get32(const unsigned char* b, int o){ unsigned int v; memcpy(&v, b + o, 4); return v; }
static int sendall(int fd, const unsigned char* b, int n){
  while(n > 0){ int r = send(fd, b, n, 0); if(r <= 0) return -1; b += r; n -= r; }
  return 0;
}
/* read exactly n bytes (plain recv, no fd interaction) */
static int read_exact(int fd, unsigned char* b, int n){
  int got = 0;
  while(got < n){ int r = recv(fd, b + got, n - got, 0); if(r <= 0) return -1; got += r; }
  return 0;
}
/* read exactly n bytes via recvmsg, capturing one passed fd (or -2 if none) */
static int read_body_fd(int fd, unsigned char* b, int n, int* out_fd){
  struct iovec iov = { b, (size_t)n };
  char ctrl[CMSG_SPACE(sizeof(int))];
  struct msghdr msg; memset(&msg, 0, sizeof msg);
  msg.msg_iov = &iov; msg.msg_iovlen = 1;
  msg.msg_control = ctrl; msg.msg_controllen = sizeof(ctrl);
  int got = 0;
  while(got < n){
    struct iovec iv = { b + got, (size_t)(n - got) };
    msg.msg_iov = &iv;
    int r = recvmsg(fd, &msg, 0);
    if(r <= 0) return -1;
    if(got == 0){
      struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
      if(c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
        memcpy(out_fd, CMSG_DATA(c), sizeof(int));
      else *out_fd = -2;
    }
    got += r;
  }
  return 0;
}
static int send_msg_fd(int fd, const unsigned char* b, int n, int passfd){
  struct iovec iov = { (void*)b, (size_t)n };
  char ctrl[CMSG_SPACE(sizeof(int))];
  struct msghdr msg; memset(&msg, 0, sizeof msg);
  msg.msg_iov = &iov; msg.msg_iovlen = 1;
  msg.msg_control = ctrl; msg.msg_controllen = sizeof(ctrl);
  struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
  c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(c), &passfd, sizeof(int));
  int r = sendmsg(fd, &msg, 0);
  return r == n ? 0 : -1;
}

/* ---------------- compositor ---------------- */
static const char* k_iface[4] = {"wl_compositor", "wl_shm", "wl_seat", "xdg_wm_base"};
static int canvas_fd = -1;
static unsigned int* canvas_map = 0;
static int presented = 0;

static int comp_present(int w, int h){
  struct { unsigned int w, h, stride, fmt, x, y; char title[28]; char pad[4]; } arg;
  memset(&arg, 0, sizeof arg);
  arg.w = w; arg.h = h; arg.stride = w * 4; arg.fmt = 1; arg.x = 100; arg.y = 100;
  strcpy(arg.title, "W2");
  long win = ioctl(canvas_fd, IOC_PRESENT, &arg);
  if(win < 0){ printf("W2 FAIL present errno=%d\n", errno); fflush(stdout); return -1; }
  printf("W2 PRESENTED win=%ld\n", win); fflush(stdout);
  return 0;
}
static int comp_refresh(void){
  long rr = ioctl(canvas_fd, IOC_REFRESH, 0);
  if(rr != 0){ printf("W2 FAIL refresh rc=%ld errno=%d\n", rr, errno); fflush(stdout); return -1; }
  printf("W2 REFRESHED\n"); fflush(stdout);
  return 0;
}

static int compositor(void){
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  if(ls < 0) return 1;
  unlink("/wayland-0");   /* host runs leave a stale socket file; guest ux paths are namespace strings, no-op there */
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, "/wayland-0");
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("W2 FAIL bind errno=%d\n", errno); fflush(stdout); return 1; }
  if(listen(ls, 4) < 0) return 1;
  int cfd = accept(ls, 0, 0);
  if(cfd < 0) return 1;
  /* object ids learned from the client's messages */
  int reg_id = 0, comp_id = 0, shm_id = 0, surf_id = 0, pool_id = 0;
  int pool_fd = -1, pool_size = 0; unsigned char* pool_map = 0;
  int pend_buf = 0;   /* attached buffer id awaiting commit */
  int buf_pool_off = 0, buf_w = 0, buf_h = 0, buf_stride = 0;
  unsigned char hdr[8];
  for(;;){
    if(read_exact(cfd, hdr, 8) < 0) break;   /* EOF: client done */
    unsigned int id = get32(hdr, 0);
    unsigned int op = hdr[4] | (hdr[5] << 8);
    unsigned int sz = hdr[6] | (hdr[7] << 8);
    if(sz < 8 || sz > 4096) break;
    int body_n = (int)sz - 8;
    unsigned char body[4096];
    int is_pool = (id == shm_id && shm_id && op == 0);
    int got_fd = -1;
    if(is_pool){
      if(read_body_fd(cfd, body, body_n, &got_fd) < 0) break;
      if(got_fd < 0){ printf("W2 FAIL pool fd missing\n"); fflush(stdout); return 1; }
    } else if(body_n > 0){
      if(read_exact(cfd, body, body_n) < 0) break;
    }
    if(id == 1 && op == 1){                       /* get_registry */
      reg_id = (int)get32(body, 0);
      unsigned char out[1024]; int o = 0;
      for(int g = 0; g < 4; g++){
        int h = o;
        put32(out, &o, (unsigned int)reg_id); put16(out, &o, 0); put16(out, &o, 0);
        put32(out, &o, (unsigned int)(g + 1)); putstr(out, &o, k_iface[g]); put32(out, &o, 1);
        int s2 = o - h; out[h + 6] = s2 & 0xff; out[h + 7] = (s2 >> 8) & 0xff;
      }
      if(sendall(cfd, out, o) < 0) break;
    } else if(id == 1 && op == 0){                /* sync */
      unsigned int cb = get32(body, 0);
      unsigned char out[12]; int o = 0;
      put32(out, &o, cb); put16(out, &o, 0); put16(out, &o, 12); put32(out, &o, 1);
      if(sendall(cfd, out, o) < 0) break;
    } else if(id == reg_id && reg_id && op == 0){ /* registry.bind */
      unsigned int nm = get32(body, 0);
      unsigned int sl = get32(body, 4);
      char iface[128]; unsigned int cn = sl < 127 ? sl : 127;
      memcpy(iface, body + 8, cn); iface[cn] = 0;
      unsigned int nid = get32(body, 8 + ((sl + 3) & ~3) + 4);
      if(!strcmp(iface, "wl_compositor")) comp_id = (int)nid;
      else if(!strcmp(iface, "wl_shm")) shm_id = (int)nid;
      (void)nm;
    } else if(id == shm_id && shm_id && op == 0){ /* shm.create_pool */
      pool_id = (int)get32(body, 0);
      pool_size = (int)get32(body, 4);
      pool_fd = got_fd;
      pool_map = mmap(0, pool_size, PROT_READ, MAP_SHARED, pool_fd, 0);
      if(pool_map == MAP_FAILED){ printf("W2 FAIL pool mmap errno=%d\n", errno); fflush(stdout); return 1; }
    } else if(id == comp_id && comp_id && op == 0){ /* compositor.create_surface */
      surf_id = (int)get32(body, 0);
    } else if(id == pool_id && pool_id && op == 0){ /* pool.create_buffer: new_id, off, w, h, stride, fmt */
      buf_w = (int)get32(body, 8); buf_h = (int)get32(body, 12); buf_stride = (int)get32(body, 16);
      buf_pool_off = (int)get32(body, 4);
    } else if(id == surf_id && surf_id && op == 1){ /* surface.attach: buffer, x, y */
      pend_buf = (int)get32(body, 0);
    } else if(id == surf_id && surf_id && op == 6){ /* surface.commit */
      if(!pool_map || !pend_buf){ printf("W2 FAIL commit without buffer\n"); fflush(stdout); return 1; }
      if(!canvas_map){
        canvas_fd = (int)syscall(SYS_memfd_create, "w2canvas", 0);
        if(canvas_fd < 0 || ftruncate(canvas_fd, SZ) < 0){ printf("W2 FAIL canvas memfd errno=%d\n", errno); fflush(stdout); return 1; }
        canvas_map = mmap(0, SZ, PROT_READ | PROT_WRITE, MAP_SHARED, canvas_fd, 0);
        if(canvas_map == MAP_FAILED){ printf("W2 FAIL canvas mmap errno=%d\n", errno); fflush(stdout); return 1; }
      }
      unsigned char* src = pool_map + buf_pool_off;
      for(int y = 0; y < buf_h && y < H; y++)
        memcpy((unsigned char*)canvas_map + y * STRIDE, src + y * buf_stride, (buf_w < W ? buf_w : W) * 4);
      if(!presented){ if(comp_present(buf_w, buf_h) < 0) return 1; presented = 1; }
      else if(comp_refresh() < 0) return 1;
      /* wl_buffer.release on the committed buffer */
      unsigned char rel[8]; int o = 0;
      put32(rel, &o, (unsigned int)pend_buf); put16(rel, &o, 0); put16(rel, &o, 8);
      if(sendall(cfd, rel, o) < 0) break;
    }
    /* all other opcodes (damage etc.): skipped by size */
  }
  printf("W2 SERVER DONE\n"); fflush(stdout);
  return 0;
}

/* ---------------- client ---------------- */
static void fill(unsigned int* px, unsigned int left, unsigned int right){
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
      px[y * W + x] = x < W / 2 ? left : right;
}
static int send_msg(int fd, unsigned int id, unsigned int op, const unsigned char* args, int nargs){
  unsigned char b[4096]; int o = 0;
  put32(b, &o, id); put16(b, &o, op); put16(b, &o, 0);
  memcpy(b + o, args, nargs); o += nargs;
  b[6] = o & 0xff; b[7] = (o >> 8) & 0xff;
  return sendall(fd, b, o);
}
static int client(void){
  int fd = -1;
  for(int t = 0; t < 50 && fd < 0; t++){
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if(fd < 0) return 1;
    struct sockaddr_un un; memset(&un, 0, sizeof un);
    un.sun_family = AF_UNIX; strcpy(un.sun_path, "/wayland-0");
    if(connect(fd, (struct sockaddr*)&un, sizeof un) < 0){ close(fd); fd = -1; usleep(100000); }
  }
  if(fd < 0){ printf("W2 FAIL connect errno=%d\n", errno); fflush(stdout); return 1; }
  /* get_registry (id 2) + sync (id 3) */
  unsigned char a[8]; int o = 0; put32(a, &o, 2);
  if(send_msg(fd, 1, 1, a, 4) < 0) return 1;
  o = 0; put32(a, &o, 3);
  if(send_msg(fd, 1, 0, a, 4) < 0) return 1;
  /* read until wl_compositor + wl_shm globals seen */
  int have_c = 0, have_s = 0;
  unsigned char hdr[8];
  while(!(have_c && have_s)){
    if(read_exact(fd, hdr, 8) < 0){ printf("W2 FAIL registry EOF\n"); fflush(stdout); return 1; }
    unsigned int id = get32(hdr, 0), op = hdr[4] | (hdr[5] << 8), sz = hdr[6] | (hdr[7] << 8);
    if(sz < 8 || sz > 4096){ printf("W2 FAIL registry size\n"); fflush(stdout); return 1; }
    unsigned char body[4096];
    if(sz > 8 && read_exact(fd, body, (int)sz - 8) < 0) return 1;
    if(id == 2 && op == 0){
      unsigned int sl = get32(body, 4);
      char iface[128]; unsigned int cn = sl < 127 ? sl : 127;
      memcpy(iface, body + 8, cn); iface[cn] = 0;
      if(!strcmp(iface, "wl_compositor")) have_c = 1;
      else if(!strcmp(iface, "wl_shm")) have_s = 1;
    }
  }
  printf("W2 REGISTRY OK\n"); fflush(stdout);
  /* bind wl_compositor (name 1 -> id 4), wl_shm (name 2 -> id 5) */
  unsigned char b[256]; o = 0;
  put32(b, &o, 1); putstr(b, &o, "wl_compositor"); put32(b, &o, 1); put32(b, &o, 4);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0;
  put32(b, &o, 2); putstr(b, &o, "wl_shm"); put32(b, &o, 1); put32(b, &o, 5);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  /* create_surface (id 6) */
  o = 0; put32(b, &o, 6);
  if(send_msg(fd, 4, 0, b, o) < 0) return 1;
  /* pool memfd + frame 1 */
  int mfd = (int)syscall(SYS_memfd_create, "w2frame", 0);
  if(mfd < 0 || ftruncate(mfd, SZ) < 0){ printf("W2 FAIL memfd errno=%d\n", errno); fflush(stdout); return 1; }
  unsigned int* px = mmap(0, SZ, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
  if(px == MAP_FAILED){ printf("W2 FAIL mmap errno=%d\n", errno); fflush(stdout); return 1; }
  fill(px, RED, GREEN);
  /* create_pool (id 7) with fd */
  o = 0; put32(b, &o, 7); put32(b, &o, SZ);
  unsigned char msg[64]; int mo = 0;
  put32(msg, &mo, 5); put16(msg, &mo, 0); put16(msg, &mo, (unsigned int)(8 + o)); memcpy(msg + mo, b, o); mo += o;
  if(send_msg_fd(fd, msg, mo, mfd) < 0){ printf("W2 FAIL create_pool send\n"); fflush(stdout); return 1; }
  /* create_buffer (id 8): off 0, 200x120, stride 800, fmt 1 */
  o = 0; put32(b, &o, 8); put32(b, &o, 0); put32(b, &o, W); put32(b, &o, H); put32(b, &o, STRIDE); put32(b, &o, 1);
  if(send_msg(fd, 7, 0, b, o) < 0) return 1;
  /* attach + damage + commit (frame 1) */
  o = 0; put32(b, &o, 8); put32(b, &o, 0); put32(b, &o, 0);
  if(send_msg(fd, 6, 1, b, o) < 0) return 1;
  o = 0; put32(b, &o, 0); put32(b, &o, 0); put32(b, &o, W); put32(b, &o, H);
  if(send_msg(fd, 6, 2, b, o) < 0) return 1;
  if(send_msg(fd, 6, 6, 0, 0) < 0) return 1;
  printf("W2 FRAME1 COMMITTED\n"); fflush(stdout);
  sleep(5);
  /* frame 2 in place */
  fill(px, BLUE, YELLOW);
  o = 0; put32(b, &o, 8); put32(b, &o, 0); put32(b, &o, 0);
  if(send_msg(fd, 6, 1, b, o) < 0) return 1;
  o = 0; put32(b, &o, 0); put32(b, &o, 0); put32(b, &o, W); put32(b, &o, H);
  if(send_msg(fd, 6, 2, b, o) < 0) return 1;
  if(send_msg(fd, 6, 6, 0, 0) < 0) return 1;
  printf("W2 FRAME2 COMMITTED\n"); fflush(stdout);
  sleep(5);
  printf("W2 DONE OK\n"); fflush(stdout);
  close(fd);
  return 0;
}

int main(void){
  pid_t ch = fork();
  if(ch == 0){ _exit(compositor()); }
  int rc = client();
  return rc;
}
