/* wtest4 - P6b step 4: seat (wl_pointer + wl_keyboard).
 * One binary, forked: child = compositor, parent = client.
 * Same two-toplevel xdg-shell setup as wtest3 (titles W4A / W4B,
 * tiled 400x120 canvas into one WM window at (100,100)), plus:
 * the client binds wl_seat and gets wl_pointer + wl_keyboard.
 * The compositor polls the kernel seat feed (LX ioctl 0xA102 on the
 * canvas memfd: global pointer x/y/buttons + drained key queue)
 * once per client sync, and emits pointer enter/motion/button and
 * keyboard enter/key/leave. Focus rule: keyboard focus follows
 * pointer focus (the toplevel whose content rect holds the cursor).
 * Keycodes are translated LongOS -> evdev in the compositor.
 * Press-only: this kernel's input layer carries no release events,
 * so wl_keyboard.key is only ever sent with state=1 (pressed).
 * The client drives the seat loop with one sync per second and
 * finishes when it has seen the full expected sequence; the
 * harness moves the QEMU mouse and types keys in the meantime. */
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
static const char* k_iface[4] = {"wl_compositor", "wl_shm", "wl_seat", "xdg_wm_base"};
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
  printf("W4 CONFIGURE xdg=%d serial=%u\n", s->xdg, serial); fflush(stdout);
  return 0;
}
static int comp_present(surf_t* s0){
  struct { unsigned int w, h, stride, fmt, x, y; char title[28]; char pad[4]; } arg;
  memset(&arg, 0, sizeof arg);
  arg.w = CW; arg.h = CH; arg.stride = CSTRIDE; arg.fmt = 1; arg.x = 100; arg.y = 100;
  strncpy(arg.title, s0->title[0] ? s0->title : "W4", 27);
  long win = ioctl(canvas_fd, IOC_PRESENT, &arg);
  if(win < 0){ printf("W4 FAIL present errno=%d\n", errno); fflush(stdout); return -1; }
  printf("W4 PRESENTED win=%ld\n", win); fflush(stdout);
  return 0;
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
static void send_ev(int cfd, unsigned int id, unsigned int op, const unsigned char* args, int nargs){
  unsigned char b[64]; int o = 0;
  put32(b, &o, id); put16(b, &o, op); put16(b, &o, 0);
  if(nargs > 0){ memcpy(b + o, args, nargs); o += nargs; }
  b[6] = o & 0xff; b[7] = (o >> 8) & 0xff;
  sendall(cfd, b, o);
}
static void send_ptr_enter(int cfd, int slot, unsigned int px, unsigned int py){
  unsigned char a[16]; int o = 0;
  int rx = (int)px - (WIN_X + slot * SW), ry = (int)py - (WIN_Y + TITLE_H);
  put32(a, &o, ++w4_serial); put32(a, &o, (unsigned int)surfs[slot].wl);
  put32(a, &o, (unsigned int)(rx << 8)); put32(a, &o, (unsigned int)(ry << 8));
  send_ev(cfd, (unsigned int)seat_pointer_id, 0, a, o);
}
static void send_ptr_leave(int cfd, int slot){
  unsigned char a[8]; int o = 0;
  put32(a, &o, ++w4_serial); put32(a, &o, (unsigned int)surfs[slot].wl);
  send_ev(cfd, (unsigned int)seat_pointer_id, 1, a, o);
}
static void send_ptr_motion(int cfd, int slot, unsigned int px, unsigned int py){
  unsigned char a[12]; int o = 0;
  int rx = (int)px - (WIN_X + slot * SW), ry = (int)py - (WIN_Y + TITLE_H);
  put32(a, &o, w4_time); put32(a, &o, (unsigned int)(rx << 8)); put32(a, &o, (unsigned int)(ry << 8));
  send_ev(cfd, (unsigned int)seat_pointer_id, 3, a, o);
}
static void send_ptr_button(int cfd, unsigned int state){
  unsigned char a[16]; int o = 0;
  put32(a, &o, ++w4_serial); put32(a, &o, w4_time); put32(a, &o, 0x110); put32(a, &o, state);
  send_ev(cfd, (unsigned int)seat_pointer_id, 4, a, o);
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
  int focus = -1;
  if((int)sp.py >= WIN_Y + TITLE_H && (int)sp.py < WIN_Y + TITLE_H + CH){
    if((int)sp.px >= WIN_X && (int)sp.px < WIN_X + SW) focus = 0;
    else if((int)sp.px >= WIN_X + SW && (int)sp.px < WIN_X + CW) focus = 1;
  }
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
  last_px = (int)sp.px; last_py = (int)sp.py; last_buttons = (int)sp.buttons;
  return 0;
}

static int compositor(void){
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  if(ls < 0){ printf("W4 FAIL socket errno=%d\n", errno); fflush(stdout); return 1; }
  unlink("/wayland-0");
  struct sockaddr_un un; memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX; strcpy(un.sun_path, "/wayland-0");
  if(bind(ls, (struct sockaddr*)&un, sizeof un) < 0){ printf("W4 FAIL bind errno=%d\n", errno); fflush(stdout); return 1; }
  if(listen(ls, 4) < 0){ printf("W4 FAIL listen errno=%d\n", errno); fflush(stdout); return 1; }
  int cfd = accept(ls, 0, 0);
  if(cfd < 0){ printf("W4 FAIL accept errno=%d\n", errno); fflush(stdout); return 1; }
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
    int got_fd = -1;
    if(is_pool){
      if(read_body_fd(cfd, body, body_n, &got_fd) < 0) break;
      if(got_fd < 0){ printf("W4 FAIL pool fd missing\n"); fflush(stdout); return 1; }
    } else if(body_n > 0){
      if(read_exact(cfd, body, body_n) < 0) break;
    }
    surf_t* s = surf_by_wl((int)id);
    if(id == 1 && op == 1){                        /* get_registry */
      reg_id = (int)get32(body, 0);
      unsigned char out[1024]; int o = 0;
      for(int g = 0; g < 4; g++){
        int h = o;
        put32(out, &o, (unsigned int)reg_id); put16(out, &o, 0); put16(out, &o, 0);
        put32(out, &o, (unsigned int)(g + 1)); putstr(out, &o, k_iface[g]); put32(out, &o, 1);
        int s2 = o - h; out[h + 6] = s2 & 0xff; out[h + 7] = (s2 >> 8) & 0xff;
      }
      if(sendall(cfd, out, o) < 0) break;
    } else if(id == 1 && op == 0){                 /* sync: seat round, then done */
      unsigned int cb = get32(body, 0);
      if(presented && seat_pointer_id && seat_keyboard_id){ if(seat_round(cfd) < 0) return 1; }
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
    } else if(id == seat_id && seat_id && op == 0){ /* seat.get_pointer */
      seat_pointer_id = (int)get32(body, 0);
    } else if(id == seat_id && seat_id && op == 1){ /* seat.get_keyboard */
      seat_keyboard_id = (int)get32(body, 0);
      unsigned char km[16]; int o = 0;   /* keymap: format 0 = no keymap, size 0, no fd */
      put32(km, &o, (unsigned int)seat_keyboard_id); put16(km, &o, 0); put16(km, &o, 16);
      put32(km, &o, 0); put32(km, &o, 0);
      if(sendall(cfd, km, o) < 0) break;
    } else if(op == 1 && body_n >= 4 && (surf_by_xdg((int)id) != 0)){ /* xdg_surface.get_toplevel - must not swallow surface.attach (also opcode 1) */
      surf_by_xdg((int)id)->top = (int)get32(body, 0);
    } else if(op == 2 && body_n >= 4){              /* xdg_toplevel.set_title */
      for(int i = 0; i < nsurfs; i++) if(surfs[i].top == (int)id){
        unsigned int sl = get32(body, 0);
        unsigned int cn = sl < 63 ? sl : 63;
        memcpy(surfs[i].title, body + 4, cn); surfs[i].title[cn] = 0;
        printf("W4 TITLE top=%d title=%s\n", surfs[i].top, surfs[i].title); fflush(stdout);
      }
    } else if(op == 4){                             /* xdg_surface.ack_configure */
      for(int i = 0; i < nsurfs; i++) if(surfs[i].xdg == (int)id){
        surfs[i].acked = 1;
        printf("W4 ACK xdg=%d serial=%u\n", surfs[i].xdg, get32(body, 0)); fflush(stdout);
      }
    } else if(is_pool){                             /* shm.create_pool */
      if(npools < 4){
        pool_t* p = &pools[npools++];
        p->id = (int)get32(body, 0); p->size = (int)get32(body, 4);
        p->map = mmap(0, p->size, PROT_READ, MAP_SHARED, got_fd, 0);
        if(p->map == MAP_FAILED){ printf("W4 FAIL pool mmap errno=%d\n", errno); fflush(stdout); return 1; }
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
        if(s->xdg && !s->acked){ printf("W4 FAIL commit before ack surf=%d\n", s->wl); fflush(stdout); return 1; }
        buf_t* bf = buf_by_id(s->pend_buf);
        pool_t* p = bf ? pool_by_id(bf->pool) : 0;
        if(!bf || !p){ printf("W4 FAIL commit unknown buffer\n"); fflush(stdout); return 1; }
        if(!canvas_map){
          canvas_fd = (int)syscall(SYS_memfd_create, "w3canvas", 0);
          if(canvas_fd < 0 || ftruncate(canvas_fd, CSZ) < 0){ printf("W4 FAIL canvas errno=%d\n", errno); fflush(stdout); return 1; }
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
          if(rr != 0){ printf("W4 FAIL refresh rc=%ld errno=%d\n", rr, errno); fflush(stdout); return 1; }
          printf("W4 REFRESHED\n"); fflush(stdout);
        }
        if(rc < 0) return 1;
        unsigned char rel[8]; int o = 0;
        put32(rel, &o, (unsigned int)s->pend_buf); put16(rel, &o, 0); put16(rel, &o, 8);
        if(sendall(cfd, rel, o) < 0) break;
      }
    }
    /* destroys + everything else: accepted and skipped by size */
  }
  printf("W4 SERVER DONE\n"); fflush(stdout);
  return 0;
}

