#include "types.h"
#include "keycode.h"
#include "input_dev.h"
#include "spinlock.h"
static inline u8 inb(u16 p){u8 v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}static inline void outb(u16 p,u8 v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
#ifdef LONGOS_DIAG_INPUT
volatile u32 diag_ps2_cfg,diag_ps2_tst,diag_ps2_ack,diag_ps2_bat,diag_irq1,diag_ps2_bytes;
volatile u32 diag_ps2_drop;   /* bytes harvested but dropped: byte ring full */
#endif
/* Byte ring (realhw-fix-a): raw 8042 bytes are harvested promptly by
 * keyboard_drain() - from the timer tick as well as every pump - and
 * decoded lazily by keyboard_irq(). Before this, the drainer WAS the
 * decoder running in whichever pump thread happened to run; when that
 * thread parked inside a synchronous command, fast typing overflowed
 * the EC FIFO (~16 bytes) and whole keys vanished (analysis K1).
 * The ring is SPSC in effect: producers only append under kb_lock,
 * the consumer pops one byte per short critical section; decode state
 * below stays single-logical-consumer exactly as before.
 * kb_ready guards the pre-init window (this boot chain does not zero
 * .bss): ring state and the lock are reset inside keyboard_init(). */
#define KB_RING 256
static u8 kb_ring[KB_RING];
static volatile u32 kb_rh, kb_rt;
static spinlock_t kb_lock;
static bool kb_ready;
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
 kb_rh=0; kb_rt=0; kb_lock.v=0; kb_ready=true;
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
/* N4: E0-prefixed key map, shared by make and break codes. */
static longos_keycode_t e0_map(u8 c){
 switch(c){
  case 0x1c:return KEY_ENTER;
  case 0x48:return KEY_UP;case 0x50:return KEY_DOWN;
  case 0x4b:return KEY_LEFT;case 0x4d:return KEY_RIGHT;
  case 0x47:return KEY_HOME;case 0x4f:return KEY_END;
  case 0x49:return KEY_PAGEUP;case 0x51:return KEY_PAGEDOWN;
  case 0x53:return KEY_DELETE;case 0x52:return KEY_INSERT;
  case 0x35:return KEY_SLASH;
 }
 return KEY_NONE;
}
/* Harvest every pending keyboard byte from the 8042 into the byte
 * ring. AUX-flagged bytes belong to mouse_irq and are left in place,
 * exactly the split mouse_irq itself applies. Bounded work, leaf
 * IRQ-saving spinlock: safe from IRQ context (ki/ti) and from any
 * pump thread. diag_ps2_bytes counts bytes as they leave the 8042,
 * the same meaning it had when counting happened in the decoder. */
void keyboard_drain(void){
 if(!kb_ready)return;
 u64 f=spin_lock(&kb_lock);
 for(;;){
  u8 st=inb(0x64);
  if(!(st&1))break;
  if(st&0x20)break;   /* aux byte: leave for mouse_irq */
  u8 c=inb(0x60);
#ifdef LONGOS_DIAG_INPUT
  diag_ps2_bytes++;
#endif
  u32 n=(kb_rt+1)&(KB_RING-1);
  if(n==kb_rh){
#ifdef LONGOS_DIAG_INPUT
   diag_ps2_drop++;   /* ring full: byte dropped, but counted */
#endif
   continue;
  }
  kb_ring[kb_rt]=c;kb_rt=n;
 }
 spin_unlock(&kb_lock,f);
}
static void kb_decode(u8 c){
  if(c==0xe0){e0pending=true;return;}
  if(e0pending){e0pending=false;
   if(c==0x9d){rctrl=false;return;}
   if(c&0x80){longos_keycode_t ek=e0_map((u8)(c&0x7f));if(ek!=KEY_NONE)input_dev_push_key2(ek,cur_mods(),false);return;}   /* N4: E0 break -> release */
   if(c==0x1d){rctrl=true;return;}
   {longos_keycode_t ek=e0_map(c);if(ek!=KEY_NONE)input_dev_push_key(ek,cur_mods());}
   return;
  }
  if(c&0x80){u8 m=(u8)(c&0x7f);if(m==0x2a)lshift=false;else if(m==0x36)rshift=false;else if(m==0x1d)lctrl=false;else{longos_keycode_t k=ps2_map(m);if(k!=KEY_NONE)input_dev_push_key2(k,cur_mods(),false);}return;}   /* N4: break -> release */
  if(c==0x2a){lshift=true;return;}
  if(c==0x36){rshift=true;return;}
  if(c==0x1d){lctrl=true;return;}
  {longos_keycode_t k=ps2_map(c);if(k!=KEY_NONE)input_dev_push_key(k,cur_mods());}
}
void keyboard_irq(void){
 keyboard_drain();
 for(;;){
  u8 c=0;bool have=false;
  {u64 f=spin_lock(&kb_lock);
   if(kb_rh!=kb_rt){c=kb_ring[kb_rh];kb_rh=(kb_rh+1)&(KB_RING-1);have=true;}
   spin_unlock(&kb_lock,f);}
  if(!have)break;
  kb_decode(c);
 }
}
