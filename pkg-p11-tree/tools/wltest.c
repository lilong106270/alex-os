/* wltest - P6b step 6a: a REAL libwayland client against the
 * Alex OS compositor (/wlcomp). Uses libwayland-client and the
 * generated xdg-shell bindings exactly as a toolkit would:
 * registry -> wl_compositor/wl_shm/wl_seat/xdg_wm_base/
 * wl_data_device_manager, one xdg toplevel filled red/green from
 * a memfd shm pool, seat pointer+keyboard listeners, and a
 * data-device round trip (set_selection, then receive into a
 * memfd whose payload this same process serves as the source).
 * Prints WLTEST ... markers for the harness. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"

#define SW 200
#define SH 120
#define SSZ (SW * 4 * SH)

static struct wl_compositor* comp;
static struct wl_shm* shm;
static struct wl_seat* seat;
static struct xdg_wm_base* wm_base;
static struct wl_data_device_manager* ddm;
static struct wl_surface* surf;
static struct xdg_surface* xsurf;
static struct xdg_toplevel* top;
static struct wl_data_device* device;
static struct wl_data_source* source;
static struct wl_data_offer* cur_offer;
static const struct wl_seat_listener seat_listener;      /* defined below */
static const struct xdg_wm_base_listener wm_listener;    /* defined below */
static int configured, ptr_enter, ptr_motion, ptr_button, key_seen30;
static char offered_mime[64];
static const char PAYLOAD[] = "wltest payload";

