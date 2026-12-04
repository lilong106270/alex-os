#include "types.h"
#include "usb_hid.h"
static inline int hid_s8(u8 x){ return (x&0x80) ? ((int)x-256) : (int)x; }
static hid_state_t st;
void usb_hid_init(void){st.present=false;st.keyboard=false;st.mouse=false;st.modifiers=0;st.buttons=0;st.dx=st.dy=st.wheel=0;for(u8 i=0;i<6;i++)st.keycodes[i]=0;}
void usb_hid_keyboard_report(const u8*r){if(!r)return;st.present=true;st.keyboard=true;st.modifiers=r[0];for(u8 i=0;i<6;i++)st.keycodes[i]=r[2+i];}
void usb_hid_mouse_report(const u8*r){if(!r)return;st.present=true;st.mouse=true;st.buttons=r[0];st.dx=hid_s8(r[1]);st.dy=hid_s8(r[2]);st.wheel=hid_s8(r[3]);}
const hid_state_t*usb_hid_state(void){return &st;}
