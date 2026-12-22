#include "input_dev.h"
#include "serial.h"
#include "sched.h"
#include "usb_input.h"
#include "usb_hid.h"
#include "mouse.h"
#include "desktop.h"
#include "ime_service.h"   /* D2: terminal IME gate */
#include "virtio_input.h"
#include "ehci.h"
#include "ohci.h" /* s120 */
#include "uhci.h"
/* Key event ring is 256 deep (was 64): at 64, a burst of typeahead
 * typed while the consumer was parked silently lost keys - the second
 * drop point of realhw-fix-a. Mouse ring stays 64 (relative motion
 * coalesces in practice and no loss report implicates it). */
#define KQ_N 256
static longos_input_event_t kq[KQ_N],mq[64];static u32 kh,kt,mh,mt;
static bool push(longos_input_event_t*q,u32*tail,longos_input_event_t*e,u32 head,u32 mask){u32 n=(*tail+1)&mask;if(n==head)return false;q[*tail]=*e;*tail=n;return true;}
/* VM consoles commonly attach BOTH a PS/2 and a USB keyboard, so one
   physical keystroke is delivered twice (once per path) within a tick.
   Drop an identical key event that lands within 1 tick (10 ms) of the
   accepted one - far below the fastest human double-letter. The baseline
   only advances on ACCEPTED events so a genuine fast repeat right after a
   dropped duplicate is not chained into suppression. */
static u32 dup_code,dup_mods; static u64 dup_tick; static bool dup_valid;
static bool kbd_is_dup(longos_keycode_t code,u8 mods){
 u64 now=sched_ticks_count();
 if(dup_valid&&dup_code==(u32)code&&dup_mods==mods&&(now-dup_tick)<=1)return true;
 dup_valid=true;dup_code=(u32)code;dup_mods=mods;dup_tick=now;return false;
}
void input_dev_init(void){kh=kt=mh=mt=0;}

/* D2: IME commit byte injection for the tty stream. When the terminal
   window owns the keyboard, composition keys are intercepted in
   kbd_emit and committed UTF-8 bytes land here; tty readers
   (lx_kbd_fill / native read) drain this queue before raw keys. */
#define IME_INJ_N 64
static u8 ime_inj[IME_INJ_N]; static u32 ime_inj_h, ime_inj_t;
static u32 ime_inj_magic;
static void ime_inj_ensure(void) {
    if (ime_inj_magic == 0x494D4535u) return;
    ime_inj_h = ime_inj_t = 0; ime_inj_magic = 0x494D4535u;
}
void input_dev_ime_inject_push(const char *b, int n) {
    ime_inj_ensure();
    for (int i = 0; i < n; i++) {
        u32 nx = (ime_inj_t + 1) & (IME_INJ_N - 1);
        if (nx == ime_inj_h) return;   /* full: drop, like the key queue */
        ime_inj[ime_inj_t] = (u8)b[i]; ime_inj_t = nx;
    }
}
int input_dev_ime_inject_pop(void) {
    ime_inj_ensure();
    if (ime_inj_h == ime_inj_t) return -1;
    int b = ime_inj[ime_inj_h];
    ime_inj_h = (ime_inj_h + 1) & (IME_INJ_N - 1);
    return b;
}
bool input_dev_ime_inject_pending(void) {
    ime_inj_ensure();
    return ime_inj_h != ime_inj_t;
}

