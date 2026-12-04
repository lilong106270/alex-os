/* wlcomp - standalone compositor for P6b step 6 (toolkit finale).
 * The wtest5 compositor (xdg-shell + wl_shm PRESENT/REFRESH +
 * data-device) merged with the wtest4 seat feed (SEAT_POLL on
 * client sync), serving ONE real client (libwayland / GTK / Qt)
 * over /wayland-0. Prints keep the W5 prefix for harness reuse. */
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
#include <poll.h>
#include <fcntl.h>

#define SW 200
#define SH 120
#define SSTRIDE (SW * 4)
#define SSZ (SSTRIDE * SH)
#define CW 400
#define CH 120
#define CSTRIDE (CW * 4)
#define CSZ (1024 * 768 * 4)   /* canvas memfd: up to the PRESENT limit */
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
static const char* k_iface[6] = {"wl_compositor", "wl_shm", "wl_seat", "xdg_wm_base", "wl_data_device_manager", "wl_output"};
typedef struct { int id; unsigned char* map; int size; } pool_t;
typedef struct { int id; int pool; int off, w, h, stride; } buf_t;
typedef struct { int wl, xdg, top; char title[64]; int configured, acked, slot;
                 int pend_buf; } surf_t;
static pool_t pools[16]; static int npools;
static buf_t bufs[16]; static int nbufs;
static surf_t surfs[4]; static int nsurfs;
static surf_t* pres_surf; static int pres_w, pres_h;   /* the one presented surface */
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
  arg.w = pres_w; arg.h = pres_h; arg.stride = pres_w * 4; arg.fmt = 1; arg.x = 100; arg.y = 100;
  strncpy(arg.title, s0->title[0] ? s0->title : "W5", 27);
  long win = ioctl(canvas_fd, IOC_PRESENT, &arg);
  if(win < 0){ printf("W5 FAIL present errno=%d\n", errno); fflush(stdout); return -1; }
  printf("W5 PRESENTED win=%ld surf_wl=%d\n", win, s0->wl); fflush(stdout);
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
static int ddm_id = 0, device_id = 0;
/* wl_data_offer is minted by the compositor in the client's id
 * space, and libwayland only accepts server-created ids from
 * 0xff000000 up (WL_SERVER_ID_START); the hand-rolled step-5
 * client took 40, a real client silently drops those events. */
static unsigned int next_offer = 0xff000000u;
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
  int oid = (int)next_offer++;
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
  send_ev(cfd, (unsigned int)device_id, 5, a, o);              /* selection(offer) - event 5 */
  printf("W5 SELECTION SENT offer=%d src=%d\n", oid, src->id); fflush(stdout);
}

