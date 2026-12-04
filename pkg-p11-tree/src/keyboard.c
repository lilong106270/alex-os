#include "types.h"
#include "keycode.h"
#include "input_dev.h"
static inline u8 inb(u16 p){u8 v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}static inline void outb(u16 p,u8 v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
#ifdef LONGOS_DIAG_INPUT
volatile u32 diag_ps2_cfg,diag_ps2_tst,diag_ps2_ack,diag_ps2_bat,diag_irq1,diag_ps2_bytes;
#endif
static bool lshift,rshift,lctrl,rctrl,e0pending;
/* Modifier byte layout matches the USB HID one (L Ctrl=1, L Shift=2,
   R Ctrl=16, R Shift=32), so every consumer sees one convention. */
static u8 cur_mods(void){return (u8)((lctrl?1:0)|((lshift||rshift)?2:0)|(rctrl?16:0));}
static longos_keycode_t ps2_map(u8 c){
 static const longos_keycode_t row1[10]={KEY_Q,KEY_W,KEY_E,KEY_R,KEY_T,KEY_Y,KEY_U,KEY_I,KEY_O,KEY_P};
 static const longos_keycode_t row2[9]={KEY_A,KEY_S,KEY_D,KEY_F,KEY_G,KEY_H,KEY_J,KEY_K,KEY_L};
 static const longos_keycode_t row3[7]={KEY_Z,KEY_X,KEY_C,KEY_V,KEY_B,KEY_N,KEY_M};
 if(c>=0x02&&c<=0x0b)return (longos_keycode_t)(KEY_1+(c-0x02));
 if(c>=0x10&&c<=0x19)return row1[c-0x10];
 if(c>=0x1e&&c<=0x26)return row2[c-0x1e];
 if(c>=0x2c&&c<=0x32)return row3[c-0x2c];
 if(c>=0x3b&&c<=0x44)return (longos_keycode_t)(KEY_F1+(c-0x3b));
 switch(c){
  case 0x01:return KEY_ESC;case 0x0c:return KEY_MINUS;case 0x0d:return KEY_EQUAL;
  case 0x0e:return KEY_BACKSPACE;case 0x0f:return KEY_TAB;
  case 0x1a:return KEY_LBRACKET;case 0x1b:return KEY_RBRACKET;case 0x1c:return KEY_ENTER;
  case 0x27:return KEY_SEMICOLON;case 0x28:return KEY_APOSTROPHE;case 0x29:return KEY_GRAVE;case 0x2b:return KEY_BACKSLASH;
  case 0x33:return KEY_COMMA;case 0x34:return KEY_DOT;case 0x35:return KEY_SLASH;
  case 0x39:return KEY_SPACE;case 0x3a:return KEY_CAPSLOCK;
  case 0x57:return KEY_F11;case 0x58:return KEY_F12;
 }
 return KEY_NONE;
}
static inline void kwait_in(void){for(u32 i=0;i<100000&&(inb(0x64)&2);i++);}
static u8 kread_to(void){for(u32 i=0;i<200000;i++){if(inb(0x64)&1)return inb(0x60);}return 0;}
void keyboard_init(void){
 outb(0x64,0xad); /* disable first port */
 outb(0x64,0xa7); /* disable second port */
 while(inb(0x64)&1)(void)inb(0x60); /* flush stale output bytes */
 kwait_in();outb(0x64,0x20); /* read controller configuration byte */
 u8 cfg=kread_to();
#ifdef LONGOS_DIAG_INPUT
 diag_ps2_cfg=cfg;
#endif
 u8 ncfg=(u8)((cfg|0x01|0x40)&~0x02&~0x10); /* IRQ1 on, translation on, mouse IRQ off, kbd clock on */
 kwait_in();outb(0x64,0x60); /* write controller configuration byte */
 kwait_in();outb(0x60,ncfg);
 kwait_in();outb(0x64,0xaa); /* controller self-test */
#ifdef LONGOS_DIAG_INPUT
 diag_ps2_tst=kread_to(); /* expect 0x55 */
#else
 (void)kread_to(); /* expect 0x55 */
#endif
 kwait_in();outb(0x64,0xae); /* enable first port */
 kwait_in();outb(0x60,0xff); /* keyboard device: reset */
#ifdef LONGOS_DIAG_INPUT
 diag_ps2_ack=kread_to(); /* ACK 0xfa */
 diag_ps2_bat=kread_to(); /* BAT result 0xaa */
#else
 (void)kread_to(); /* ACK 0xfa */
 (void)kread_to(); /* BAT result 0xaa */
#endif
 kwait_in();outb(0x60,0xf4); /* keyboard device: enable scanning */
 (void)kread_to(); /* ACK 0xfa */
}
void keyboard_irq(void){
 while(inb(0x64)&1){
  u8 c=inb(0x60);
#ifdef LONGOS_DIAG_INPUT
  diag_ps2_bytes++;
#endif
  if(c==0xe0){e0pending=true;continue;}
  if(e0pending){e0pending=false;
   if(c==0x9d){rctrl=false;continue;}
   if(c&0x80)continue;                              /* other E0 break codes */
   if(c==0x1d){rctrl=true;continue;}
   longos_keycode_t ek=KEY_NONE;
   switch(c){
    case 0x1c:ek=KEY_ENTER;break;
    case 0x48:ek=KEY_UP;break;case 0x50:ek=KEY_DOWN;break;
    case 0x4b:ek=KEY_LEFT;break;case 0x4d:ek=KEY_RIGHT;break;
    case 0x47:ek=KEY_HOME;break;case 0x4f:ek=KEY_END;break;
    case 0x49:ek=KEY_PAGEUP;break;case 0x51:ek=KEY_PAGEDOWN;break;
    case 0x53:ek=KEY_DELETE;break;case 0x52:ek=KEY_INSERT;break;
    case 0x35:ek=KEY_SLASH;break;
   }
   if(ek!=KEY_NONE)input_dev_push_key(ek,cur_mods());
   continue;
  }
  if(c&0x80){u8 m=(u8)(c&0x7f);if(m==0x2a)lshift=false;else if(m==0x36)rshift=false;else if(m==0x1d)lctrl=false;continue;}
  if(c==0x2a){lshift=true;continue;}
  if(c==0x36){rshift=true;continue;}
  if(c==0x1d){lctrl=true;continue;}
  {longos_keycode_t k=ps2_map(c);if(k!=KEY_NONE)input_dev_push_key(k,cur_mods());}
 }
}
