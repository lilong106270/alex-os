#include "input_dev.h"
#include "usb_input.h"
#include "usb_hid.h"
static longos_input_event_t kq[64],mq[64];static u32 kh,kt,mh,mt;
static bool push(longos_input_event_t*q,u32*tail,longos_input_event_t*e,u32 head){u32 n=(*tail+1)&63;if(n==head)return false;q[*tail]=*e;*tail=n;return true;}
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
static void drain(void){
 input_event_t e;
 while(input_pop(&e)){
  if(e.type==INPUT_KEY){
   for(u32 i=0;i<6;i++)if(e.keycodes[i]){
    longos_input_event_t o={0};o.type=INPUT_DEV_KEYBOARD;o.key.code=kc(e.keycodes[i]);o.key.modifiers=e.modifiers;o.key.pressed=true;
    push(kq,&kt,&o,kh);
   }
  }else if(e.type==INPUT_MOUSE){
   longos_input_event_t o={0};o.type=INPUT_DEV_MOUSE;o.buttons=e.buttons;o.dx=e.dx;o.dy=e.dy;o.wheel=e.wheel;push(mq,&mt,&o,mh);
  }
 }
}
bool input_dev_keyboard_pop(longos_input_event_t*e){drain();if(kh==kt)return false;*e=kq[kh];kh=(kh+1)&63;return true;}
bool input_dev_mouse_pop(longos_input_event_t*e){drain();if(mh==mt)return false;*e=mq[mh];mh=(mh+1)&63;return true;}
u32 input_dev_keyboard_pending(void){drain();return (kt-kh)&63;}
u32 input_dev_mouse_pending(void){drain();return (mt-mh)&63;}
extern void shell_key(u8 code,u8 mods);
extern void shell_poll(void);
void input_dev_shell_poll(void){
 longos_input_event_t e;
 while(input_dev_keyboard_pop(&e)){
  if(e.key.pressed) shell_key((u8)e.key.code,e.key.modifiers);
 }
 shell_poll();
}
