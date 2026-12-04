#include "block.h"
static block_device_t bs[16];static u32 n;
void block_init(void){n=0;} bool block_register(block_device_t*d){if(!d||n>=16)return false;d->id=n+1;bs[n++]=*d;return true;}u32 block_count(void){return n;}const block_device_t*block_get(u32 i){return i<n?&bs[i]:0;}
