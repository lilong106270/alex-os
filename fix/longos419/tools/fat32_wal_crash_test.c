#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "../src/fat32.h"
#include "../src/fs.h"
#include "../src/vfs.h"
#define NSECT 4096
static unsigned char disk[NSECT][512];
static long op_count, write_count, fail_at=-1, tear_at=-1;
static bool rd(block_device_t*self,u64 l,u32 n,void*b){(void)self;if(l+n>NSECT||!b)return false;memcpy(b,disk[l],(size_t)n*512);return true;}
static bool wr(block_device_t*self,u64 l,u32 n,const void*b){(void)self;if(l+n>NSECT||!b)return false;long op=op_count++,wi=write_count++;if(tear_at>=0&&wi==tear_at){memcpy(disk[l],b,256);return false;}if(fail_at>=0&&op==fail_at)return false;memcpy(disk[l],b,(size_t)n*512);return true;}
static bool fl(void*ctx){(void)ctx;if(fail_at>=0&&op_count++==fail_at)return false;return true;}
static void put16(unsigned char*p,unsigned v){p[0]=v;p[1]=v>>8;}
static void put32(unsigned char*p,uint32_t v){p[0]=v;p[1]=v>>8;p[2]=v>>16;p[3]=v>>24;}
static uint32_t get32(const unsigned char*p){return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void fatent(unsigned copy,unsigned cl,uint32_t v){put32(&disk[32+copy*8+(cl*4)/512][(cl*4)%512],v);}
static void init_volume(void){memset(disk,0,sizeof(disk));unsigned char*b=disk[0];put16(b+11,512);b[13]=1;put16(b+14,32);b[16]=2;put32(b+32,1024);put32(b+36,8);put32(b+44,2);b[510]=0x55;b[511]=0xaa;memcpy(disk[48],"TEST    TXT",11);disk[48][11]=0x20;put16(disk[48]+26,3);put32(disk[48]+28,3);disk[48][32]=0;fatent(0,2,0x0fffffff);fatent(1,2,0x0fffffff);fatent(0,3,0x0fffffff);fatent(1,3,0x0fffffff);memcpy(disk[49],"old",3);}
static int check_volume(const char*payload,size_t plen){block_device_t d={1,512,NSECT,rd,wr,0,fl};fat32_info_t i;wal_t w;if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS))return 0;fat32_set_wal(&w);char out[1024]={0};u64 n=0;if(!fat32_read_file(&d,&i,"/TEST.TXT",out,sizeof(out),&n))return 0;if(n!=3&&n!=plen)return 0;if(n==plen&&memcmp(out,payload,plen))return 0;if(n==3&&memcmp(out,"old",3))return 0;u32 f03=get32(&disk[32][12])&0x0fffffff,f13=get32(&disk[40][12])&0x0fffffff;u32 f04=get32(&disk[32][16])&0x0fffffff,f14=get32(&disk[40][16])&0x0fffffff;if(f03!=f13||f04!=f14||get32(disk[48]+28)!=(u32)n)return 0;if(n==3){if(f03<0x0ffffff8||f04!=0)return 0;}else if(f03!=4||f04<0x0ffffff8)return 0;return 1;}
static int check_shrink_state(const char*payload,size_t plen){block_device_t d={1,512,NSECT,rd,wr,0,fl};fat32_info_t i;wal_t w;if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS))return 0;fat32_set_wal(&w);char out[1024]={0};u64 n=0;if(!fat32_read_file(&d,&i,"/TEST.TXT",out,sizeof(out),&n))return 0;u32 f03=get32(&disk[32][12])&0x0fffffff,f13=get32(&disk[40][12])&0x0fffffff;u32 f04=get32(&disk[32][16])&0x0fffffff,f14=get32(&disk[40][16])&0x0fffffff;if(f03!=f13||f04!=f14||get32(disk[48]+28)!=(u32)n)return 0;if(n==1){return out[0]=='z'&&f03>=0x0ffffff8&&f04==0;}if(n==plen){return memcmp(out,payload,plen)==0&&f03==4&&f04>=0x0ffffff8;}return 0;}

