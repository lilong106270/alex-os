/* wtest5 - P6b step 5: data-device (clipboard).
 * One binary, forked: child = compositor, parent = client.
 * Same two-toplevel xdg-shell setup as wtest3/wtest4 (titles W5A /
 * W5B, tiled 400x120 canvas), plus wl_data_device_manager:
 * the client creates a wl_data_source, offers two mime types and
 * set_selection()s it on its wl_data_device; the compositor mints
 * a wl_data_offer (compositor-chosen id in the client id space),
 * announces it with one offer event per mime and sends selection.
 * data_offer.receive(mime, memfd) is forwarded to the source as a
 * wl_data_source.send event carrying the same fd (SCM_RIGHTS,
 * reusing the o106/o107 fd passing); the source writes its payload
 * into the memfd and the paste side reads it back byte-exact.
 * An unoffered mime is not forwarded, so its memfd stays empty.
 * A wl_display sync after each receive is the barrier: the
 * compositor forwards before answering, so done means final.
 * Also covered: selection clear (source = 0) and reselection with
 * a second source and a different payload. */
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

#define SW 200
#define SH 120
#define SSTRIDE (SW * 4)
#define SSZ (SSTRIDE * SH)
#define CW 400
#define CH 120
#define CSTRIDE (CW * 4)
#define CSZ (CSTRIDE * CH)
#define RED   0x00FF0000u
#define GREEN 0x0000FF00u
#define BLUE  0x000000FFu
#define YELLOW 0x00FFFF00u
#define IOC_PRESENT 0xA100
#define IOC_REFRESH 0xA101
#define IOC_SEAT_POLL 0xA102
/* WM window geometry: PRESENT at (100,100), canvas 400x120, title bar 24 */
#define WIN_X 100
#define WIN_Y 100
#define TITLE_H 24
/* content rects: A [100,300) x [124,244), B [300,500) x [124,244) */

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
static int read_exact(int fd, unsigned char* b, int n){
  int got = 0;
  while(got < n){ int r = recv(fd, b + got, n - got, 0); if(r <= 0) return -1; got += r; }
  return 0;
}
static int read_body_fd(int fd, unsigned char* b, int n, int* out_fd){
  char ctrl[CMSG_SPACE(sizeof(int))];
  struct msghdr msg; memset(&msg, 0, sizeof msg);
  msg.msg_control = ctrl; msg.msg_controllen = sizeof(ctrl);
  int got = 0;
  while(got < n){
    struct iovec iv = { b + got, (size_t)(n - got) };
    msg.msg_iov = &iv; msg.msg_iovlen = 1;
    msg.msg_controllen = sizeof(ctrl);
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
  return sendmsg(fd, &msg, 0) == n ? 0 : -1;
}
static int send_msg(int fd, unsigned int id, unsigned int op, const unsigned char* args, int nargs){
  unsigned char b[4096]; int o = 0;
  put32(b, &o, id); put16(b, &o, op); put16(b, &o, 0);
  if(nargs > 0){ memcpy(b + o, args, nargs); o += nargs; }
  b[6] = o & 0xff; b[7] = (o >> 8) & 0xff;
  return sendall(fd, b, o);
}

/* ---------------- compositor ---------------- */
static const char* k_iface[5] = {"wl_compositor", "wl_shm", "wl_seat", "xdg_wm_base", "wl_data_device_manager"};
typedef struct { int id; unsigned char* map; int size; } pool_t;
typedef struct { int id; int pool; int off, w, h, stride; } buf_t;
typedef struct { int wl, xdg, top; char title[64]; int configured, acked, slot;
                 int pend_buf; } surf_t;
static pool_t pools[4]; static int npools;
static buf_t bufs[4]; static int nbufs;
static surf_t surfs[2]; static int nsurfs;
static int canvas_fd = -1; static unsigned int* canvas_map = 0; static int presented = 0;
static unsigned int cfg_serial = 0;

static surf_t* surf_by_wl(int id){ for(int i = 0; i < nsurfs; i++) if(surfs[i].wl == id) return &surfs[i]; return 0; }
static surf_t* surf_by_xdg(int id){ for(int i = 0; i < nsurfs; i++) if(surfs[i].xdg == id) return &surfs[i]; return 0; }
static pool_t* pool_by_id(int id){ for(int i = 0; i < npools; i++) if(pools[i].id == id) return &pools[i]; return 0; }
static buf_t* buf_by_id(int id){ for(int i = 0; i < nbufs; i++) if(bufs[i].id == id) return &bufs[i]; return 0; }

static int send_configure(int cfd, surf_t* s){
  unsigned int serial = ++cfg_serial;
  unsigned char b[128]; int o = 0;
  put32(b, &o, (unsigned int)s->top); put16(b, &o, 0); put16(b, &o, 0);
  put32(b, &o, SW); put32(b, &o, SH); put32(b, &o, 0);          /* w, h, states[] */
  b[6] = o & 0xff; b[7] = (o >> 8) & 0xff;
  if(sendall(cfd, b, o) < 0) return -1;
  o = 0;
  put32(b, &o, (unsigned int)s->xdg); put16(b, &o, 0); put16(b, &o, 0);
  put32(b, &o, serial);
  b[6] = o & 0xff; b[7] = (o >> 8) & 0xff;
  if(sendall(cfd, b, o) < 0) return -1;
  s->configured = 1;
  printf("W5 CONFIGURE xdg=%d serial=%u\n", s->xdg, serial); fflush(stdout);
  return 0;
}
static int comp_present(surf_t* s0){
  struct { unsigned int w, h, stride, fmt, x, y; char title[28]; char pad[4]; } arg;
  memset(&arg, 0, sizeof arg);
  arg.w = CW; arg.h = CH; arg.stride = CSTRIDE; arg.fmt = 1; arg.x = 100; arg.y = 100;
  strncpy(arg.title, s0->title[0] ? s0->title : "W5", 27);
  long win = ioctl(canvas_fd, IOC_PRESENT, &arg);
  if(win < 0){ printf("W5 FAIL present errno=%d\n", errno); fflush(stdout); return -1; }
  printf("W5 PRESENTED win=%ld\n", win); fflush(stdout);
  return 0;
}

/* --- data-device state (compositor) ---
 * One current selection source per data_device. set_selection
 * makes the compositor mint a wl_data_offer (ids 40+, compositor-
 * chosen in the client's id space), announce it with one offer
 * event per mime the source offered, then send selection.
 * receive(offer, mime, memfd) is forwarded to the source as a
 * wl_data_source.send event carrying the same fd (SCM_RIGHTS
 * again); the source writes its payload into the memfd. An
 * unoffered mime is not forwarded (the memfd stays empty). */
typedef struct { int id; char mimes[4][64]; int nmimes; } src_t;
typedef struct { int id; int src; } offer_t;
static src_t srcs[2]; static int nsrcs;
static offer_t offers[4]; static int noffers;
static int ddm_id = 0, device_id = 0, next_offer = 40;
static src_t* src_by_id(int id){ for(int i = 0; i < nsrcs; i++) if(srcs[i].id == id) return &srcs[i]; return 0; }
static offer_t* offer_by_id(int id){ for(int i = 0; i < noffers; i++) if(offers[i].id == id) return &offers[i]; return 0; }
static void send_ev(int cfd, unsigned int id, unsigned int op, const unsigned char* args, int nargs){
  unsigned char b[4096]; int o = 0;
  put32(b, &o, id); put16(b, &o, op); put16(b, &o, 0);
  if(nargs > 0){ memcpy(b + o, args, nargs); o += nargs; }
  b[6] = o & 0xff; b[7] = (o >> 8) & 0xff;
  sendall(cfd, b, o);
}
static void send_selection(int cfd, src_t* src){
  int oid = next_offer++;
  if(noffers < 4){ offers[noffers].id = oid; offers[noffers].src = src->id; noffers++; }
  unsigned char a[8]; int o = 0;
  put32(a, &o, (unsigned int)oid);
  send_ev(cfd, (unsigned int)device_id, 0, a, o);              /* data_offer */
  for(int i = 0; i < src->nmimes; i++){
    unsigned char m[128]; int mo = 0;
    putstr(m, &mo, src->mimes[i]);
    send_ev(cfd, (unsigned int)oid, 0, m, mo);                  /* offer.offer(mime) */
  }
  o = 0; put32(a, &o, (unsigned int)oid);
  send_ev(cfd, (unsigned int)device_id, 1, a, o);              /* selection(offer) */
  printf("W5 SELECTION SENT offer=%d src=%d\n", oid, src->id); fflush(stdout);
}

static int compositor(void){
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  if(ls < 0){ printf("W5 FAIL socket errno=%d\n", errno); fflush(stdout); return 1; }
  unlink("/wayland-0");
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, "/wayland-0");
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("W5 FAIL bind errno=%d\n", errno); fflush(stdout); return 1; }
  if(listen(ls, 4) < 0){ printf("W5 FAIL listen errno=%d\n", errno); fflush(stdout); return 1; }
  int cfd = accept(ls, 0, 0);
  if(cfd < 0){ printf("W5 FAIL accept errno=%d\n", errno); fflush(stdout); return 1; }
  int reg_id = 0, comp_id = 0, shm_id = 0, base_id = 0, seat_id = 0;
  unsigned char hdr[8];
  for(;;){
    if(read_exact(cfd, hdr, 8) < 0) break;
    unsigned int id = get32(hdr, 0);
    unsigned int op = hdr[4] | (hdr[5] << 8);
    unsigned int sz = hdr[6] | (hdr[7] << 8);
    if(sz < 8 || sz > 4096) break;
    int body_n = (int)sz - 8;
    unsigned char body[4096];
    int is_pool = (id == shm_id && shm_id && op == 0);
    int is_recv = (offer_by_id((int)id) != 0 && op == 0);
    int got_fd = -1;
    if(is_pool || is_recv){
      if(read_body_fd(cfd, body, body_n, &got_fd) < 0) break;
      if(got_fd < 0){ printf("W5 FAIL msg fd missing\n"); fflush(stdout); return 1; }
    } else if(body_n > 0){
      if(read_exact(cfd, body, body_n) < 0) break;
    }
    surf_t* s = surf_by_wl((int)id);
    if(id == 1 && op == 1){                        /* get_registry */
      reg_id = (int)get32(body, 0);
      unsigned char out[1024]; int o = 0;
      for(int g = 0; g < 5; g++){
        int h = o;
        put32(out, &o, (unsigned int)reg_id); put16(out, &o, 0); put16(out, &o, 0);
        put32(out, &o, (unsigned int)(g + 1)); putstr(out, &o, k_iface[g]); put32(out, &o, 1);
        int s2 = o - h; out[h + 6] = s2 & 0xff; out[h + 7] = (s2 >> 8) & 0xff;
      }
      if(sendall(cfd, out, o) < 0) break;
    } else if(id == 1 && op == 0){                 /* sync: barrier, reply done */
      unsigned int cb = get32(body, 0);
      unsigned char out[12]; int o = 0;
      put32(out, &o, cb); put16(out, &o, 0); put16(out, &o, 12); put32(out, &o, 1);
      if(sendall(cfd, out, o) < 0) break;
    } else if(id == reg_id && reg_id && op == 0){  /* registry.bind */
      unsigned int sl = get32(body, 4);
      char iface[128]; unsigned int cn = sl < 127 ? sl : 127;
      memcpy(iface, body + 8, cn); iface[cn] = 0;
      unsigned int nid = get32(body, 8 + ((sl + 3) & ~3) + 4);
      if(!strcmp(iface, "wl_compositor")) comp_id = (int)nid;
      else if(!strcmp(iface, "wl_shm")) shm_id = (int)nid;
      else if(!strcmp(iface, "xdg_wm_base")) base_id = (int)nid;
      else if(!strcmp(iface, "wl_seat")) seat_id = (int)nid;
      else if(!strcmp(iface, "wl_data_device_manager")) ddm_id = (int)nid;
    } else if(id == comp_id && comp_id && op == 0){ /* create_surface */
      if(nsurfs < 2){
        surf_t* ns = &surfs[nsurfs];
        memset(ns, 0, sizeof *ns);
        ns->wl = (int)get32(body, 0); ns->slot = nsurfs; ns->pend_buf = 0;
        nsurfs++;
      }
    } else if(id == base_id && base_id && op == 2){ /* get_xdg_surface: new_id, wl_surface */
      int xid = (int)get32(body, 0); int wid = (int)get32(body, 4);
      surf_t* t = surf_by_wl(wid); if(t) t->xdg = xid;
    } else if(id == ddm_id && ddm_id && op == 0){  /* manager.create_data_source */
      if(nsrcs < 2){
        src_t* ns = &srcs[nsrcs++];
        memset(ns, 0, sizeof *ns); ns->id = (int)get32(body, 0);
        printf("W5 SOURCE CREATED id=%d\n", ns->id); fflush(stdout);
      }
    } else if(id == ddm_id && ddm_id && op == 1){  /* manager.get_data_device: new_id, seat */
      device_id = (int)get32(body, 0);
    } else if(src_by_id((int)id) && op == 0){      /* data_source.offer(mime) */
      src_t* src = src_by_id((int)id);
      unsigned int sl = get32(body, 0);
      if(src->nmimes < 4){
        unsigned int cn = sl < 63 ? sl : 63;
        memcpy(src->mimes[src->nmimes], body + 4, cn); src->mimes[src->nmimes][cn] = 0;
        printf("W5 SOURCE OFFER src=%d mime=%s\n", src->id, src->mimes[src->nmimes]); fflush(stdout);
        src->nmimes++;
      }
    } else if(id == device_id && device_id && op == 0){ /* data_device.set_selection(source, serial) */
      unsigned int sid = get32(body, 0);
      if(sid == 0){
        unsigned char a[8]; int o = 0;
        put32(a, &o, 0);
        send_ev(cfd, (unsigned int)device_id, 1, a, o);   /* selection(null) */
        printf("W5 SELECTION CLEARED-SENT\n"); fflush(stdout);
      } else {
        src_t* src = src_by_id((int)sid);
        if(src) send_selection(cfd, src);
      }
    } else if(offer_by_id((int)id) && op == 0){    /* data_offer.receive(mime, fd) */
      offer_t* of = offer_by_id((int)id);
      src_t* src = of ? src_by_id(of->src) : 0;
      unsigned int sl = get32(body, 0);
      char mime[64]; unsigned int cn = sl < 63 ? sl : 63;
      memcpy(mime, body + 4, cn); mime[cn] = 0;
      int known = 0;
      if(src) for(int i = 0; i < src->nmimes; i++) if(!strcmp(src->mimes[i], mime)) known = 1;
      if(known && got_fd >= 0){
        unsigned char mb[128]; int mo = 0;
        putstr(mb, &mo, mime);
        unsigned char ev[256]; int eo = 0;
        put32(ev, &eo, (unsigned int)src->id); put16(ev, &eo, 0); put16(ev, &eo, 0);
        memcpy(ev + eo, mb, mo); eo += mo;
        ev[6] = eo & 0xff; ev[7] = (eo >> 8) & 0xff;
        if(send_msg_fd(cfd, ev, eo, got_fd) < 0) break;
        printf("W5 SEND src=%d mime=%s\n", src->id, mime); fflush(stdout);
      } else {
        printf("W5 SEND SKIPPED mime=%s\n", mime); fflush(stdout);
      }
      if(got_fd >= 0) close(got_fd);
    } else if(op == 1 && body_n >= 4 && (surf_by_xdg((int)id) != 0)){ /* xdg_surface.get_toplevel - must not swallow surface.attach (also opcode 1) */
      surf_by_xdg((int)id)->top = (int)get32(body, 0);
    } else if(op == 2 && body_n >= 4){              /* xdg_toplevel.set_title */
      for(int i = 0; i < nsurfs; i++) if(surfs[i].top == (int)id){
        unsigned int sl = get32(body, 0);
        unsigned int cn = sl < 63 ? sl : 63;
        memcpy(surfs[i].title, body + 4, cn); surfs[i].title[cn] = 0;
        printf("W5 TITLE top=%d title=%s\n", surfs[i].top, surfs[i].title); fflush(stdout);
      }
    } else if(op == 4){                             /* xdg_surface.ack_configure */
      for(int i = 0; i < nsurfs; i++) if(surfs[i].xdg == (int)id){
        surfs[i].acked = 1;
        printf("W5 ACK xdg=%d serial=%u\n", surfs[i].xdg, get32(body, 0)); fflush(stdout);
      }
    } else if(is_pool){                             /* shm.create_pool */
      if(npools < 4){
        pool_t* p = &pools[npools++];
        p->id = (int)get32(body, 0); p->size = (int)get32(body, 4);
        p->map = mmap(0, p->size, PROT_READ, MAP_SHARED, got_fd, 0);
        if(p->map == MAP_FAILED){ printf("W5 FAIL pool mmap errno=%d\n", errno); fflush(stdout); return 1; }
      }
    } else if(pool_by_id((int)id) && op == 0){      /* pool.create_buffer */
      if(nbufs < 4){
        buf_t* bf = &bufs[nbufs++];
        bf->id = (int)get32(body, 0); bf->pool = (int)id;
        bf->off = (int)get32(body, 4); bf->w = (int)get32(body, 8);
        bf->h = (int)get32(body, 12); bf->stride = (int)get32(body, 16);
      }
    } else if(s && op == 1){                        /* surface.attach */
      s->pend_buf = (int)get32(body, 0);
    } else if(s && op == 6){                        /* surface.commit */
      if(s->pend_buf == 0){
        if(s->xdg && !s->configured){ if(send_configure(cfd, s) < 0) return 1; }
      } else {
        if(s->xdg && !s->acked){ printf("W5 FAIL commit before ack surf=%d\n", s->wl); fflush(stdout); return 1; }
        buf_t* bf = buf_by_id(s->pend_buf);
        pool_t* p = bf ? pool_by_id(bf->pool) : 0;
        if(!bf || !p){ printf("W5 FAIL commit unknown buffer\n"); fflush(stdout); return 1; }
        if(!canvas_map){
          canvas_fd = (int)syscall(SYS_memfd_create, "w3canvas", 0);
          if(canvas_fd < 0 || ftruncate(canvas_fd, CSZ) < 0){ printf("W5 FAIL canvas errno=%d\n", errno); fflush(stdout); return 1; }
          canvas_map = mmap(0, CSZ, PROT_READ | PROT_WRITE, MAP_SHARED, canvas_fd, 0);
          if(canvas_map == MAP_FAILED) return 1;
        }
        unsigned char* src = p->map + bf->off;
        int dx = s->slot * SW;
        for(int y = 0; y < bf->h && y < CH; y++)
          memcpy((unsigned char*)canvas_map + y * CSTRIDE + dx * 4, src + y * bf->stride, (bf->w < SW ? bf->w : SW) * 4);
        int rc = 0;
        if(!presented){ rc = comp_present(&surfs[0]); presented = 1; }
        else {
          long rr = ioctl(canvas_fd, IOC_REFRESH, 0);
          if(rr != 0){ printf("W5 FAIL refresh rc=%ld errno=%d\n", rr, errno); fflush(stdout); return 1; }
          printf("W5 REFRESHED\n"); fflush(stdout);
        }
        if(rc < 0) return 1;
        unsigned char rel[8]; int o = 0;
        put32(rel, &o, (unsigned int)s->pend_buf); put16(rel, &o, 0); put16(rel, &o, 8);
        if(sendall(cfd, rel, o) < 0) break;
      }
    }
    /* destroys + everything else: accepted and skipped by size */
  }
  printf("W5 SERVER DONE\n"); fflush(stdout);
  return 0;
}

