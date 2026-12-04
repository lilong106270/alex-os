#include "usb36_diag.h"
#include "types.h"
/* Release gate (2026-11-06, from the P9 demo review): the O36-era
   on-screen diagnostic overlay drew "[USB ...] OK" lines straight
   into the framebuffer at x=20, bypassing the WM, never erased -
   every keypress added a permanent "KEY OK" line down the left
   edge of release screens. The overlay is OFF in release builds;
   the symbols stay (callers in usb_enum.c / hid_boot36.c are
   untouched) and the functions become no-ops. Set to 1 to revive
   the overlay for a USB debugging session. */
#define D36_OVERLAY 0
extern void console_text(u64,u64,const char*,u32);
static u64 line;
static const char*n[]={"PCI","BAR","XHCI-MMIO","PORT","RESET","ENABLE","ADDRESS","EP0","DEVICE","CONFIG","HID","HID-IN","KEY"};
static const char*ok=" OK";
static const char*fail=" FAIL 0x";
static const char*info=" INFO 0x";
static void hx(u32 x,char*b){const char*h="0123456789ABCDEF";for(int i=7;i>=0;i--){b[i]=h[x&15];x>>=4;}b[8]=0;}
void d36_init(void){if(!D36_OVERLAY)return;line=0;console_text(20,140,"[USB 3.7] DIAGNOSTIC START",0xffffff);line=1;}
const char*d36_name(d36_stage_t s){return s<=D36_KEY?n[s]:"?";}
void d36_ok(d36_stage_t s){if(!D36_OVERLAY)return;console_text(20,line*10+140,"[USB ",0xffffff);console_text(65,line*10+140,d36_name(s),0xffffff);console_text(65+(u64)7,line*10+140,ok,0xffffff);line++;}
void d36_fail(d36_stage_t s,u32 c){if(!D36_OVERLAY)return;char b[9];hx(c,b);console_text(20,line*10+140,"[USB ",0xffffff);console_text(65,line*10+140,d36_name(s),0xffffff);console_text(65+(u64)7,line*10+140,fail,0xffffff);console_text(130,line*10+140,b,0xffffff);line++;}
void d36_note(d36_stage_t s,u32 c){if(!D36_OVERLAY)return;char b[9];hx(c,b);console_text(20,line*10+140,"[USB ",0xffffff);console_text(65,line*10+140,d36_name(s),0xffffff);console_text(65+(u64)7,line*10+140,info,0xffffff);console_text(130,line*10+140,b,0xffffff);line++;}

void d36_key(char c){if(!D36_OVERLAY)return;char b[2]={c,0};console_text(20,line*10+140,"[USB KEY] ",0xffffff);console_text(90,line*10+140,b,0xffffff);line++;}