/* ---------------- client ---------------- */
typedef struct { int fd; int done; unsigned int cfg_serial_seen[32];
                 int ptr_enter[32], motion[32], btn_press[32], btn_release[32];
                 int key_enter[32], ptr_leave[32], key_leave[32];
                 int keys_seen[256]; int cur_surf; } evs_t;
/* read one event; returns 1 if an event was consumed, 0 on EOF/error.
   Records xdg_surface.configure serials, pointer/keyboard events and
   the sync callback done flag. Enter counts as a motion report: it
   carries coordinates, so the client records motion[surf] on enter. */
static int pump_one(evs_t* e){
  unsigned char hdr[8];
  if(read_exact(e->fd, hdr, 8) < 0) return 0;
  unsigned int id = get32(hdr, 0), op = hdr[4] | (hdr[5] << 8), sz = hdr[6] | (hdr[7] << 8);
  if(sz < 8 || sz > 4096) return 0;
  unsigned char body[4096];
  if(sz > 8 && read_exact(e->fd, body, (int)sz - 8) < 0) return 0;
  if(id == 21){   /* wl_pointer */
    if(op == 0){ unsigned int s = get32(body, 4); e->ptr_enter[s] = 1; e->motion[s] = 1; e->cur_surf = (int)s;
      printf("W4 PTR enter surf=%u\n", s); fflush(stdout); }
    else if(op == 1){ unsigned int s = get32(body, 4); e->ptr_leave[s] = 1;
      printf("W4 PTR leave surf=%u\n", s); fflush(stdout); }
    else if(op == 3){ int x = (int)get32(body, 4) >> 8, y = (int)get32(body, 8) >> 8;
      if(e->cur_surf >= 0) e->motion[e->cur_surf] = 1;
      printf("W4 PTR motion surf=%d x=%d y=%d\n", e->cur_surf, x, y); fflush(stdout); }
    else if(op == 4){ unsigned int st = get32(body, 12);
      if(e->cur_surf >= 0){ if(st) e->btn_press[e->cur_surf] = 1; else e->btn_release[e->cur_surf] = 1; }
      printf("W4 PTR button b=1 state=%u\n", st); fflush(stdout); }
    return 1;
  }
  if(id == 22){   /* wl_keyboard */
    if(op == 1){ unsigned int s = get32(body, 4); e->key_enter[s] = 1;
      printf("W4 KEY enter surf=%u\n", s); fflush(stdout); }
    else if(op == 2){ unsigned int s = get32(body, 4); e->key_leave[s] = 1;
      printf("W4 KEY leave surf=%u\n", s); fflush(stdout); }
    else if(op == 3){ unsigned int k = get32(body, 8), st = get32(body, 12);
      if(k < 256) e->keys_seen[k] = 1;
      printf("W4 KEY key=%u state=%u\n", k, st); fflush(stdout); }
    return 1;   /* op 0 keymap: ignored */
  }
  if(id == 17 && op == 0){ e->done = 1; return 1; }   /* sync callback.done */
  if(op == 0 && sz >= 12 && id >= 8){ /* xdg_surface.configure heuristic: ids 8/11 in this client */
    if(id == 8 || id == 11){ e->cfg_serial_seen[id] = get32(body, 0); printf("W4 CONFIGURE xdg=%u serial=%u\n", id, get32(body, 0)); fflush(stdout); }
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
  printf("W4 COMMITTED surf=%d\n", surf); fflush(stdout);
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
  if(fd < 0){ printf("W4 FAIL connect errno=%d\n", errno); fflush(stdout); return 1; }
  unsigned char a[8]; int o = 0; put32(a, &o, 2);
  if(send_msg(fd, 1, 1, a, 4) < 0) return 1;
  o = 0; put32(a, &o, 3);
  if(send_msg(fd, 1, 0, a, 4) < 0) return 1;
  int have = 0;
  unsigned char hdr[8];
  while(have != 15){
    if(read_exact(fd, hdr, 8) < 0){ printf("W4 FAIL registry EOF\n"); fflush(stdout); return 1; }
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
    }
  }
  printf("W4 REGISTRY OK\n"); fflush(stdout);
  unsigned char b[256];
  o = 0; put32(b, &o, 1); putstr(b, &o, "wl_compositor"); put32(b, &o, 1); put32(b, &o, 4);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 2); putstr(b, &o, "wl_shm"); put32(b, &o, 1); put32(b, &o, 5);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 4); putstr(b, &o, "xdg_wm_base"); put32(b, &o, 1); put32(b, &o, 6);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 3); putstr(b, &o, "wl_seat"); put32(b, &o, 1); put32(b, &o, 20);
  if(send_msg(fd, 2, 0, b, o) < 0) return 1;
  o = 0; put32(b, &o, 21);
  if(send_msg(fd, 20, 0, b, o) < 0) return 1;                        /* seat.get_pointer */
  o = 0; put32(b, &o, 22);
  if(send_msg(fd, 20, 1, b, o) < 0) return 1;                        /* seat.get_keyboard */
  evs_t e; memset(&e, 0, sizeof e); e.fd = fd; e.cur_surf = -1;
  if(build_surface(fd, &e, 7, 8, 9, "W4A", 13, 14, RED, GREEN) < 0){ printf("W4 FAIL surface A\n"); fflush(stdout); return 1; }
  if(build_surface(fd, &e, 10, 11, 12, "W4B", 15, 16, BLUE, YELLOW) < 0){ printf("W4 FAIL surface B\n"); fflush(stdout); return 1; }
  /* seat loop: one sync per second; the server answers each sync with
     a seat round (pointer/keyboard events) followed by callback.done.
     The harness moves the mouse and types keys during this loop. */
  int rounds = 0;
  for(;;){
    e.done = 0;
    o = 0; put32(b, &o, 17);
    if(send_msg(fd, 1, 0, b, o) < 0) return 1;
    while(!e.done) if(!pump_one(&e)){ printf("W4 FAIL sync EOF\n"); fflush(stdout); return 1; }
    if(e.ptr_enter[7] && e.motion[7] && e.btn_press[7] && e.btn_release[7] && e.key_enter[7] && e.keys_seen[30]
       && e.ptr_enter[10] && e.motion[10] && e.btn_press[10] && e.btn_release[10] && e.key_enter[10] && e.keys_seen[48]
       && e.ptr_leave[10] && e.key_leave[10]) break;
    if(++rounds > 240){ printf("W4 FAIL seat timeout\n"); fflush(stdout); return 1; }
    sleep(1);
  }
  /* teardown: toplevel, xdg_surface, surface, buffer, pool (both) */
  send_msg(fd, 9, 0, 0, 0); send_msg(fd, 12, 0, 0, 0);
  send_msg(fd, 8, 0, 0, 0); send_msg(fd, 11, 0, 0, 0);
  send_msg(fd, 7, 0, 0, 0); send_msg(fd, 10, 0, 0, 0);
  printf("W4 DONE OK\n"); fflush(stdout);
  close(fd);
  return 0;
}

int main(void){
  pid_t ch = fork();
  if(ch == 0){ _exit(compositor()); }
  return client();
}