/* --- seat state (compositor) --- */
static int ptr_focus = -1, last_px = -1, last_py = -1, last_buttons = 0;
static unsigned int w4_serial = 0, w4_time = 0;
static unsigned int los2evdev(unsigned int c){
  static const unsigned char t[] = {
    30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44,
    2,3,4,5,6,7,8,9,10,11, 28,1,14,15,57,12,13, 26,27,43,39,40,41,51,52,53,58,
    59,60,61,62,63,64,65,66,67,68,87,88, 106,105,108,103,111,102,107,104,109,110 };
  if(c >= 1 && c <= 75) return t[c-1];
  return 0;
}
static int seat_pointer_id = 0, seat_keyboard_id = 0;
static void send_ptr_enter(int cfd, int slot, unsigned int px, unsigned int py){
  unsigned char a[16]; int o = 0;
  int rx = (int)px - WIN_X, ry = (int)py - (WIN_Y + TITLE_H);
  put32(a, &o, ++w4_serial); put32(a, &o, (unsigned int)surfs[slot].wl);
  put32(a, &o, (unsigned int)(rx << 8)); put32(a, &o, (unsigned int)(ry << 8));
  printf("W5 ENTER surf_wl=%d sx=%d sy=%d\n", surfs[slot].wl, rx, ry); fflush(stdout);
  send_ev(cfd, (unsigned int)seat_pointer_id, 0, a, o);
}
static void send_ptr_leave(int cfd, int slot){
  unsigned char a[8]; int o = 0;
  put32(a, &o, ++w4_serial); put32(a, &o, (unsigned int)surfs[slot].wl);
  send_ev(cfd, (unsigned int)seat_pointer_id, 1, a, o);
}
static void send_ptr_motion(int cfd, int slot, unsigned int px, unsigned int py){
  unsigned char a[12]; int o = 0;
  int rx = (int)px - WIN_X, ry = (int)py - (WIN_Y + TITLE_H);
  put32(a, &o, w4_time); put32(a, &o, (unsigned int)(rx << 8)); put32(a, &o, (unsigned int)(ry << 8));
  send_ev(cfd, (unsigned int)seat_pointer_id, 2, a, o);   /* wl_pointer.motion is event 2
      (wtest4 used 3/4 for motion/button against its own client; the real
      protocol numbers are motion=2, button=3 - libwayland wedges on 3) */
}
static void send_ptr_button(int cfd, unsigned int state){
  unsigned char a[16]; int o = 0;
  put32(a, &o, ++w4_serial); put32(a, &o, w4_time); put32(a, &o, 0x110); put32(a, &o, state);
  send_ev(cfd, (unsigned int)seat_pointer_id, 3, a, o);   /* wl_pointer.button is event 3 */
}
static void send_key_enter(int cfd, int slot){
  unsigned char a[12]; int o = 0;
  put32(a, &o, ++w4_serial); put32(a, &o, (unsigned int)surfs[slot].wl); put32(a, &o, 0);
  send_ev(cfd, (unsigned int)seat_keyboard_id, 1, a, o);
}
static void send_key_leave(int cfd, int slot){
  unsigned char a[8]; int o = 0;
  put32(a, &o, ++w4_serial); put32(a, &o, (unsigned int)surfs[slot].wl);
  send_ev(cfd, (unsigned int)seat_keyboard_id, 2, a, o);
}
static void send_key(int cfd, unsigned int ev){
  unsigned char a[16]; int o = 0;
  put32(a, &o, ++w4_serial); put32(a, &o, w4_time); put32(a, &o, ev); put32(a, &o, 1);
  send_ev(cfd, (unsigned int)seat_keyboard_id, 3, a, o);
}
static int seat_round(int cfd){
  struct { unsigned int px, py, buttons, nkeys;
           struct { unsigned short code; unsigned char mods, pressed; } keys[16]; } sp;
  long r = ioctl(canvas_fd, IOC_SEAT_POLL, &sp);
  if(r < 0){ printf("W4 FAIL seatpoll errno=%d\n", errno); fflush(stdout); return -1; }
  w4_time++;
  printf("W5 PUMP t=%u px=%u py=%u btn=%u nk=%u\n", w4_time, sp.px, sp.py, sp.buttons, sp.nkeys), fflush(stdout);
  int focus = -1;
  if(pres_surf && (int)sp.px >= WIN_X && (int)sp.px < WIN_X + pres_w &&
     (int)sp.py >= WIN_Y + TITLE_H && (int)sp.py < WIN_Y + TITLE_H + pres_h)
    focus = (int)(pres_surf - surfs);
  if(focus != ptr_focus){
    if(ptr_focus >= 0){ send_ptr_leave(cfd, ptr_focus); send_key_leave(cfd, ptr_focus); }
    if(focus >= 0){ send_ptr_enter(cfd, focus, sp.px, sp.py); send_key_enter(cfd, focus); }
    ptr_focus = focus;
  } else if(focus >= 0 && ((int)sp.px != last_px || (int)sp.py != last_py)){
    send_ptr_motion(cfd, focus, sp.px, sp.py);
  }
  if(ptr_focus >= 0 && ((sp.buttons & 1) != (last_buttons & 1)))
    send_ptr_button(cfd, (sp.buttons & 1) ? 1 : 0);
  for(unsigned int i = 0; i < sp.nkeys && i < 16; i++){
    unsigned int ev = los2evdev(sp.keys[i].code);
    if(ev && ptr_focus >= 0) send_key(cfd, ev);
  }
  if((int)sp.px != last_px || (int)sp.py != last_py || (int)sp.buttons != last_buttons || focus != ptr_focus)
    printf("W5 SEATR px=%u py=%u btn=%u focus=%d\n", sp.px, sp.py, sp.buttons, focus), fflush(stdout);
  last_px = (int)sp.px; last_py = (int)sp.py; last_buttons = (int)sp.buttons;
  return 0;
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
    /* Real clients (GTK) idle without sending syncs; sample the seat
     * on a timer once presented, not only on wl_display.sync. */
    if(presented && seat_pointer_id && seat_keyboard_id){
      struct pollfd pfd; pfd.fd = cfd; pfd.events = POLLIN; pfd.revents = 0;
      int pr = poll(&pfd, 1, 100);
      if(pr == 0){ if(seat_round(cfd) < 0) return 1; continue; }
      if(pr < 0 && errno != EINTR) break;
      if(pr < 0) continue;
    }
    if(read_exact(cfd, hdr, 8) < 0) break;
    unsigned int id = get32(hdr, 0);
    unsigned int op = hdr[4] | (hdr[5] << 8);
    unsigned int sz = hdr[6] | (hdr[7] << 8);
    if(sz < 8 || sz > 4096) break;
    int body_n = (int)sz - 8;
    unsigned char body[4096];
    int is_pool = (id == shm_id && shm_id && op == 0);
    int is_recv = (offer_by_id((int)id) != 0 && op == 1);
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
      for(int g = 0; g < 6; g++){
        int h = o;
        put32(out, &o, (unsigned int)reg_id); put16(out, &o, 0); put16(out, &o, 0);
        put32(out, &o, (unsigned int)(g + 1)); putstr(out, &o, k_iface[g]); put32(out, &o, g == 5 ? 2 : 1);
        int s2 = o - h; out[h + 6] = s2 & 0xff; out[h + 7] = (s2 >> 8) & 0xff;
      }
      if(sendall(cfd, out, o) < 0) break;
    } else if(id == 1 && op == 0){                 /* sync: seat round, then done */
      unsigned int cb = get32(body, 0);
      if(presented && seat_pointer_id && seat_keyboard_id){ if(seat_round(cfd) < 0) return 1; }
      unsigned char out[12]; int o = 0;
      put32(out, &o, cb); put16(out, &o, 0); put16(out, &o, 12); put32(out, &o, 1);
      if(sendall(cfd, out, o) < 0) break;
      o = 0;
      put32(out, &o, 1); put16(out, &o, 1); put16(out, &o, 12); put32(out, &o, cb);
      if(sendall(cfd, out, o) < 0) break;   /* wl_display.delete_id(cb) */
    } else if(id == reg_id && reg_id && op == 0){  /* registry.bind */
      unsigned int sl = get32(body, 4);
      char iface[128]; unsigned int cn = sl < 127 ? sl : 127;
      memcpy(iface, body + 8, cn); iface[cn] = 0;
      unsigned int nid = get32(body, 8 + ((sl + 3) & ~3) + 4);
      if(!strcmp(iface, "wl_compositor")) comp_id = (int)nid;
      else if(!strcmp(iface, "wl_shm")){
        shm_id = (int)nid;
        for(int fi = 0; fi < 2; fi++){   /* wl_shm.format: ARGB8888, XRGB8888 */
          unsigned char fe[16]; int fo = 0;
          put32(fe, &fo, (unsigned int)shm_id); put16(fe, &fo, 0); put16(fe, &fo, 12);
          put32(fe, &fo, fi == 0 ? 0 : 1);
          if(sendall(cfd, fe, fo) < 0) break;
        }
      }
      else if(!strcmp(iface, "xdg_wm_base")) base_id = (int)nid;
      else if(!strcmp(iface, "wl_seat")){
        seat_id = (int)nid;
        unsigned char cap[16]; int co = 0;   /* wl_seat.capabilities: pointer | keyboard */
        put32(cap, &co, (unsigned int)seat_id); put16(cap, &co, 0); put16(cap, &co, 12);
        put32(cap, &co, 3);
        if(sendall(cfd, cap, co) < 0) break;
      }
      else if(!strcmp(iface, "wl_data_device_manager")) ddm_id = (int)nid;
      else if(!strcmp(iface, "wl_output")){
        unsigned char e[160]; int eo;
        eo = 0;   /* geometry: x, y, phys w/h, subpixel, make, model, transform */
        put32(e, &eo, (unsigned int)nid); put16(e, &eo, 0); put16(e, &eo, 0);
        put32(e, &eo, 0); put32(e, &eo, 0); put32(e, &eo, 340); put32(e, &eo, 190);
        put32(e, &eo, 0); putstr(e, &eo, "AlexOS"); putstr(e, &eo, "AlexOS Display"); put32(e, &eo, 0);
        e[6] = eo & 0xff; e[7] = (eo >> 8) & 0xff;
        if(sendall(cfd, e, eo) < 0) break;
        eo = 0;   /* mode: flags current|preferred, 1280x800 @ 60Hz */
        put32(e, &eo, (unsigned int)nid); put16(e, &eo, 1); put16(e, &eo, 24);
        put32(e, &eo, 3); put32(e, &eo, 1280); put32(e, &eo, 800); put32(e, &eo, 60000);
        if(sendall(cfd, e, eo) < 0) break;
        eo = 0;   /* scale 1 (event 3) */
        put32(e, &eo, (unsigned int)nid); put16(e, &eo, 3); put16(e, &eo, 12);
        put32(e, &eo, 1);
        if(sendall(cfd, e, eo) < 0) break;
        eo = 0;   /* done (event 2) */
        put32(e, &eo, (unsigned int)nid); put16(e, &eo, 2); put16(e, &eo, 8);
        if(sendall(cfd, e, eo) < 0) break;
      }
    } else if(id == comp_id && comp_id && op == 0){ /* create_surface */
      if(nsurfs < 4){
        surf_t* ns = &surfs[nsurfs];
        memset(ns, 0, sizeof *ns);
        ns->wl = (int)get32(body, 0); ns->slot = nsurfs; ns->pend_buf = 0;
        printf("W5 SURF wl=%d slot=%d\n", ns->wl, ns->slot); fflush(stdout);
        nsurfs++;
      }
    } else if(id == base_id && base_id && op == 2){ /* get_xdg_surface: new_id, wl_surface */
      int xid = (int)get32(body, 0); int wid = (int)get32(body, 4);
      surf_t* t = surf_by_wl(wid); if(t) t->xdg = xid;
      printf("W5 XDGS xdg=%d wl=%d\n", xid, wid); fflush(stdout);
    } else if(id == seat_id && seat_id && op == 0){ /* seat.get_pointer */
      seat_pointer_id = (int)get32(body, 0);
      printf("W5 SEAT ptr=%d\n", seat_pointer_id); fflush(stdout);
    } else if(id == seat_id && seat_id && op == 1){ /* seat.get_keyboard */
      seat_keyboard_id = (int)get32(body, 0);
      printf("W5 SEAT kbd=%d\n", seat_keyboard_id); fflush(stdout);
      /* o114: Qt REJECTS format-0 keymaps ("unknown keymap format: 0")
         and then drops every key event (no keysym without a keymap);
         GTK tolerated no-keymap, which is why 6b passed. Send a real
         xkb_v1 keymap (format 1) from /wlkeymap (pc105+us, compiled
         on the host with libxkbcommon); fall back to format 0 if the
         file is absent. */
      int kmfd = (int)syscall(SYS_memfd_create, "wlkeymap", 0);
      int kfmt = 0; unsigned int ksize = 0;
      int kfd = open("/wlkeymap", O_RDONLY);
      if(kfd >= 0 && kmfd >= 0){
        static char kbuf[131072]; int kn = 0, r;
        while(kn < (int)sizeof kbuf && (r = read(kfd, kbuf + kn, sizeof kbuf - kn)) > 0) kn += r;
        close(kfd);
        if(kn > 0 && write(kmfd, kbuf, kn) == kn){ kfmt = 1; ksize = (unsigned int)kn; }
      }
      unsigned char km[16]; int o = 0;
      put32(km, &o, (unsigned int)seat_keyboard_id); put16(km, &o, 0); put16(km, &o, 16);
      put32(km, &o, (unsigned int)kfmt); put32(km, &o, ksize);
      if(kmfd < 0 || send_msg_fd(cfd, km, o, kmfd) < 0) break;
      if(kmfd >= 0) close(kmfd);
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
    } else if(id == device_id && device_id && op == 1){ /* data_device.set_selection - request 1 (start_drag is 0; wtest5's pair used 0 on both sides) */
      unsigned int sid = get32(body, 0);
      if(sid == 0){
        unsigned char a[8]; int o = 0;
        put32(a, &o, 0);
        send_ev(cfd, (unsigned int)device_id, 5, a, o);   /* selection(null) - event 5 */
        printf("W5 SELECTION CLEARED-SENT\n"); fflush(stdout);
      } else {
        src_t* src = src_by_id((int)sid);
        if(src) send_selection(cfd, src);
      }
    } else if(offer_by_id((int)id) && op == 1){    /* data_offer.receive(mime, fd) - request 1 (accept is 0) */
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
        put32(ev, &eo, (unsigned int)src->id); put16(ev, &eo, 1); put16(ev, &eo, 0);  /* wl_data_source.send = event 1 (target is 0) */
        memcpy(ev + eo, mb, mo); eo += mo;
        ev[6] = eo & 0xff; ev[7] = (eo >> 8) & 0xff;
        if(send_msg_fd(cfd, ev, eo, got_fd) < 0) break;
        printf("W5 SEND src=%d mime=%s\n", src->id, mime); fflush(stdout);
      } else {
        printf("W5 SEND SKIPPED mime=%s\n", mime); fflush(stdout);
      }
      if(got_fd >= 0) close(got_fd);
    } else if(op == 1 && body_n >= 4 && (surf_by_xdg((int)id) != 0)){ /* xdg_surface.get_toplevel - must not swallow surface.attach (also opcode 1) */
      surf_t* ts = surf_by_xdg((int)id);
      ts->top = (int)get32(body, 0);
      /* o114: xdg-shell REQUIRES the compositor to send an initial
         configure on toplevel creation. wlcomp used to gate configure
         on an empty commit, which GTK happens to send on realize -
         but Qt's shm window waits for configure before its first
         commit, so both sides waited forever and the window never
         appeared (6c first runs: TITLE present, PRESENT never). */
      if(!ts->configured){ if(send_configure(cfd, ts) < 0) return 1; }
    } else if(op == 2 && body_n >= 4){              /* xdg_toplevel.set_title */
      for(int i = 0; i < nsurfs; i++) if(surfs[i].top == (int)id){
        unsigned int sl = get32(body, 0);
        unsigned int cn = sl < 63 ? sl : 63;
        memcpy(surfs[i].title, body + 4, cn); surfs[i].title[cn] = 0;
        printf("W5 TITLE top=%d wl=%d title=%s\n", surfs[i].top, surfs[i].wl, surfs[i].title); fflush(stdout);
      }
    } else if(op == 4){                             /* xdg_surface.ack_configure */
      for(int i = 0; i < nsurfs; i++) if(surfs[i].xdg == (int)id){
        surfs[i].acked = 1;
        printf("W5 ACK xdg=%d serial=%u\n", surfs[i].xdg, get32(body, 0)); fflush(stdout);
      }
    } else if(is_pool){                             /* shm.create_pool */
      if(npools < 16){
        pool_t* p = &pools[npools++];
        p->id = (int)get32(body, 0); p->size = (int)get32(body, 4);
        p->map = mmap(0, p->size, PROT_READ, MAP_SHARED, got_fd, 0);
        if(p->map == MAP_FAILED){ printf("W5 FAIL pool mmap errno=%d\n", errno); fflush(stdout); return 1; }
      }
    } else if(pool_by_id((int)id) && op == 0){      /* pool.create_buffer */
      if(nbufs < 16){
        buf_t* bf = &bufs[nbufs++];
        bf->id = (int)get32(body, 0); bf->pool = (int)id;
        bf->off = (int)get32(body, 4); bf->w = (int)get32(body, 8);
        bf->h = (int)get32(body, 12); bf->stride = (int)get32(body, 16);
      }
    } else if(s && op == 3){                        /* surface.frame: done at once */
      unsigned int cb = get32(body, 0);
      unsigned char fb[12]; int o = 0;
      put32(fb, &o, cb); put16(fb, &o, 0); put16(fb, &o, 12); put32(fb, &o, w4_time * 10);
      if(sendall(cfd, fb, o) < 0) break;
      o = 0;
      put32(fb, &o, 1); put16(fb, &o, 1); put16(fb, &o, 12); put32(fb, &o, cb);
      if(sendall(cfd, fb, o) < 0) break;   /* delete_id(cb) */
    } else if(s && op == 1){                        /* surface.attach */
      s->pend_buf = (int)get32(body, 0);
    } else if(s && op == 6){                        /* surface.commit */
      if(s->pend_buf == 0){
        if(s->xdg && !s->configured){ if(send_configure(cfd, s) < 0) return 1; }
      } else {
        if(s->xdg && !s->acked){ printf("W5 FAIL commit before ack surf=%d\n", s->wl); fflush(stdout); return 1; }
        buf_t* bf = buf_by_id(s->pend_buf);
        pool_t* p = bf ? pool_by_id(bf->pool) : 0;
        if(!bf || !p){ /* unregistered buffer (table leak on resize etc.):
                          release it and carry on, do not kill the session */
          printf("W5 WARN commit unknown buffer id=%d\n", s->pend_buf); fflush(stdout);
          unsigned char rb[8]; int ro = 0;
          put32(rb, &ro, (unsigned int)s->pend_buf); put16(rb, &ro, 0); put16(rb, &ro, 8);
          if(sendall(cfd, rb, ro) < 0) break;
          s->pend_buf = 0;
        } else {
        if(!canvas_map){
          canvas_fd = (int)syscall(SYS_memfd_create, "w3canvas", 0);
          if(canvas_fd < 0 || ftruncate(canvas_fd, CSZ) < 0){ printf("W5 FAIL canvas errno=%d\n", errno); fflush(stdout); return 1; }
          canvas_map = mmap(0, CSZ, PROT_READ | PROT_WRITE, MAP_SHARED, canvas_fd, 0);
          if(canvas_map == MAP_FAILED) return 1;
        }
        unsigned char* srcp = p->map + bf->off;
        int rc = 0;
        if(!presented){
          pres_surf = s; pres_w = bf->w; pres_h = bf->h;
          for(int y = 0; y < bf->h; y++)
            memcpy((unsigned char*)canvas_map + y * bf->w * 4, srcp + y * bf->stride, bf->w * 4);
          rc = comp_present(s); presented = 1;
        } else if(s == pres_surf){
          for(int y = 0; y < bf->h && y < pres_h; y++)
            memcpy((unsigned char*)canvas_map + y * pres_w * 4, srcp + y * bf->stride, (bf->w < pres_w ? bf->w : pres_w) * 4);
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
    }
    /* destroys + everything else: accepted and skipped by size */
  }
  printf("W5 SERVER DONE\n"); fflush(stdout);
  return 0;
}


int main(void){ return compositor(); }
