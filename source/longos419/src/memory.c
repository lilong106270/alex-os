#include "memory.h"
bool memory_init(MD*m,u64 sz,u64 ds){if(!m||ds<40||sz<ds)return false;u64 n=0;for(u64 o=0;o+ds<=sz;o+=ds){MD*d=(MD*)((u8*)m+o);if(d->Type==7||d->Type==9||d->Type==10)n+=d->NumberOfPages;}return n!=0;}
