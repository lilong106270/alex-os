#include "input_dev.h"
#include "serial.h"
#include "sched.h"
#include "usb_input.h"
#include "usb_hid.h"
#include "mouse.h"
#include "desktop.h"
#include "virtio_input.h"
#include "ehci.h"
#include "uhci.h"
static longos_input_event_t kq[64],mq[64];static u32 kh,kt,mh,mt;
static bool push(longos_input_event_t*q,u32*tail,longos_input_event_t*e,u32 head){u32 n=(*tail+1)&63;if(n==head)return false;q[*tail]=*e;*tail=n;return true;}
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
static void seat_fanout(longos_keycode_t code, u8 mods);
static void drain(void){
 virtio_input_poll();   /* o138: virtio-input events join the USB drain */
 ehci_intr_poll();      /* o139: EHCI interrupt reports join the same drain */
 uhci_intr_poll();      /* o140: UHCI interrupt reports join the same drain */
 uhci_bulk_poll();      /* o141: FTDI bulk IN harvest, same drain */
 input_event_t e;
 while(input_pop(&e)){
  if(e.type==INPUT_KEY){
   for(u32 i=0;i<6;i++)if(e.keycodes[i]){
    longos_input_event_t o={0};o.type=INPUT_DEV_KEYBOARD;o.key.code=kc(e.keycodes[i]);o.key.modifiers=e.modifiers;o.key.pressed=true;
    if(o.key.code!=KEY_NONE&&kbd_is_dup(o.key.code,o.key.modifiers))continue;
    seat_fanout(o.key.code,o.key.modifiers);
    push(kq,&kt,&o,kh);
   }
  }else if(e.type==INPUT_MOUSE){
   longos_input_event_t o={0};o.type=INPUT_DEV_MOUSE;o.buttons=e.buttons;o.dx=e.dx;o.dy=e.dy;o.wheel=e.wheel;push(mq,&mt,&o,mh);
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
static void seat_fanout(longos_keycode_t code, u8 mods){ int o = wm_active_user_owner(); if(o >= 0) seat_push(o, code, mods); }
bool input_dev_push_key(longos_keycode_t code,u8 modifiers){if(code!=KEY_NONE&&kbd_is_dup(code,modifiers))return true;
#ifdef LONGOS_DIAG_INPUT
{extern volatile u32 diag_key_evts;diag_key_evts++;}
#endif
longos_input_event_t o={0};o.type=INPUT_DEV_KEYBOARD;o.key.code=code;o.key.modifiers=modifiers;o.key.pressed=true;seat_fanout(code,modifiers);return push(kq,&kt,&o,kh);}
#ifdef LONGOS_DIAG_INPUT
volatile u32 diag_key_evts;
u32 diag_key_events(void){return diag_key_evts;}
#endif
bool input_dev_keyboard_pop(longos_input_event_t*e){drain();if(kh==kt)return false;*e=kq[kh];kh=(kh+1)&63;return true;}
bool input_dev_mouse_pop(longos_input_event_t*e){drain();if(mh==mt)return false;*e=mq[mh];mh=(mh+1)&63;return true;}
u32 input_dev_keyboard_pending(void){drain();return (kt-kh)&63;}
/* o90: count queued key-PRESS events (releases yield no byte and must not
   make select/poll report a TTY readable - that lie sent bash's read -t
   into a blocking read that never timed out). */
u32 input_dev_keyboard_press_pending(void){
 drain();
 u32 n = 0;
 for(u32 i = kh; i != kt; i = (i + 1) & 63) if(kq[i].key.pressed) n++;
 return n;
}
u32 input_dev_mouse_pending(void){drain();return (mt-mh)&63;}
extern void shell_key(u8 code,u8 mods);
extern void shell_poll(void);
static bool kbd_focus_user;
void kbd_set_user_focus(bool on){kbd_focus_user=on;}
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
 mouse_poll();
 wm_poll();
 shell_poll();
}
