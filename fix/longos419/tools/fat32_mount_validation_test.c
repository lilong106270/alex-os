#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../src/fat32.h"
#define NSEC 4096
static uint8_t disk[NSEC][512];
static bool rd(block_device_t*self,u64 l,u32 n,void *out){(void)self;if(!out||l+n>NSEC)return false;memcpy(out,disk[l],(size_t)n*512);return true;}
static bool wr(block_device_t*self,u64 l,u32 n,const void *in){(void)self;if(!in||l+n>NSEC)return false;memcpy(disk[l],in,(size_t)n*512);return true;}
static void p16(uint8_t*p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void p32(uint8_t*p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
static void setup(void){memset(disk,0,sizeof(disk));uint8_t*b=disk[0];p16(b+11,512);b[13]=1;p16(b+14,32);b[16]=2;p32(b+32,1024);p32(b+36,8);p32(b+44,2);b[510]=0x55;b[511]=0xaa;}
static int rejects(const char*label,void(*mutate)(uint8_t*)){setup();mutate(disk[0]);block_device_t d={1,512,NSEC,rd,wr,0,0};fat32_info_t i;if(fat32_mount(&d,&i)){fprintf(stderr,"MOUNT VALIDATION FAIL: accepted %s\n",label);return 0;}return 1;}
static void bad_spc(uint8_t*b){b[13]=3;}
static void bad_spf(uint8_t*b){p32(b+36,1);}
static void bad_total(uint8_t*b){p32(b+32,NSEC+1);}
static void bad_root(uint8_t*b){p32(b+44,2000);}
static void bad_nfats(uint8_t*b){b[16]=3;}
static void bad_signature(uint8_t*b){b[511]=0;}
int main(void){setup();block_device_t d={1,512,NSEC,rd,wr,0,0};fat32_info_t i;if(!fat32_mount(&d,&i)){puts("FAT32 MOUNT VALIDATION TEST: FAIL valid baseline rejected");return 1;}
 if(!rejects("non-power-of-two sectors-per-cluster",bad_spc)||!rejects("undersized FAT",bad_spf)||!rejects("volume beyond block device",bad_total)||!rejects("root cluster outside data area",bad_root)||!rejects("unsupported FAT count",bad_nfats)||!rejects("bad boot signature",bad_signature))return 2;
 puts("FAT32 MOUNT VALIDATION TEST: PASS (geometry, FAT capacity, volume bounds, root cluster, FAT count, signature)");return 0;}