/* ---------------- client ---------------- */
typedef struct { int fd; int done; unsigned int cfg_serial_seen[32];
                 int cur_offer; int sel_offer; int sel_seen;
                 char offer_mimes[8][64]; int noffer_mimes;
                 int send_count; } evs_t;
/* the source side of the client: payload served per (source, mime) */
static const char* payload_for(int src, const char* mime, int* n){
  const char* r = 0;
  if(src == 25 && !strcmp(mime, "text/plain")) r = "Hello from AlexOS clipboard";
  else if(src == 25 && !strcmp(mime, "text/html")) r = "<b>Hello</b>";
  else if(src == 26 && !strcmp(mime, "text/plain")) r = "Second selection";
  if(r) *n = (int)strlen(r);
  return r;
}
/* read one event; returns 1 if an event was consumed, 0 on EOF/error.
   data_source.send is the only client-bound message carrying an fd:
   its body is read with recvmsg and the payload is written into the
   passed memfd synchronously, before any later sync barrier ends. */
static int pump_one(evs_t* e){
  unsigned char hdr[8];
  if(read_exact(e->fd, hdr, 8) < 0) return 0;
  unsigned int id = get32(hdr, 0), op = hdr[4] | (hdr[5] << 8), sz = hdr[6] | (hdr[7] << 8);
  if(sz < 8 || sz > 4096) return 0;
  unsigned char body[4096];
  int want_fd = ((id == 25 || id == 26) && op == 0);   /* data_source.send */
  int got_fd = -1;
  if(sz > 8){
    if(want_fd){ if(read_body_fd(e->fd, body, (int)sz - 8, &got_fd) < 0) return 0; }
    else if(read_exact(e->fd, body, (int)sz - 8) < 0) return 0;
  }
  if(want_fd){
    unsigned int sl = get32(body, 0);
    char mime[64]; unsigned int cn = sl < 63 ? sl : 63;
    memcpy(mime, body + 4, cn); mime[cn] = 0;
    int n = 0; const char* p = payload_for((int)id, mime, &n);
    if(p && got_fd >= 0){ if(pwrite(got_fd, p, (size_t)n, 0) != n) return 0; e->send_count++; }
    if(got_fd >= 0) close(got_fd);
    printf("W5 SOURCE SEND src=%u mime=%s n=%d\n", id, mime, p ? n : -1); fflush(stdout);
    return 1;
  }
  if(id == 24){   /* wl_data_device */
    if(op == 0){ e->cur_offer = (int)get32(body, 0); e->noffer_mimes = 0;
      printf("W5 DATA_OFFER id=%d\n", e->cur_offer); fflush(stdout); }
    else if(op == 1){ e->sel_offer = (int)get32(body, 0); e->sel_seen = 1;
      printf("W5 SELECTION offer=%d\n", e->sel_offer); fflush(stdout); }
    return 1;
  }
  if((id == 40 || id == 41) && op == 0){   /* wl_data_offer.offer(mime) */
    unsigned int sl = get32(body, 0);
    if(e->noffer_mimes < 8){
      unsigned int cn = sl < 63 ? sl : 63;
      memcpy(e->offer_mimes[e->noffer_mimes], body + 4, cn); e->offer_mimes[e->noffer_mimes][cn] = 0;
      printf("W5 OFFER MIME %s\n", e->offer_mimes[e->noffer_mimes]); fflush(stdout);
      e->noffer_mimes++;
    }
    return 1;
  }
  if(id == 17 && op == 0){ e->done = 1; return 1; }   /* sync callback.done */
  if(op == 0 && sz >= 12 && (id == 8 || id == 11)){ /* xdg_surface.configure */
    e->cfg_serial_seen[id] = get32(body, 0);
    printf("W5 CONFIGURE xdg=%u serial=%u\n", id, get32(body, 0)); fflush(stdout);
  }
  return 1;
}
static void fill(unsigned int* px, unsigned int left, unsigned int right){
  for(int y = 0; y < SH; y++)
    for(int x = 0; x < SW; x++)
      px[y * SW + x] = x < SW / 2 ? left : right;
}
static int build_surface(int fd, evs_t* e, int surf, int xdg, int top, const char* title,
                         int pool, int buf, unsigned int left, unsigned int right){
  unsigned char b[256]; int o;
  o = 0; put32(b, &o, (unsigned int)surf);
  if(send_msg(fd, 4, 0, b, o) < 0) return -1;                       /* create_surface */
  o = 0; put32(b, &o, (unsigned int)xdg); put32(b, &o, (unsigned int)surf);
  if(send_msg(fd, 6, 2, b, o) < 0) return -1;                       /* get_xdg_surface */
  o = 0; put32(b, &o, (unsigned int)top);
  if(send_msg(fd, (unsigned int)xdg, 1, b, o) < 0) return -1;       /* get_toplevel */
  o = 0; putstr(b, &o, title);
  if(send_msg(fd, (unsigned int)top, 2, b, o) < 0) return -1;       /* set_title */
  if(send_msg(fd, (unsigned int)surf, 6, 0, 0) < 0) return -1;      /* initial commit */
  while(e->cfg_serial_seen[xdg] == 0) if(!pump_one(e)) return -1;   /* wait configure */
  o = 0; put32(b, &o, e->cfg_serial_seen[xdg]);
  if(send_msg(fd, (unsigned int)xdg, 4, b, o) < 0) return -1;       /* ack_configure */
  int mfd = (int)syscall(SYS_memfd_create, "w3frame", 0);
  if(mfd < 0 || ftruncate(mfd, SSZ) < 0) return -1;
  unsigned int* px = mmap(0, SSZ, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
  if(px == MAP_FAILED) return -1;
  fill(px, left, right);
  o = 0; put32(b, &o, (unsigned int)pool); put32(b, &o, SSZ);
  unsigned char msg[64]; int mo = 0;
  put32(msg, &mo, 5); put16(msg, &mo, 0); put16(msg, &mo, (unsigned int)(8 + o));
  memcpy(msg + mo, b, o); mo += o;
  if(send_msg_fd(fd, msg, mo, mfd) < 0) return -1;                  /* create_pool */
  o = 0; put32(b, &o, (unsigned int)buf); put32(b, &o, 0); put32(b, &o, SW); put32(b, &o, SH); put32(b, &o, SSTRIDE); put32(b, &o, 1);
  if(send_msg(fd, (unsigned int)pool, 0, b, o) < 0) return -1;      /* create_buffer */
  o = 0; put32(b, &o, (unsigned int)buf); put32(b, &o, 0); put32(b, &o, 0);
  if(send_msg(fd, (unsigned int)surf, 1, b, o) < 0) return -1;      /* attach */
  o = 0; put32(b, &o, 0); put32(b, &o, 0); put32(b, &o, SW); put32(b, &o, SH);
  if(send_msg(fd, (unsigned int)surf, 2, b, o) < 0) return -1;      /* damage */
  if(send_msg(fd, (unsigned int)surf, 6, 0, 0) < 0) return -1;      /* commit */
  printf("W5 COMMITTED surf=%d\n", surf); fflush(stdout);
  return 0;
}
static int do_sync(int fd, evs_t* e){
  unsigned char b[8]; int o = 0; put32(b, &o, 17);
  e->done = 0;
  if(send_msg(fd, 1, 0, b, o) < 0) return -1;
  while(!e->done) if(!pump_one(e)) return -1;
  return 0;
}
static int wait_selection(int fd, evs_t* e, int want){
  int guard = 0;
  while(!(e->sel_seen && e->sel_offer == want)){
    if(!pump_one(e)) return -1;
    if(++guard > 1000) return -1;
  }
  e->sel_seen = 0;
  return 0;
}
static int paste(int fd, evs_t* e, int offer, const char* mime, const char* expect, const char* tag){
  int mfd = (int)syscall(SYS_memfd_create, "w5paste", 0);
  if(mfd < 0 || ftruncate(mfd, 4096) < 0) return -1;
  unsigned char mb[256]; int mo = 0;
  putstr(mb, &mo, mime);
  unsigned char msg[512]; int o = 0;
  put32(msg, &o, (unsigned int)offer); put16(msg, &o, 0); put16(msg, &o, (unsigned int)(8 + mo));
  memcpy(msg + o, mb, mo); o += mo;
  if(send_msg_fd(fd, msg, o, mfd) < 0) return -1;                  /* data_offer.receive */
  if(do_sync(fd, e) < 0) return -1;
  char buf[4096];
  ssize_t r = pread(mfd, buf, sizeof buf, 0);
  close(mfd);
  if(expect == 0){
    if(r > 0 && buf[0] == 0){ printf("W5 PASTE_%s EMPTY\n", tag); fflush(stdout); return 0; }
    printf("W5 FAIL paste %s: expected empty, got %zd bytes\n", tag, r); fflush(stdout); return -1;
  }
  int n = (int)strlen(expect);
  if(r >= n && memcmp(buf, expect, (size_t)n) == 0 && buf[n] == 0){
    printf("W5 PASTE_%s OK\n", tag); fflush(stdout); return 0;
  }
  printf("W5 FAIL paste %s: got %zd bytes\n", tag, r); fflush(stdout); return -1;
}
static int clip_phase(int fd, evs_t* e){
  unsigned char b[256]; int o;
  /* hold the presented window up briefly: the harness takes its
     post-REFRESH screendump right after the REFRESHED line, and the
     clipboard phase below would otherwise finish and exit (closing
     the window) before the capture lands */
  sleep(3);
  /* selection 1: source 25 offers text/plain + text/html */
  o = 0; put32(b, &o, 25);
  if(send_msg(fd, 23, 0, b, o) < 0) return -1;                     /* create_data_source */
  o = 0; putstr(b, &o, "text/plain");
  if(send_msg(fd, 25, 0, b, o) < 0) return -1;                     /* source.offer */
  o = 0; putstr(b, &o, "text/html");
  if(send_msg(fd, 25, 0, b, o) < 0) return -1;
  o = 0; put32(b, &o, 25); put32(b, &o, 1);
  if(send_msg(fd, 24, 0, b, o) < 0) return -1;                     /* set_selection */
  if(wait_selection(fd, e, 40) < 0) return -1;
  if(e->noffer_mimes != 2){ printf("W5 FAIL sel1 mimes=%d\n", e->noffer_mimes); fflush(stdout); return -1; }
  printf("W5 SEL1 OK\n"); fflush(stdout);
  if(paste(fd, e, 40, "text/plain", "Hello from AlexOS clipboard", "PLAIN") < 0) return -1;
  if(paste(fd, e, 40, "text/html", "<b>Hello</b>", "HTML") < 0) return -1;
  if(paste(fd, e, 40, "image/png", 0, "BADMIME") < 0) return -1;
  /* clear the selection */
  o = 0; put32(b, &o, 0); put32(b, &o, 2);
  if(send_msg(fd, 24, 0, b, o) < 0) return -1;
  if(wait_selection(fd, e, 0) < 0) return -1;
  printf("W5 CLEARED OK\n"); fflush(stdout);
  /* reselection: source 26, text/plain only, new payload */
  o = 0; put32(b, &o, 26);
  if(send_msg(fd, 23, 0, b, o) < 0) return -1;
  o = 0; putstr(b, &o, "text/plain");
  if(send_msg(fd, 26, 0, b, o) < 0) return -1;
  o = 0; put32(b, &o, 26); put32(b, &o, 3);
  if(send_msg(fd, 24, 0, b, o) < 0) return -1;
  if(wait_selection(fd, e, 41) < 0) return -1;
  if(e->noffer_mimes != 1){ printf("W5 FAIL resel mimes=%d\n", e->noffer_mimes); fflush(stdout); return -1; }
  printf("W5 RESEL OK\n"); fflush(stdout);
  if(paste(fd, e, 41, "text/plain", "Second selection", "RESEL") < 0) return -1;
  return 0;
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
  if(fd < 0){ printf("W5 FAIL connect errno=%d\n", errno); fflush(stdout); return 1; }
  unsigned char a[8]; int o = 0; put32(a, &o, 2);
  if(send_msg(fd, 1, 1, a, 4) < 0) return 1;
  o = 0; put32(a, &o, 3);
  if(send_msg(fd, 1, 0, a, 4) < 0) return 1;
  int have = 0;
  unsigned char hdr[8];
  while(have != 31){
    if(read_exact(fd, hdr, 8) < 0){ printf("W5 FAIL registry EOF\n"); fflush(stdout); return 1; }
    unsigned int id = get32(hdr, 0), op = hdr[4] | (hdr[5] << 8), sz = hdr[6] | (hdr[7] << 8);
    if(sz < 8 || sz > 4096) return 1;
    unsigned char body[4096];
    if(sz > 8 && read_exact(fd, body, (int)sz - 8) < 0) return 1;
    if(id == 2 && op == 0){
      unsigned int sl = get32(body, 4);
      char iface[128]; unsigned int cn = sl < 127 ? sl : 127;
      memcpy(iface, body + 8, cn); iface[cn] = 0;
      if(!strcmp(iface, "wl_compositor")) have |= 1;
      else if(!strcmp(iface, "wl_shm")) have |= 2;
      else if(!strcmp(iface, "xdg_wm_base")) have |= 4;
      else if(!strcmp(iface, "wl_seat")) have |= 8;
      else if(!strcmp(iface, "wl_data_device_manager")) have |= 16;
    }
  }
  printf("W5 REGISTRY OK\n"); fflush(stdout);
  unsigned char b[256];
  o = 0; put32(b, &o, 1); putstr(b, &o, "wl_compositor"); put32(b, &o, 1); put32(b, &o, 4);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 2); putstr(b, &o, "wl_shm"); put32(b, &o, 1); put32(b, &o, 5);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 4); putstr(b, &o, "xdg_wm_base"); put32(b, &o, 1); put32(b, &o, 6);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 3); putstr(b, &o, "wl_seat"); put32(b, &o, 1); put32(b, &o, 20);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 5); putstr(b, &o, "wl_data_device_manager"); put32(b, &o, 1); put32(b, &o, 23);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 24); put32(b, &o, 20);
  if(send_msg(fd, 23, 1, b, o) < 0) return 1;                        /* get_data_device(seat) */
  evs_t e; memset(&e, 0, sizeof e); e.fd = fd;
  if(build_surface(fd, &e, 7, 8, 9, "W5A", 13, 14, RED, GREEN) < 0){ printf("W5 FAIL surface A\n"); fflush(stdout); return 1; }
  if(build_surface(fd, &e, 10, 11, 12, "W5B", 15, 16, BLUE, YELLOW) < 0){ printf("W5 FAIL surface B\n"); fflush(stdout); return 1; }
  if(clip_phase(fd, &e) < 0){ printf("W5 FAIL clipboard phase\n"); fflush(stdout); return 1; }
  /* teardown: toplevel, xdg_surface, surface, buffer, pool (both) */
  send_msg(fd, 9, 0, 0, 0); send_msg(fd, 12, 0, 0, 0);
  send_msg(fd, 8, 0, 0, 0); send_msg(fd, 11, 0, 0, 0);
  send_msg(fd, 7, 0, 0, 0); send_msg(fd, 10, 0, 0, 0);
  printf("W5 DONE OK\n"); fflush(stdout);
  close(fd);
  return 0;
}

int main(void){
  pid_t ch = fork();
  if(ch == 0){ _exit(compositor()); }
  return client();
}