static void reg_global(void* d, struct wl_registry* r, uint32_t name,
                       const char* iface, uint32_t ver){
  (void)d; (void)ver;
  if(!strcmp(iface, "wl_compositor")) comp = wl_registry_bind(r, name, &wl_compositor_interface, 1);
  else if(!strcmp(iface, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
  else if(!strcmp(iface, "wl_seat")){
    seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
    wl_seat_add_listener(seat, &seat_listener, 0);
  }
  else if(!strcmp(iface, "xdg_wm_base")){
    wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    xdg_wm_base_add_listener(wm_base, &wm_listener, 0);
  }
  else if(!strcmp(iface, "wl_data_device_manager")) ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, 1);
}
static void reg_remove(void* d, struct wl_registry* r, uint32_t name){ (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static void xsurf_configure(void* d, struct xdg_surface* xs, uint32_t serial){
  (void)d; (void)xs;
  xdg_surface_ack_configure(xs, serial);
  configured = 1;
  printf("WLTEST CONFIGURE serial=%u\n", serial); fflush(stdout);
}
static const struct xdg_surface_listener xsurf_listener = { xsurf_configure };

static void wm_ping(void* d, struct xdg_wm_base* wm, uint32_t serial){
  (void)d; xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void ptr_enter_cb(void* d, struct wl_pointer* p, uint32_t serial,
                         struct wl_surface* s, wl_fixed_t x, wl_fixed_t y){
  (void)d; (void)p; (void)serial; (void)s;
  ptr_enter = 1;
  printf("WLTEST PTR ENTER x=%d y=%d\n", wl_fixed_to_int(x), wl_fixed_to_int(y)); fflush(stdout);
}
static void ptr_leave_cb(void* d, struct wl_pointer* p, uint32_t serial, struct wl_surface* s){
  (void)d; (void)p; (void)serial; (void)s;
  printf("WLTEST PTR LEAVE\n"); fflush(stdout);
}
static void ptr_motion_cb(void* d, struct wl_pointer* p, uint32_t time, wl_fixed_t x, wl_fixed_t y){
  (void)d; (void)p; (void)time;
  ptr_motion = 1;
  printf("WLTEST PTR MOTION x=%d y=%d\n", wl_fixed_to_int(x), wl_fixed_to_int(y)); fflush(stdout);
}
static void ptr_button_cb(void* d, struct wl_pointer* p, uint32_t serial, uint32_t time,
                          uint32_t button, uint32_t state){
  (void)d; (void)p; (void)serial; (void)time;
  if(state == WL_POINTER_BUTTON_STATE_PRESSED) ptr_button = 1;
  printf("WLTEST PTR BUTTON b=%u state=%u\n", button, state); fflush(stdout);
}
static void ptr_axis_cb(void* d, struct wl_pointer* p, uint32_t time, uint32_t axis, wl_fixed_t v){
  (void)d; (void)p; (void)time; (void)axis; (void)v;
}
static const struct wl_pointer_listener ptr_listener = {
  ptr_enter_cb, ptr_leave_cb, ptr_motion_cb, ptr_button_cb, ptr_axis_cb };

static void kb_keymap_cb(void* d, struct wl_keyboard* k, uint32_t fmt, int fd, uint32_t size){
  (void)d; (void)k; (void)fmt; (void)size;
  if(fd >= 0) close(fd);
  printf("WLTEST KEYMAP fmt=%u\n", fmt); fflush(stdout);
}
static void kb_enter_cb(void* d, struct wl_keyboard* k, uint32_t serial,
                        struct wl_surface* s, struct wl_array* keys){
  (void)d; (void)k; (void)serial; (void)s; (void)keys;
  printf("WLTEST KEY ENTER\n"); fflush(stdout);
}
static void kb_leave_cb(void* d, struct wl_keyboard* k, uint32_t serial, struct wl_surface* s){
  (void)d; (void)k; (void)serial; (void)s;
  printf("WLTEST KEY LEAVE\n"); fflush(stdout);
}
static void kb_key_cb(void* d, struct wl_keyboard* k, uint32_t serial, uint32_t time,
                      uint32_t key, uint32_t state){
  (void)d; (void)k; (void)serial; (void)time;
  if(key == 30 && state == WL_KEYBOARD_KEY_STATE_PRESSED) key_seen30 = 1;
  printf("WLTEST KEY code=%u state=%u\n", key, state); fflush(stdout);
}
static void kb_modifiers_cb(void* d, struct wl_keyboard* k, uint32_t serial, uint32_t dep,
                            uint32_t lat, uint32_t lock, uint32_t group){
  (void)d; (void)k; (void)serial; (void)dep; (void)lat; (void)lock; (void)group;
}
static void kb_repeat_cb(void* d, struct wl_keyboard* k, int32_t rate, int32_t delay){
  (void)d; (void)k; (void)rate; (void)delay;
}
static const struct wl_keyboard_listener kb_listener = {
  kb_keymap_cb, kb_enter_cb, kb_leave_cb, kb_key_cb, kb_modifiers_cb, kb_repeat_cb };

static void seat_caps_cb(void* d, struct wl_seat* s, uint32_t caps){
  (void)d;
  printf("WLTEST SEAT CAPS %u\n", caps); fflush(stdout);
  if(caps & WL_SEAT_CAPABILITY_POINTER){
    struct wl_pointer* p = wl_seat_get_pointer(s);
    wl_pointer_add_listener(p, &ptr_listener, 0);
  }
  if(caps & WL_SEAT_CAPABILITY_KEYBOARD){
    struct wl_keyboard* k = wl_seat_get_keyboard(s);
    wl_keyboard_add_listener(k, &kb_listener, 0);
  }
}
static const struct wl_seat_listener seat_listener = { seat_caps_cb, 0 };

static void src_send_cb(void* d, struct wl_data_source* s, const char* mime, int32_t fd){
  (void)d; (void)s;
  printf("WLTEST SOURCE SEND mime=%s\n", mime); fflush(stdout);
  if(fd >= 0){
    if(!strcmp(mime, "text/plain")){
      ssize_t w = write(fd, PAYLOAD, sizeof(PAYLOAD) - 1);
      (void)w;
    }
    close(fd);
  }
}
static const struct wl_data_source_listener src_listener = {
  0, src_send_cb, 0, 0, 0, 0 };

static void dev_offer_cb(void* d, struct wl_data_device* dev, struct wl_data_offer* offer){
  (void)d; (void)dev;
  cur_offer = offer;
  printf("WLTEST DATA_OFFER\n"); fflush(stdout);
}
static void offer_mime_cb(void* d, struct wl_data_offer* o, const char* mime){
  (void)d; (void)o;
  strncpy(offered_mime, mime, sizeof(offered_mime) - 1);
  printf("WLTEST OFFER MIME %s\n", mime); fflush(stdout);
}
static void dev_selection_cb(void* d, struct wl_data_device* dev, struct wl_data_offer* offer){
  (void)d; (void)dev;
  printf("WLTEST SELECTION offer=%p\n", (void*)offer); fflush(stdout);
}
static void dev_enter_cb(void* d, struct wl_data_device* dev, uint32_t serial,
                         struct wl_surface* sf, wl_fixed_t x, wl_fixed_t y,
                         struct wl_data_offer* o){
  (void)d; (void)dev; (void)serial; (void)sf; (void)x; (void)y; (void)o;
}
static void dev_leave_cb(void* d, struct wl_data_device* dev){ (void)d; (void)dev; }
static void dev_motion_cb(void* d, struct wl_data_device* dev, uint32_t time,
                          wl_fixed_t x, wl_fixed_t y){
  (void)d; (void)dev; (void)time; (void)x; (void)y;
}
static void dev_drop_cb(void* d, struct wl_data_device* dev){ (void)d; (void)dev; }
static const struct wl_data_offer_listener offer_listener = { offer_mime_cb };
static const struct wl_data_device_listener dev_listener = {
  dev_offer_cb, dev_enter_cb, dev_leave_cb, dev_motion_cb, dev_drop_cb, dev_selection_cb };

int main(void){
  setenv("XDG_RUNTIME_DIR", "/", 1);
  setenv("WAYLAND_DISPLAY", "wayland-0", 1);
  struct wl_display* disp = wl_display_connect(0);
  if(!disp){ printf("WLTEST FAIL connect\n"); fflush(stdout); return 1; }
  struct wl_registry* reg = wl_display_get_registry(disp);
  wl_registry_add_listener(reg, &reg_listener, 0);
  wl_display_roundtrip(disp);
  if(!comp || !shm || !seat || !wm_base || !ddm){
    printf("WLTEST FAIL globals comp=%p shm=%p seat=%p wm=%p ddm=%p\n",
           (void*)comp, (void*)shm, (void*)seat, (void*)wm_base, (void*)ddm);
    fflush(stdout); return 1;
  }
  printf("WLTEST BOUND\n"); fflush(stdout);
  device = wl_data_device_manager_get_data_device(ddm, seat);
  wl_data_device_add_listener(device, &dev_listener, 0);

  surf = wl_compositor_create_surface(comp);
  xsurf = xdg_wm_base_get_xdg_surface(wm_base, surf);
  xdg_surface_add_listener(xsurf, &xsurf_listener, 0);
  top = xdg_surface_get_toplevel(xsurf);
  xdg_toplevel_set_title(top, "WLTEST");
  wl_surface_commit(surf);
  while(!configured) if(wl_display_dispatch(disp) < 0) return 1;

  int mfd = (int)syscall(SYS_memfd_create, "wlframe", 0);
  if(mfd < 0 || ftruncate(mfd, SSZ) < 0){ printf("WLTEST FAIL memfd\n"); fflush(stdout); return 1; }
  uint32_t* px = mmap(0, SSZ, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
  if(px == MAP_FAILED) return 1;
  for(int y = 0; y < SH; y++)
    for(int x = 0; x < SW; x++)
      px[y * SW + x] = x < SW / 2 ? 0xFFFF0000u : 0xFF00FF00u;
  struct wl_shm_pool* pool = wl_shm_create_pool(shm, mfd, SSZ);
  struct wl_buffer* buf = wl_shm_pool_create_buffer(pool, 0, SW, SH, SW * 4, WL_SHM_FORMAT_XRGB8888);
  wl_surface_attach(surf, buf, 0, 0);
  wl_surface_damage(surf, 0, 0, SW, SH);
  wl_surface_commit(surf);
  wl_display_roundtrip(disp);
  printf("WLTEST COMMITTED\n"); fflush(stdout);

  /* seat phase: the harness moves the mouse and types; each
     roundtrip lets the compositor run one seat round */
  int rounds = 0;
  while(!(ptr_enter && ptr_motion && ptr_button && key_seen30)){
    wl_display_roundtrip(disp);
    if(++rounds > 240){ printf("WLTEST FAIL seat timeout\n"); fflush(stdout); return 1; }
    sleep(1);
  }
  printf("WLTEST SEAT OK\n"); fflush(stdout);

  /* clipboard phase: we are both source and paste target */
  source = wl_data_device_manager_create_data_source(ddm);
  wl_data_source_add_listener(source, &src_listener, 0);
  wl_data_source_offer(source, "text/plain");
  wl_data_device_set_selection(device, source, 1);
  int guard = 0;
  while(!cur_offer && guard++ < 50) wl_display_roundtrip(disp);
  if(!cur_offer){ printf("WLTEST FAIL no offer\n"); fflush(stdout); return 1; }
  wl_display_roundtrip(disp);   /* let the mime offer event land */
  int pfd = (int)syscall(SYS_memfd_create, "wlpaste", 0);
  if(pfd < 0 || ftruncate(pfd, 4096) < 0) return 1;
  wl_data_offer_receive(cur_offer, "text/plain", pfd);
  wl_display_roundtrip(disp);
  wl_display_roundtrip(disp);
  char buf2[4096];
  ssize_t r = pread(pfd, buf2, sizeof buf2, 0);
  if(r >= (ssize_t)(sizeof(PAYLOAD) - 1) && !memcmp(buf2, PAYLOAD, sizeof(PAYLOAD) - 1)){
    printf("WLTEST PASTE OK\n"); fflush(stdout);
  } else {
    printf("WLTEST FAIL paste r=%zd\n", r); fflush(stdout); return 1;
  }
  printf("WLTEST DONE OK\n"); fflush(stdout);
  wl_display_disconnect(disp);
  return 0;
}
