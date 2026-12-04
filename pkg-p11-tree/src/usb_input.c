#include "usb_input.h"
#include "usb_diag.h"
#define INPUT_QUEUE_SIZE 64
static input_event_t q[INPUT_QUEUE_SIZE]; static u32 head,tail;
static int signed8(u8 x){return (x&0x80)?((int)x-256):(int)x;}
static void push(const input_event_t*e){u32 n=(head+1)%INPUT_QUEUE_SIZE;if(n==tail)return;q[head]=*e;head=n;}
void input_init(void){head=tail=0;}
void input_keyboard(const u8*r,u32 len){if(!r||len<8)return;input_event_t e={0};e.type=INPUT_KEY;e.modifiers=r[0];for(u32 i=0;i<6;i++)e.keycodes[i]=r[i+2];push(&e);usb_diag(USB_D_KEY,true,e.keycodes[0],e.modifiers);}
void input_mouse(const u8*r,u32 len){if(!r||len<3)return;input_event_t e={0};e.type=INPUT_MOUSE;e.buttons=r[0];e.dx=signed8(r[1]);e.dy=signed8(r[2]);e.wheel=len>3?signed8(r[3]):0;push(&e);usb_diag(USB_D_MOUSE,true,(u32)(e.dx&0xff)|((u32)(e.dy&0xff)<<8),e.buttons);}
u32 input_pending(void){return head>=tail?head-tail:INPUT_QUEUE_SIZE-tail+head;}
bool input_pop(input_event_t*e){if(!e||head==tail)return false;*e=q[tail];tail=(tail+1)%INPUT_QUEUE_SIZE;return true;}