static int full_consistency_check(void){
 block_device_t d={1,512,NSECT,rd,wr,0,fl};fat32_info_t i;if(!fat32_mount(&d,&i))return 0;
 /* Verify the complete FAT mirrors before following any links. */
 for(u32 s=0;s<i.sectors_per_fat;s++)for(u32 f=1;f<i.fats;f++)if(memcmp(disk[i.fat_lba+s],disk[i.fat_lba+f*i.sectors_per_fat+s],512))return 0;
 u32 limit=(i.total_sectors-i.data_lba)/i.sectors_per_cluster+2;
 if(limit>(u64)i.sectors_per_fat*128)limit=i.sectors_per_fat*128;
 u8 *seen=calloc(limit,1);u32 *dirs=calloc(limit,sizeof(u32));if(!seen||!dirs){free(seen);free(dirs);return 0;}
 u32 qhead=0,qtail=0;dirs[qtail++]=i.root_cluster;int ok=1;
 while(qhead<qtail&&ok){u32 dir=dirs[qhead++],cl=dir;
  for(u32 chain=0;chain<100000&&ok;chain++){
   if(cl<2||cl>=limit||seen[cl]){ok=0;break;}seen[cl]=1;
   for(u32 ss=0;ss<i.sectors_per_cluster&&ok;ss++){
    u8 *sec=disk[i.data_lba+(u64)(cl-2)*i.sectors_per_cluster+ss];
    for(u32 off=0;off<512;off+=32){u8*e=sec+off;if(e[0]==0)goto next_dir_sector;if(e[0]==0xe5||e[11]==0x0f||(e[11]&0x08))continue;if(e[0]=='.')continue;
     u32 first=((u32)e[21]<<24)|((u32)e[20]<<16)|((u32)e[27]<<8)|e[26];u32 sz=get32(e+28);
     if(e[11]&0x10){if(first<2||first>=limit||qtail>=limit){ok=0;break;}dirs[qtail++]=first;continue;}
     if(first==0){if(sz!=0){ok=0;break;}continue;}if(first<2||first>=limit){ok=0;break;}
     u32 fc=first;u64 bytes=0;for(u32 hop=0;hop<100000;hop++){if(fc<2||fc>=limit||seen[fc]){ok=0;break;}seen[fc]=1;bytes+=(u64)i.sectors_per_cluster*512;u32 fv=get32(disk[i.fat_lba+((u64)fc*4)/512]+(((u64)fc*4)%512))&0x0fffffff;if(fv>=0x0ffffff8)break;if(fv<2||fv>=0x0ffffff0){ok=0;break;}fc=fv;if(hop==99999)ok=0;}
     if(!ok||bytes<(u64)sz){ok=0;break;}
    }
next_dir_sector: ;
   }
   if(!ok)break;u32 fv=get32(disk[i.fat_lba+((u64)cl*4)/512]+(((u64)cl*4)%512))&0x0fffffff;if(fv>=0x0ffffff8)break;if(fv<2||fv>=0x0ffffff0){ok=0;break;}cl=fv;
  }
 }
 /* Any allocated cluster not reachable from root is an orphan; any repeated
  * cluster above was a cross-link/cycle and already failed the walk. */
 for(u32 cl=2;cl<limit&&ok;cl++){u32 fv=get32(disk[i.fat_lba+((u64)cl*4)/512]+(((u64)cl*4)%512))&0x0fffffff;if(fv!=0&&!seen[cl])ok=0;}
 free(seen);free(dirs);return ok;
}
static int check_create_state(const char*payload,size_t plen){
 block_device_t d={1,512,NSECT,rd,wr,0,fl};fat32_info_t i;wal_t w;if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS))return 0;fat32_set_wal(&w);char out[1024]={0};u64 n=0;
 int exists=fat32_read_file(&d,&i,"/NEW.TXT",out,sizeof(out),&n);
 if(exists){if(n!=plen||memcmp(out,payload,plen)){fprintf(stderr,"create read mismatch n=%llu exists=%d\n",(unsigned long long)n,exists);return 0;}}else{u8 *e=disk[48]+32;if(e[0]=='N'&&e[1]=='E'&&e[2]=='W'){fprintf(stderr,"create entry present but unreadable\n");return 0;}}
 int fc=full_consistency_check();if(!fc)fprintf(stderr,"full consistency false\n");return fc;
}
int main(void){char payload[600];for(unsigned z=0;z<sizeof(payload);z++)payload[z]=(char)('A'+z%26);block_device_t d={1,512,NSECT,rd,wr,0,fl};
 init_volume();wal_t w;if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)){puts("WAL FORMAT FAIL");return 1;}fat32_info_t i;if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("MOUNT FAIL");return 2;}fat32_set_wal(&w);op_count=0;fail_at=1000;if(!fat32_write_file(&d,&i,"/TEST.TXT",payload,sizeof(payload))){puts("INTEGRATED GROW WRITE FAIL");return 3;}long total_ops=op_count;fail_at=-1;op_count=0;if(!check_volume(payload,sizeof(payload))){puts("NORMAL REMOUNT/CONSISTENCY FAIL");return 4;}
 /* Exercise the public VFS write() route on a WAL-enabled volume, not only the FAT32 helper. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fs_mount_fat32(&d)){puts("VFS WAL MOUNT FAIL");return 19;}vfs_init();int vfd=vfs_open("/TEST.TXT",VFS_O_RDWR,0);if(vfd<0||vfs_write(vfd,payload,sizeof(payload))!=(long)sizeof(payload)){puts("VFS WRITE ROUTE FAIL");return 20;}vfs_close(vfd);if(!check_volume(payload,sizeof(payload))){puts("VFS WRITE READBACK FAIL");return 21;}
 if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("PRE-SHRINK MOUNT FAIL");return 8;}fat32_set_wal(&w);if(!fat32_write_file(&d,&i,"/TEST.TXT","z",1)){puts("INTEGRATED SHRINK WRITE FAIL");return 9;}if((get32(&disk[32][12])&0x0fffffff)<0x0ffffff8||(get32(&disk[32][16])&0x0fffffff)!=0||(get32(&disk[40][12])&0x0fffffff)!=(get32(&disk[32][12])&0x0fffffff)||(get32(&disk[40][16])&0x0fffffff)!=0||get32(disk[48]+28)!=1){puts("SHRINK/FREE CONSISTENCY FAIL");return 10;}
 for(long cut=0;cut<total_ops;cut++){init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)){puts("REFORMAT FAIL");return 5;}if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("PRE-FAULT MOUNT FAIL");return 6;}fat32_set_wal(&w);op_count=0;fail_at=cut;(void)fat32_write_file(&d,&i,"/TEST.TXT",payload,sizeof(payload));fail_at=-1;op_count=0;if(!check_volume(payload,sizeof(payload))){printf("GROWTH CRASH RECOVERY/CONSISTENCY FAIL cut=%ld\n",cut);return 7;}}
 /* Repeat failure injection on the shrink/free transaction, starting from a durable two-cluster file. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("SHRINK PREP FAIL");return 11;}fat32_set_wal(&w);if(!fat32_write_file(&d,&i,"/TEST.TXT",payload,sizeof(payload))){puts("SHRINK PREP WRITE FAIL");return 12;}if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("SHRINK PREP REMOUNT FAIL");return 13;}fat32_set_wal(&w);op_count=0;fail_at=1000;if(!fat32_write_file(&d,&i,"/TEST.TXT","z",1)){puts("SHRINK COUNT WRITE FAIL");return 14;}long shrink_ops=op_count;fail_at=-1;op_count=0;
 for(long cut=0;cut<shrink_ops;cut++){init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("SHRINK CUT FORMAT/MOUNT FAIL");return 15;}fat32_set_wal(&w);if(!fat32_write_file(&d,&i,"/TEST.TXT",payload,sizeof(payload))){puts("SHRINK CUT PREP WRITE FAIL");return 16;}if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("SHRINK CUT PREP REMOUNT FAIL");return 17;}fat32_set_wal(&w);op_count=0;fail_at=cut;(void)fat32_write_file(&d,&i,"/TEST.TXT","z",1);fail_at=-1;op_count=0;if(!check_shrink_state(payload,sizeof(payload))){printf("SHRINK CRASH RECOVERY/CONSISTENCY FAIL cut=%ld\n",cut);return 18;}}
 /* Atomic creation: data, FAT copies, and directory entry must be one WAL commit. */
 char create_payload[600];for(unsigned z=0;z<sizeof(create_payload);z++)create_payload[z]=(char)('a'+z%26);
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("CREATE PREP FAIL");return 22;}fat32_set_wal(&w);op_count=0;write_count=0;fail_at=1000;if(!fat32_create_file(&d,&i,"/NEW.TXT",create_payload,sizeof(create_payload))){puts("CREATE TRANSACTION FAIL");return 23;}long create_ops=op_count,create_writes=write_count;fail_at=-1;op_count=0;if(fat32_create_file(&d,&i,"/NEW.TXT",create_payload,sizeof(create_payload))||!fat32_create_file(&d,&i,"/Long File Name.txt",0,0)||fat32_create_file(&d,&i,"/Long File Name.txt",0,0)){puts("CREATE DUPLICATE/LFN CREATE FAIL");return 42;}char lfn_out[8]={0};u64 lfn_size=99;if(!fat32_read_file(&d,&i,"/Long File Name.txt",lfn_out,sizeof(lfn_out),&lfn_size)||lfn_size!=0){puts("LFN LOOKUP/READBACK FAIL");return 43;}fat32_dirent_t lfn_de;if(!fat32_list(&d,&i,2,&lfn_de)||strcmp(lfn_de.name,"Long File Name.txt")){puts("LFN LIST/NAME VALIDATION FAIL");return 44;}disk[48][64+13]^=1;if(fat32_read_file(&d,&i,"/Long File Name.txt",lfn_out,sizeof(lfn_out),&lfn_size)){puts("LFN CHECKSUM CORRUPTION ACCEPTED");return 45;}disk[48][64+13]^=1;if(!check_create_state(create_payload,sizeof(create_payload))){puts("CREATE FULL CONSISTENCY FAIL");return 24;}
 for(long cut=0;cut<create_ops;cut++){init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("CREATE CUT PREP FAIL");return 25;}fat32_set_wal(&w);op_count=0;fail_at=cut;(void)fat32_create_file(&d,&i,"/NEW.TXT",create_payload,sizeof(create_payload));fail_at=-1;op_count=0;if(!check_create_state(create_payload,sizeof(create_payload))){printf("CREATE CRASH RECOVERY/CONSISTENCY FAIL cut=%ld\n",cut);return 26;}}
 /* Public VFS O_CREAT -> WAL directory-entry transaction -> VFS write path. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fs_mount_fat32(&d)){puts("VFS CREATE MOUNT FAIL");return 33;}vfs_init();int cfd=vfs_open("/NEW.TXT",VFS_O_CREAT|VFS_O_RDWR,0644);if(cfd<0||vfs_write(cfd,create_payload,sizeof(create_payload))!=(long)sizeof(create_payload)){puts("VFS CREATE/WRITE FAIL");return 34;}vfs_close(cfd);if(!check_create_state(create_payload,sizeof(create_payload))){puts("VFS CREATE FULL CONSISTENCY FAIL");return 35;}
 /* Directory creation and deletion use one WAL transaction each. Validate nested lookup,
  * non-empty directory refusal, empty rmdir, cluster release, and all injected failure cuts. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fs_mount_fat32(&d)){puts("DIR OPS MOUNT FAIL");return 50;}vfs_init();
 if(vfs_mkdir("/QMDIR",0755)!=0){printf("VFS MKDIR FAIL: %s\n",vfs_last_error());return 51;}vfs_stat_t dst;if(vfs_stat("/QMDIR",&dst)!=0||!dst.is_dir){puts("MKDIR STAT FAIL");return 52;}
 int dfd=vfs_open("/QMDIR/CHILD.TXT",VFS_O_CREAT|VFS_O_RDWR,0644);if(dfd<0||vfs_write(dfd,"child",5)!=5){puts("NESTED CREATE FAIL");return 53;}vfs_close(dfd);
 if(vfs_unlink("/QMDIR")!= -39){puts("NONEMPTY RMDIR NOT REJECTED");return 54;}
 if(!full_consistency_check()){puts("DIR CREATE CONSISTENCY FAIL");return 55;}
 if(vfs_unlink("/QMDIR/CHILD.TXT")!=0||vfs_unlink("/QMDIR")!=0){puts("VFS UNLINK/RMDIR FAIL");return 56;}
 if(vfs_stat("/QMDIR",&dst)==0||!full_consistency_check()){puts("DIR DELETE CONSISTENCY FAIL");return 57;}
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("MKDIR CUT PREP FAIL");return 58;}fat32_set_wal(&w);op_count=0;fail_at=1000;if(!fat32_mkdir(&d,&i,"/QMDIR")){puts("MKDIR TRANSACTION FAIL");return 59;}long mkdir_ops=op_count;fail_at=-1;
 for(long cut=0;cut<mkdir_ops;cut++){init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("MKDIR CUT RESET FAIL");return 60;}fat32_set_wal(&w);op_count=0;fail_at=cut;(void)fat32_mkdir(&d,&i,"/QMDIR");fail_at=-1;op_count=0;if(!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){printf("MKDIR CUT WAL REMOUNT FAIL cut=%ld\n",cut);return 61;}fat32_set_wal(&w);bool isdir=false;u32 sz=0;bool exists=fat32_path_info(&d,&i,"/QMDIR",&isdir,&sz);if((exists&&!isdir)||!full_consistency_check()){printf("MKDIR CUT CONSISTENCY FAIL cut=%ld\n",cut);return 62;}}
 /* Unlink crash cuts start from a durable file and may recover either the old file or deletion. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("UNLINK PREP FAIL");return 63;}fat32_set_wal(&w);if(!fat32_create_file(&d,&i,"/DEL.TXT","delete me",9)){puts("UNLINK FILE PREP FAIL");return 64;}if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("UNLINK REMOUNT PREP FAIL");return 65;}fat32_set_wal(&w);op_count=0;fail_at=1000;if(!fat32_unlink(&d,&i,"/DEL.TXT")){puts("UNLINK TRANSACTION FAIL");return 66;}long unlink_ops=op_count;fail_at=-1;
 for(long cut=0;cut<unlink_ops;cut++){init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("UNLINK CUT RESET FAIL");return 67;}fat32_set_wal(&w);if(!fat32_create_file(&d,&i,"/DEL.TXT","delete me",9)){puts("UNLINK CUT FILE PREP FAIL");return 68;}if(!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("UNLINK CUT REMOUNT PREP FAIL");return 69;}fat32_set_wal(&w);op_count=0;fail_at=cut;(void)fat32_unlink(&d,&i,"/DEL.TXT");fail_at=-1;op_count=0;if(!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){printf("UNLINK CUT WAL REMOUNT FAIL cut=%ld\n",cut);return 70;}fat32_set_wal(&w);char out[32]={0};u64 n=0;bool exists=fat32_read_file(&d,&i,"/DEL.TXT",out,sizeof(out),&n);if((exists&&(n!=9||memcmp(out,"delete me",9)))||!full_consistency_check()){printf("UNLINK CUT CONSISTENCY FAIL cut=%ld\n",cut);return 71;}}
 /* Same-directory 8.3 rename is one WAL transaction; injected failures must
  * leave exactly one name visible and preserve the full FAT/reachability graph. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("RENAME PREP FAIL");return 72;}fat32_set_wal(&w);op_count=0;fail_at=1000;if(!fat32_rename(&d,&i,"/TEST.TXT","/RENAMED.TXT")){puts("RENAME TRANSACTION FAIL");return 73;}long rename_ops=op_count;fail_at=-1;op_count=0;
 if(fat32_path_info(&d,&i,"/TEST.TXT",0,0)||!fat32_path_info(&d,&i,"/RENAMED.TXT",0,0)||!full_consistency_check()){puts("RENAME POSTCONDITION FAIL");return 74;}
 if(fat32_rename(&d,&i,"/RENAMED.TXT","/NEW LONG NAME.TXT")){puts("RENAME LFN SHOULD FAIL CLOSED");return 75;}if(!fat32_create_file(&d,&i,"/NEW.TXT","x",1)||fat32_rename(&d,&i,"/RENAMED.TXT","/NEW.TXT")){puts("RENAME DUPLICATE SHOULD FAIL");return 79;}
 for(long cut=0;cut<rename_ops;cut++){init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("RENAME CUT PREP FAIL");return 76;}fat32_set_wal(&w);op_count=0;fail_at=cut;(void)fat32_rename(&d,&i,"/TEST.TXT","/RENAMED.TXT");fail_at=-1;op_count=0;if(!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){printf("RENAME CUT WAL REMOUNT FAIL cut=%ld\n",cut);return 77;}fat32_set_wal(&w);bool old_exists=fat32_path_info(&d,&i,"/TEST.TXT",0,0),new_exists=fat32_path_info(&d,&i,"/RENAMED.TXT",0,0);if(old_exists==new_exists||!full_consistency_check()){printf("RENAME CUT CONSISTENCY FAIL cut=%ld old=%d new=%d\n",cut,old_exists,new_exists);return 78;}}
 /* A committed WAL with a damaged redo image must fail closed before target replay. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("CORRUPT IMAGE PREP FAIL");return 36;}fat32_set_wal(&w);op_count=0;fail_at=10;(void)fat32_create_file(&d,&i,"/NEW.TXT",create_payload,sizeof(create_payload));fail_at=-1;op_count=0;disk[14][17]^=0x80;if(wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("CORRUPT REDO IMAGE ACCEPTED");return 37;}if(disk[48][32]=='N'||!full_consistency_check()){puts("CORRUPT REDO IMAGE MODIFIED TARGETS");return 38;}
 /* Torn-sector writes: half-sector persistence then failure. Recovery must produce
  * a consistent old/new filesystem, or reject a damaged log without modifying targets. */
 long torn_pass=0;for(long cut=0;cut<create_writes;cut++){init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("TORN PREP FAIL");return 27;}fat32_set_wal(&w);op_count=0;write_count=0;tear_at=cut;(void)fat32_create_file(&d,&i,"/NEW.TXT",create_payload,sizeof(create_payload));tear_at=-1;op_count=0;/* If the committed header itself tore, mount must fail closed; otherwise remount/replay. */if(wal_mount(&w,&d,12,WAL_REGION_SECTORS)){fat32_set_wal(&w);if(!full_consistency_check()){printf("TORN RECOVERY CONSISTENCY FAIL cut=%ld\n",cut);return 28;}}else{if(memcmp(disk[48]+32,"NEW",3)==0){puts("TORN LOG FAIL-CLOSED AFTER DIRECTORY PUBLISH");return 29;}if(!full_consistency_check()){printf("TORN FAIL-CLOSED CONSISTENCY FAIL cut=%ld\n",cut);return 30;}}torn_pass++;}
 /* A checksum-damaged committed header is rejected before target replay. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("CORRUPT HEADER PREP FAIL");return 39;}fat32_set_wal(&w);op_count=0;fail_at=10;(void)fat32_create_file(&d,&i,"/NEW.TXT",create_payload,sizeof(create_payload));fail_at=-1;op_count=0;disk[13][508]^=1;if(wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("CORRUPT WAL HEADER ACCEPTED");return 40;}if(disk[48][32]=='N'||!full_consistency_check()){puts("CORRUPT HEADER MODIFIED TARGETS");return 41;}
 /* Corrupt the WAL superblock: it must not mount writable and target sectors stay intact. */
 init_volume();if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)){puts("CORRUPT SUPERBLOCK PREP FAIL");return 31;}disk[12][0]^=0x40;if(wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("CORRUPT SUPERBLOCK ACCEPTED");return 32;}if(memcmp(disk[48],"TEST    TXT",11)!=0||!full_consistency_check()){puts("CORRUPT LOG TARGET DAMAGE");return 33;}
 /* 4.19 directory-chain growth: fill every root slot, then create a file.
  * The new cluster, old-tail link, mirrored FAT entries and entry are one WAL txn. */
 init_volume();for(u32 k=1;k<16;k++){u8*e=disk[48]+k*32;for(u32 z=0;z<11;z++)e[z]=' ';e[0]='F';e[1]=(u8)('A'+k);e[8]='T';e[9]='X';e[10]='T';e[11]=0x20;put32(e+28,0);put16(e+26,0);put16(e+20,0);}
 if(!wal_format(&w,&d,12,WAL_REGION_SECTORS)||!fat32_mount(&d,&i)||!wal_mount(&w,&d,12,WAL_REGION_SECTORS)){puts("DIR GROW PREP FAIL");return 80;}fat32_set_wal(&w);
 if(!fat32_create_file(&d,&i,"/GROW.TXT","growth",7)||!fat32_path_info(&d,&i,"/GROW.TXT",0,0)){puts("DIR GROW CREATE/LOOKUP FAIL");return 81;}
 char growbuf[16]={0};u64 growlen=0;if(!fat32_read_file(&d,&i,"/GROW.TXT",growbuf,sizeof(growbuf),&growlen)||growlen!=7||memcmp(growbuf,"growth",7)){puts("DIR GROW FILE READBACK FAIL");return 86;}
 u32 rootnext=get32(disk[32]+8)&0x0fffffff,rootnext2=get32(disk[40]+8)&0x0fffffff;
 int grow_cons=full_consistency_check();if(rootnext<2||rootnext>=0x0ffffff8||rootnext!=rootnext2||!grow_cons){printf("DIR GROW FAT/CONSISTENCY FAIL next=%u mirror=%u consistency=%d\n",rootnext,rootnext2,grow_cons);return 82;}
 /* The consistency validator must reject each corruption class independently. */
 init_volume();fatent(0,2,2);fatent(1,2,2);if(full_consistency_check()){puts("CYCLE CORRUPTION ACCEPTED");return 83;}
 init_volume();fatent(0,10,0x0fffffff);fatent(1,10,0x0fffffff);if(full_consistency_check()){puts("ORPHAN CLUSTER ACCEPTED");return 84;}
 init_volume();fatent(1,2,0);if(full_consistency_check()){puts("FAT MIRROR MISMATCH ACCEPTED");return 85;}
 printf("FAT32+WAL/VFS TEST: PASS (growth/shrink/create/mkdir/unlink/rename transactions; directory-chain growth; cycle/orphan/FAT-mirror rejection; full FAT-copy/reachability scan; %ld growth + %ld shrink + %ld create + %ld mkdir + %ld unlink failure cuts; %ld partial-sector write cases; WAL corruption fail-closed)\n",total_ops,shrink_ops,create_ops,mkdir_ops,unlink_ops,torn_pass);return 0;}
