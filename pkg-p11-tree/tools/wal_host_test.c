#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../src/wal.h"
#define NSECT 128
static unsigned char disk[NSECT][512];
static long op_count, fail_at=-1;
static bool rd(block_device_t*self,u64 l,u32 n,void*b){(void)self;if(l+n>NSECT||!b)return false;memcpy(b,disk[l],(size_t)n*512);return true;}
static bool wr(block_device_t*self,u64 l,u32 n,const void*b){(void)self;if(l+n>NSECT||!b)return false;if(fail_at>=0&&op_count++==fail_at)return false;memcpy(disk[l],b,(size_t)n*512);return true;}
static bool fl(void*ctx){(void)ctx;if(fail_at>=0&&op_count++==fail_at)return false;return true;}
static void reset_fail(long at){op_count=0;fail_at=at;}
int main(void){block_device_t d={0,512,NSECT,rd,wr,0,fl};wal_t w;const u64 targets[2]={20,21};unsigned char imgs[2][512];memset(imgs[0],0xa5,512);memset(imgs[1],0x5a,512);
 memset(disk,0,sizeof(disk));if(!wal_format(&w,&d,100,WAL_REGION_SECTORS)){puts("FORMAT FAIL");return 1;}
 /* Normal commit + remount recovery path. */if(!wal_commit(&w,targets,imgs,2)||memcmp(disk[20],imgs[0],512)||memcmp(disk[21],imgs[1],512)){puts("COMMIT FAIL");return 2;}if(!wal_mount(&w,&d,100,WAL_REGION_SECTORS)){puts("REMOUNT FAIL");return 3;}
 /* Fail each write/flush boundary. After reboot, each target must be all-old or all-new. */
 for(long cut=0;cut<12;cut++){memset(disk[20],0x11,512);memset(disk[21],0x22,512);if(!wal_format(&w,&d,100,WAL_REGION_SECTORS)){puts("REFORMAT FAIL");return 4;}reset_fail(cut);(void)wal_commit(&w,targets,imgs,2);reset_fail(-1);if(!wal_mount(&w,&d,100,WAL_REGION_SECTORS)){printf("RECOVERY FAIL cut=%ld\n",cut);return 5;}int old=1,now=1;for(int i=0;i<512;i++){if(disk[20][i]!=0x11||disk[21][i]!=0x22)old=0;if(disk[20][i]!=0xa5||disk[21][i]!=0x5a)now=0;}if(!old&&!now){printf("PARTIAL TX cut=%ld\n",cut);return 6;}}
 /* Corrupt a committed log image: recovery must reject checksum mismatch. */
 memset(disk[20],0x11,512);memset(disk[21],0x22,512);if(!wal_format(&w,&d,100,WAL_REGION_SECTORS)){puts("FORMAT2 FAIL");return 7;}reset_fail(-1);/* Stop exactly after commit marker becomes persistent, before replay: 7 ops before replay writes. */reset_fail(7);(void)wal_commit(&w,targets,imgs,2);reset_fail(-1);disk[102][0]^=0xff;if(wal_mount(&w,&d,100,WAL_REGION_SECTORS)){puts("CORRUPT LOG ACCEPTED");return 8;}
 puts("WAL HOST TEST: PASS (commit, remount, 12 fault boundaries, checksum rejection)");return 0;}
