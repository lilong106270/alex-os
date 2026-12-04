#include "hid_boot36.h"
#include "input_dev.h"
#include "usb_input.h"
#include "usb36_diag.h"
static u8 prev[8]; static char km[128];
void hid_boot36_init(void){for(int i=0;i<128;i++)km[i]=0;for(int i=0;i<26;i++)km[4+i]=(char)('a'+i);for(int i=0;i<10;i++)km[30+i]=(char)('1'+i);km[39]='0';for(int i=0;i<8;i++)prev[i]=0;}
void hid_boot36_keyboard(const u8*r,u32 n){if(n<8)return;for(u32 i=2;i<8;i++){u8 k=r[i];if(!k)continue;bool old=0;for(u32 j=2;j<8;j++)if(prev[j]==k)old=1;if(!old&&km[k]){input_keyboard(r,n);d36_key(km[k]);}}for(int i=0;i<8;i++)prev[i]=r[i];}
void hid_boot36_mouse(const u8*r,u32 n){if(n>=3)input_mouse(r,n);}