static longos_keycode_t kc(u8 x){
 if(x>=4&&x<=29)return (longos_keycode_t)(KEY_A+x-4);
 if(x>=30&&x<=38)return (longos_keycode_t)(KEY_1+x-30);
 if(x==39)return KEY_0;if(x==40)return KEY_ENTER;if(x==41)return KEY_ESC;if(x==42)return KEY_BACKSPACE;
 if(x==43)return KEY_TAB;if(x==44)return KEY_SPACE;if(x==45)return KEY_MINUS;if(x==46)return KEY_EQUAL;
 if(x==47)return KEY_LBRACKET;if(x==48)return KEY_RBRACKET;if(x==49)return KEY_BACKSLASH;if(x==51)return KEY_SEMICOLON;
 if(x==52)return KEY_APOSTROPHE;if(x==53)return KEY_GRAVE;if(x==54)return KEY_COMMA;if(x==55)return KEY_DOT;
 if(x==56)return KEY_SLASH;if(x==57)return KEY_CAPSLOCK;if(x>=58&&x<=69)return (longos_keycode_t)(KEY_F1+x-58);
 if(x==74)return KEY_HOME;if(x==75)return KEY_PAGEUP;if(x==76)return KEY_DELETE;if(x==77)return KEY_END;
 if(x==78)return KEY_PAGEDOWN;if(x==79)return KEY_RIGHT;if(x==80)return KEY_LEFT;if(x==81)return KEY_DOWN;
 if(x==82)return KEY_UP;if(x==73)return KEY_INSERT;return KEY_NONE;
}
static bool kbd_emit(longos_keycode_t code, u8 mods, bool pressed);
static longos_keycode_t usb_prev[6]; static int usb_prev_n;   /* N4: HID report diff for releases */
static void drain(void){
 virtio_input_poll();   /* o138: virtio-input events join the USB drain */
 ehci_intr_poll();      /* o139: EHCI interrupt reports join the same drain */
 ohci_intr_poll();      /* s120: OHCI interrupt reports join the same drain */
 uhci_intr_poll();      /* o140: UHCI interrupt reports join the same drain */
 uhci_bulk_poll();      /* o141: FTDI bulk IN harvest, same drain */
 input_event_t e;
 while(input_pop(&e)){
  if(e.type==INPUT_KEY){
   longos_keycode_t cur[6]; int cn=0;
   for(u32 i=0;i<6;i++)if(e.keycodes[i]){ longos_keycode_t c=kc(e.keycodes[i]); if(c!=KEY_NONE) cur[cn++]=c; }
   /* N4: keycodes that vanished since the previous report are
      releases (HID reports carry no per-key pressed flag). */
   for(int i=0;i<usb_prev_n;i++){
    bool still=false; for(int j=0;j<cn;j++) if(cur[j]==usb_prev[i]){ still=true; break; }
    if(!still) kbd_emit(usb_prev[i],e.modifiers,false);
   }
   for(int j=0;j<cn;j++) usb_prev[j]=cur[j];
   usb_prev_n=cn;
   for(int j=0;j<cn;j++) kbd_emit(cur[j],e.modifiers,true);
  }else if(e.type==INPUT_MOUSE){
   longos_input_event_t o={0};o.type=INPUT_DEV_MOUSE;o.buttons=e.buttons;o.dx=e.dx;o.dy=e.dy;o.wheel=e.wheel;push(mq,&mt,&o,mh,63);
  }
 }
}
/* P6b step 4 seat queue: one ring per tid slot (tid < 64, same space as
   the thread table). Single producer per ring in practice (PS/2 IRQ or
   USB drain, mirroring the shared queue's lock-free discipline). */
#define SEAT_NTID 64
#define SEAT_N 32
static seat_key_t seatq[SEAT_NTID][SEAT_N];
static u8 seath[SEAT_NTID], seatt[SEAT_NTID], seatreg[SEAT_NTID];
void input_dev_seat_register(int tid){ if(tid < 0 || tid >= SEAT_NTID) return; seath[tid] = seatt[tid] = 0; seatreg[tid] = 1; }
static void seat_push(int tid, longos_keycode_t code, u8 mods){
 if(tid < 0 || tid >= SEAT_NTID || !seatreg[tid]) return;
 u32 n = (seatt[tid] + 1) & (SEAT_N - 1);
 if(n == seath[tid]) return;   /* full: drop, like the shared queue */
 seatq[tid][seatt[tid]].code = (u16)code; seatq[tid][seatt[tid]].mods = mods; seatq[tid][seatt[tid]].pressed = 1;
 seatt[tid] = (u8)n;
}
int input_dev_seat_drain(int tid, seat_key_t* out, int maxn){
 if(tid < 0 || tid >= SEAT_NTID || !seatreg[tid]) return 0;
 int n = 0;
 while(n < maxn && seath[tid] != seatt[tid]){ out[n] = seatq[tid][seath[tid]]; seath[tid] = (seath[tid] + 1) & (SEAT_N - 1); n++; }
 return n;
}
/* WM batch: single-owner keyboard focus. When the active window is
   a user window whose owner holds a seat registration, that process
   owns the keyboard: its keys go ONLY to its seat queue and never
   also land in the shared queue (the old fanout delivered every key
   twice - the seat app and a shell both executed the typed line).
   The owner is recomputed per event; transitions are logged so the
   focus routing is assertable from the serial log. */
static int seat_owner_now(void){
 int o = wm_active_user_owner();
 if(o < 0 || o >= SEAT_NTID || !seatreg[o]) return -1;
 return o;
}
static int last_seat_owner = -1;
static bool seat_route(longos_keycode_t code, u8 mods, bool pressed){
 int o = seat_owner_now();
 if(o != last_seat_owner){
  last_seat_owner = o;
  if(o >= 0){ serial_text("[FOCUS] owner=seat tid="); serial_hex32((u32)o); serial_text("\r\n"); }
  else serial_text("[FOCUS] owner=none\r\n");
 }
 if(o < 0) return false;
 if(pressed) seat_push(o, code, mods);
 return true;
}
/* N4: the single emit path for every key event. Presses pass the
   dual-device dedup; releases never do (a release is not a duplicate
   of its press, and shared-queue readers ignore releases anyway).
   The desktop is offered the event first: when the active window is
   an extended-events user window it takes the key (keyboard focus)
   and the event does NOT also land in the shared queue, so the
   kernel shell and tty readers are not fed the GUI app's keys. When
   the offer declines, routing is exactly the pre-N4 behavior. */
static bool kbd_emit(longos_keycode_t code, u8 mods, bool pressed){
 if(pressed&&kbd_is_dup(code,mods))return true;
 if(pressed&&wm_ime_term_active()){   /* D2: terminal composition gate */
  ime_svc_key_t ik;
  if(ime_svc_key(IME_CTX_TERM,(u8)code,mods,&ik)){
   if(ik.nutf8>0)input_dev_ime_inject_push(ik.utf8,ik.nutf8);
   return true;
  }
 }
 if(wm_gui_offer_key((u32)code,mods,pressed))return true;
 if(seat_route(code,mods,pressed))return true;
 longos_input_event_t o={0};o.type=INPUT_DEV_KEYBOARD;o.key.code=code;o.key.modifiers=mods;o.key.pressed=pressed;
 {bool ok=push(kq,&kt,&o,kh,KQ_N-1);
#ifdef LONGOS_DIAG_INPUT
  if(!ok){extern volatile u32 diag_key_drop;diag_key_drop++;}
#endif
  return ok;}
}
bool input_dev_push_key2(longos_keycode_t code,u8 modifiers,bool pressed){
 if(code==KEY_NONE)return false;
#ifdef LONGOS_DIAG_INPUT
 {extern volatile u32 diag_key_evts;diag_key_evts++;}
#endif
 return kbd_emit(code,modifiers,pressed);
}
bool input_dev_push_key(longos_keycode_t code,u8 modifiers){return input_dev_push_key2(code,modifiers,true);}
#ifdef LONGOS_DIAG_INPUT
volatile u32 diag_key_evts;
volatile u32 diag_key_drop;   /* key events dropped: event ring full */
u32 diag_key_events(void){return diag_key_evts;}
#endif
bool input_dev_keyboard_pop(longos_input_event_t*e){drain();if(kh==kt)return false;*e=kq[kh];kh=(kh+1)&(KQ_N-1);return true;}
bool input_dev_mouse_pop(longos_input_event_t*e){drain();if(mh==mt)return false;*e=mq[mh];mh=(mh+1)&63;return true;}
u32 input_dev_keyboard_pending(void){drain();return (kt-kh)&(KQ_N-1);}
/* o90: count queued key-PRESS events (releases yield no byte and must not
   make select/poll report a TTY readable - that lie sent bash's read -t
   into a blocking read that never timed out). */
u32 input_dev_keyboard_press_pending(void){
 drain();
 u32 n = 0;
 for(u32 i = kh; i != kt; i = (i + 1) & (KQ_N - 1)) if(kq[i].key.pressed) n++;
 return n;
}
u32 input_dev_mouse_pending(void){drain();return (mt-mh)&63;}
extern void shell_key(u8 code,u8 mods);
extern void shell_poll(void);
static bool kbd_focus_user;
void kbd_set_user_focus(bool on){
 if(on == kbd_focus_user) return;
 kbd_focus_user = on;
 serial_text(on ? "[FOCUS] owner=user\r\n" : "[FOCUS] owner=kernel\r\n");   /* WM batch: focus transitions are assertable */
}
bool kbd_user_focus(void){return kbd_focus_user;}

void input_dev_shell_poll(void){
 longos_input_event_t e;
 static bool focus_noted=false;
 if(kbd_focus_user&&!focus_noted){focus_noted=true;serial_text("[IDEV] user focus is ON - kernel shell not receiving keys\r\n");}
 if(!kbd_focus_user){
  bool app_used=false;
  while(input_dev_keyboard_pop(&e)){
   if(e.key.pressed && wm_capture_key((u8)e.key.code,e.key.modifiers)) app_used=true;
   else if(e.key.pressed) shell_key((u8)e.key.code,e.key.modifiers);
  }
  if(app_used) wm_redraw();   /* app windows (editor, browser bar) repaint after key input */
 }
 { longos_input_event_t ue;
   while(input_dev_mouse_pop(&ue)) mouse_usb_event(ue.dx, ue.dy, ue.buttons); }
 /* Echo first (realhw-fix-a): shell_poll repaints the command line,
    and key echo used to queue behind wm_poll's window maintenance -
    half of the visible typing lag on real hardware. Same thread,
    same pass; shell_poll's reap/ush-exit watch is order-insensitive
    within the pass. */
 shell_poll();
 mouse_poll();
 wm_poll();
}

extern void keyboard_irq(void);
extern void xhci_hid3_poll(void);
void input_dev_gui_pump(void){
 mouse_irq();
 keyboard_irq();
 xhci_hid3_poll();
 longos_input_event_t e;
 if(!kbd_focus_user){
  bool app_used=false;
  while(input_dev_keyboard_pop(&e)){
   if(e.key.pressed && wm_capture_key((u8)e.key.code,e.key.modifiers)) app_used=true;
   else if(e.key.pressed) shell_key((u8)e.key.code,e.key.modifiers);
  }
  if(app_used) wm_redraw();
 }
 { longos_input_event_t ue;
   while(input_dev_mouse_pop(&ue)) mouse_usb_event(ue.dx, ue.dy, ue.buttons); }
 mouse_poll();
 wm_poll();
}
