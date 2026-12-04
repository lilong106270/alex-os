#include "fs.h"
#include "ramfs.h"
#include "gpt.h"
#include "wal.h"
#include "sched.h"
#include "serial.h"
/* A-7: the storage stack below fs (block drivers + fat32/exfat) is
   not reentrant. A device read submits a command and polls a shared
   completion queue; two concurrent readers can consume each other's
   completions and copy out stale buffers (observed live: two pipeline
   children exec'ing simultaneously corrupted one child's libc pages -
   BoringSSL's FIPS self-check failed on the second child). Serialize
   every fs data-path operation with a recursive sleep mutex. Holders
   always finish (storage is polled), waiters yield; the claim word is
   a hardware test-and-set so the mutex is SMP-sound. */
static volatile int fs_mtx_gate;
static volatile int fs_mtx_owner = -1;
static volatile int fs_mtx_depth;
static void fs_lock(void){
 int me = sched_current_tid();
 for(;;){
  while(__sync_lock_test_and_set(&fs_mtx_gate, 1)) { }
  if(fs_mtx_owner == me){ fs_mtx_depth++; __sync_lock_release(&fs_mtx_gate); return; }
  if(fs_mtx_owner == -1){ fs_mtx_owner = me; fs_mtx_depth = 1; __sync_lock_release(&fs_mtx_gate); return; }
  /* o90: dead-owner steal — a thread SIGKILLed mid-fs-op (e.g. a Go
     process QUIT-dumped then SIGKILLed while inside fstatat) never
     unlocks; its tid stays owner forever and every later fs op sleeps
     forever. A zombie (2) never runs again and an empty slot (0) means
     the owner is gone, so steal the lock. A live reused slot reads
     1/3/4 and is never stolen. */
  if(fs_mtx_owner != me && (sched_state_of(fs_mtx_owner) == 0 || sched_state_of(fs_mtx_owner) == 2)){ fs_mtx_owner = me; fs_mtx_depth = 1; __sync_lock_release(&fs_mtx_gate); return; }
  __sync_lock_release(&fs_mtx_gate);
  thread_sleep_ticks(1);   /* o90: sleep, don't yield-spin (IF=0 tick starvation) */
 }
}
static void fs_unlock(void){
 while(__sync_lock_test_and_set(&fs_mtx_gate, 1)) { }
 if(fs_mtx_owner == sched_current_tid() && --fs_mtx_depth <= 0){ fs_mtx_depth = 0; fs_mtx_owner = -1; }
 __sync_lock_release(&fs_mtx_gate);
}
static fs_info_t info; static bool mounted,disk_mode; static block_device_t *disk; static block_device_t part; static fat32_info_t fi; static exfat_info_t xi; static ext2_info_t ei; static int vol_fmt; /* 0=fat32, 1=exfat, 2=ext2 */
static wal_t disk_wal; static bool disk_writable; static u32 mounted_disk_id; static bool wal_on_exfat;
/* Mount quality of the current system volume: 0 none, 1 FAT32
 * read-only, 2 exFAT read-only, 3 writable (WAL). fs_mount_disk never
 * replaces a mounted volume with a strictly worse one - with several
 * disks attached, a late-enumerated ESP must not shadow the data
 * volume found earlier. */
static int mount_quality;
u32 fs_mounted_disk_id(void){return mounted_disk_id;}
bool fs_is_exfat(void){return mounted&&disk_mode&&vol_fmt==1;} u64 fs_part_sectors(void){ if(!mounted || vol_fmt != 2) return 0; return part.block_count * (part.block_size / 512); }
bool fs_is_ext2(void){return mounted&&disk_mode&&vol_fmt==2;}
void fs_init(void){ramfs_init();info=(fs_info_t){"ramfs",false,RAMFS_MAX_FILES*4096,0};info.free_bytes=info.total_bytes;mounted=true;disk_mode=false;disk=0;disk_writable=false;vol_fmt=0;mount_quality=0;fat32_set_wal(0);exfat_set_wal(0);wal_on_exfat=false;}
bool fs_mount_ramfs(void){fs_init();return true;}
bool fs_mount_fat32(block_device_t*d){if(!d)return false;mounted_disk_id=d->id;if(!fat32_mount(d,&fi))return false;part=*d;disk=&part;disk_writable=false;vol_fmt=0;fat32_set_wal(0);exfat_set_wal(0);wal_on_exfat=false;if(fi.reserved>=12u+WAL_REGION_SECTORS&&!(fi.fsinfo_sector>=12u&&fi.fsinfo_sector<12u+WAL_REGION_SECTORS)&&!(fi.backup_boot_sector>=12u&&fi.backup_boot_sector<12u+WAL_REGION_SECTORS)&&wal_mount(&disk_wal,&part,12,WAL_REGION_SECTORS)){fat32_set_wal(&disk_wal);disk_writable=true;}info=(fs_info_t){"fat32",!disk_writable,(u64)fi.total_sectors*512,0};mount_quality=disk_writable?3:1;mounted=true;disk_mode=true;return true;}
static bool wal_ok_for(block_device_t*pd,fat32_info_t*ci,wal_t*tw){return ci->reserved>=12u+WAL_REGION_SECTORS&&!(ci->fsinfo_sector>=12u&&ci->fsinfo_sector<12u+WAL_REGION_SECTORS)&&!(ci->backup_boot_sector>=12u&&ci->backup_boot_sector<12u+WAL_REGION_SECTORS)&&wal_mount(tw,pd,12,WAL_REGION_SECTORS);}
bool fs_mount_disk(block_device_t*d){
 if(!d)return false;
 /* Partition preference, best first: a FAT32 volume carrying a valid
    WAL (the Alex OS data volume - an ESP on the same or another disk
    must never shadow it), then the first exFAT partition (data
    volumes since O53; read-only for now), then the first plain FAT32
    partition. The winning mount is redone against the static
    part/wal so their internal device pointers are the final ones. */
 int chosen=-1,fb_fat=-1,fb_ex=-1,fb_e2=-1;u64 chosen_secs=0,fb_fat_secs=0,fb_ex_secs=0,fb_e2_secs=0;
 for(u32 idx=0;idx<8;idx++){
  gpt_partition_t p;if(!gpt_find_nth(d,idx,&p))break;
  block_device_t cand;if(!gpt_make_partition_device(d,&p,&cand))continue;
  fat32_info_t ci;exfat_info_t xt;ext2_info_t et2;
  if(fat32_mount(&cand,&ci)){
   wal_t tw;if(wal_ok_for(&cand,&ci,&tw)){chosen=(int)idx;chosen_secs=p.sectors;break;}
   if(fb_fat<0){fb_fat=(int)idx;fb_fat_secs=p.sectors;}
  }else if(exfat_mount(&cand,&xt)){
   if(fb_ex<0){fb_ex=(int)idx;fb_ex_secs=p.sectors;}
  }else if(ext2_mount(&cand,&et2)){
   if(fb_e2<0){fb_e2=(int)idx;fb_e2_secs=p.sectors;}
  }
 }
 int pick,pfmt,qual;u64 pick_secs;
 if(chosen>=0){pick=chosen;pfmt=0;qual=3;pick_secs=chosen_secs;}
 else if(fb_ex>=0){pick=fb_ex;pfmt=1;qual=2;pick_secs=fb_ex_secs;}
 else if(fb_e2>=0){pick=fb_e2;pfmt=2;qual=2;pick_secs=fb_e2_secs;}
 else if(fb_fat>=0){pick=fb_fat;pfmt=0;qual=1;pick_secs=fb_fat_secs;}
 else return false;
 if(disk_mode&&qual<mount_quality)return true;  /* a better volume is already the system volume */
 gpt_partition_t p;if(!gpt_find_nth(d,(u32)pick,&p))return false;
 if(!gpt_make_partition_device(d,&p,&part))return false;
 disk=&part;disk_writable=false;fat32_set_wal(0);exfat_set_wal(0);wal_on_exfat=false;
 if(pfmt==0){
  if(!fat32_mount(&part,&fi))return false;
  vol_fmt=0;
  if(chosen>=0&&wal_ok_for(&part,&fi,&disk_wal)){fat32_set_wal(&disk_wal);disk_writable=true;}
  info=(fs_info_t){"fat32-gpt",!disk_writable,(u64)pick_secs*512,0};
 }else if(pfmt==1){
  if(!exfat_mount(&part,&xi))return false;
  vol_fmt=1;
  /* O53 phase 2b: an exFAT volume is writable only with a valid
   * /ALEXWAL journal (contiguous, >= WAL_REGION_SECTORS). Without
   * one it mounts read-only; fs_exfat_provision_wal() creates it. */
  disk_writable=false;
  { u32 wf;u64 wsz;bool wnf;
    if(exfat_locate_alexwal(&part,&xi,&wf,&wsz,&wnf)&&wnf&&wsz>=(u64)WAL_REGION_SECTORS*512){
     u64 start=(u64)xi.heap_lba+(u64)(wf-2)*xi.sectors_per_cluster;
     if(wal_mount(&disk_wal,&part,start,WAL_REGION_SECTORS)){exfat_set_wal(&disk_wal);wal_on_exfat=true;disk_writable=true;}
    } }
  info=(fs_info_t){"exfat-gpt",!disk_writable,(u64)pick_secs*512,0};
 }else{
  if(!ext2_mount(&part,&ei))return false;
  vol_fmt=2;
  { ext2_fsck_t fc; ext2_fsck_lite(&part,&ei,true,&fc); }   /* o119: fsck-lite at mount */
  disk_writable=true;   /* P2 step 2 (o79): native ext2 write path, no WAL needed */
  info=(fs_info_t){"ext2-gpt",false,(u64)pick_secs*512,0};
 }
 mounted_disk_id=d->id;
 mount_quality=disk_writable?3:qual;
 mounted=true;disk_mode=true;return true;
}
const fs_info_t*fs_info(void){return mounted?&info:0;}const char*fs_type(void){return mounted?info.name:"none";}bool fs_is_mounted(void){return mounted;}bool fs_is_disk(void){return mounted&&disk_mode;} bool fs_is_disk_writable(void){return mounted&&disk_mode&&disk_writable;} bool fs_write_file_impl(const char*n,const void*b,u64 z){if(vol_fmt==2)return disk_mode&&disk_writable&&ext2_write_file(disk,&ei,n,b,z);return disk_mode&&disk_writable&&(vol_fmt==1?exfat_write_file(disk,&xi,n,b,z):fat32_write_file(disk,&fi,n,b,z));} bool fs_write_range_impl(const char*n,u64 off,const void*b,u64 z){if(vol_fmt==2)return disk_mode&&disk_writable&&ext2_write_range(disk,&ei,n,off,b,z);return disk_mode&&disk_writable&&(vol_fmt==1?exfat_write_range(disk,&xi,n,off,b,z):fat32_write_range(disk,&fi,n,off,b,z));} bool fs_recover_impl(void){if(!disk_mode)return true;if(vol_fmt==2)return true;if(vol_fmt==1)return wal_on_exfat?wal_recover(&disk_wal):true;return wal_recover(&disk_wal);}
bool fs_exfat_provision_wal_impl(void){
 if(!disk_mode||vol_fmt!=1||disk_writable)return false;
 u32 first;if(!exfat_provision_wal(disk,&xi,&first))return false;
 u64 start=(u64)xi.heap_lba+(u64)(first-2)*xi.sectors_per_cluster;
 if(!wal_mount(&disk_wal,disk,start,WAL_REGION_SECTORS))return false;
 exfat_set_wal(&disk_wal);wal_on_exfat=true;disk_writable=true;info.readonly=false;mount_quality=3;
 return true;
} bool fs_read_range_impl(const char*n,u64 off,void*b,u64 z,u64*outn){if(vol_fmt==2)return disk_mode&&ext2_read_range(disk,&ei,n,off,b,z,outn);return disk_mode&&(vol_fmt==1?exfat_read_range(disk,&xi,n,off,b,z,outn):fat32_read_range(disk,&fi,n,off,b,z,outn));} bool fs_create_file_impl(const char*n,const void*b,u64 z){if(vol_fmt==2)return disk_mode&&disk_writable&&ext2_create_file(disk,&ei,n,b,z);return disk_mode&&disk_writable&&(vol_fmt==1?exfat_create_file(disk,&xi,n,b,z):fat32_create_file(disk,&fi,n,b,z));} bool fs_mkdir_impl(const char*n){if(vol_fmt==2)return disk_mode&&disk_writable&&ext2_mkdir(disk,&ei,n);return disk_mode&&disk_writable&&(vol_fmt==1?exfat_mkdir(disk,&xi,n):fat32_mkdir(disk,&fi,n));} bool fs_unlink_impl(const char*n){if(vol_fmt==2)return disk_mode&&disk_writable&&ext2_unlink(disk,&ei,n);return disk_mode&&disk_writable&&(vol_fmt==1?exfat_unlink(disk,&xi,n):fat32_unlink(disk,&fi,n));} bool fs_rename_impl(const char*a,const char*b){if(vol_fmt==2)return disk_mode&&disk_writable&&ext2_rename(disk,&ei,a,b);return disk_mode&&disk_writable&&(vol_fmt==1?exfat_rename(disk,&xi,a,b):fat32_rename(disk,&fi,a,b));} bool fs_path_info_impl(const char*n,bool*dir,u32*size){u64 s=0;bool ok=fs_path_info64(n,dir,&s);if(ok&&size)*size=s>0xFFFFFFFFu?0xFFFFFFFFu:(u32)s;return ok;}
bool fs_path_info64_impl(const char*n,bool*dir,u64*size){
 if(!disk_mode)return false;
 if(vol_fmt==2)return ext2_path_info(disk,&ei,n,dir,size);
 if(vol_fmt==1)return exfat_path_info(disk,&xi,n,dir,size);
 u32 s32=0;bool ok=fat32_path_info(disk,&fi,n,dir,&s32);if(ok&&size)*size=s32;return ok;
}
bool fs_path_stat_impl(const char*n,bool follow,u64*ino,u32*mode,u64*size,u32*nlink,bool*dir,u64*at,u64*mt,u64*ct,u32*uid,u32*gid,int*errp){if(uid)*uid=0;if(gid)*gid=0;if(errp)*errp=2;if(vol_fmt!=2||!disk_mode)return false;return ext2_path_stat(disk,&ei,n,follow,ino,mode,size,nlink,dir,at,mt,ct,uid,gid,errp);}   /* o104hunt: uid/gid/errp */
bool fs_readlink_impl(const char*n,char*buf,u32 cap,u32*outn){if(vol_fmt!=2||!disk_mode)return false;return ext2_readlink(disk,&ei,n,buf,cap,outn);}
bool fs_readlink_e_impl(const char*n,char*buf,u32 cap,u32*outn,int*errp){if(vol_fmt!=2||!disk_mode){if(errp)*errp=2;return false;}return ext2_readlink_e(disk,&ei,n,buf,cap,outn,errp);}
bool fs_symlink_impl(const char*target,const char*linkpath){if(vol_fmt!=2)return false;return disk_mode&&disk_writable&&ext2_symlink(disk,&ei,target,linkpath);} bool fs_create_sock_impl(const char*n){if(vol_fmt!=2)return false;return disk_mode&&disk_writable&&ext2_create_sock(disk,&ei,n);}
bool fs_link_impl(const char*a,const char*b){if(vol_fmt!=2)return false;return disk_mode&&disk_writable&&ext2_link(disk,&ei,a,b);}
bool fs_chmod_mode_impl(const char*n,u32 mode){if(vol_fmt!=2)return false;return disk_mode&&disk_writable&&ext2_chmod(disk,&ei,n,mode);}
bool fs_utimens_impl(const char*n,bool follow,u64 a,u64 m){if(vol_fmt!=2)return false;return disk_mode&&disk_writable&&ext2_utimens(disk,&ei,n,follow,a,m);}
bool fs_chown_owner_impl(const char*n,bool follow,u32 uid,u32 gid){if(vol_fmt!=2)return false;return disk_mode&&disk_writable&&ext2_chown(disk,&ei,n,follow,uid,gid);}
bool fs_truncate_file_impl(const char*n,u64 len){if(vol_fmt!=2)return false;return disk_mode&&disk_writable&&ext2_truncate_file(disk,&ei,n,len);}
bool fs_path_attr_impl(const char*n,u8*attr){
 if(!disk_mode)return false;
 if(vol_fmt==1){if(!n||!attr)return false;return exfat_path_attr(disk,&xi,n,attr);}
 if(vol_fmt==2){if(!n||!attr)return false;return ext2_path_attr(disk,&ei,n,attr);}
 return fat32_path_attr(disk,&fi,n,attr);
}
bool fs_set_attr_impl(const char*n,u8 attr){if(vol_fmt==2)return false;return disk_mode&&disk_writable&&(vol_fmt==1?exfat_set_attr(disk,&xi,n,attr):fat32_set_attr(disk,&fi,n,attr));}
static void dirent_convert(const exfat_dirent_t*e,fat32_dirent_t*out){u32 k=0;while(e->name[k]&&k<127){out->name[k]=e->name[k];k++;}out->name[k]=0;out->size=e->size>0xFFFFFFFFu?0xFFFFFFFFu:(u32)e->size;out->attr=e->attr;}
u32 fs_file_count_impl(void){if(!disk_mode)return ramfs_count();if(vol_fmt==2)return ext2_file_count(disk,&ei);return vol_fmt==1?exfat_file_count(disk,&xi):fat32_file_count(disk,&fi);}
bool fs_file_info_impl(u32 i,fat32_dirent_t*out){if(disk_mode){if(vol_fmt==2)return ext2_list(disk,&ei,i,out);if(vol_fmt==1){exfat_dirent_t e;if(!exfat_list(disk,&xi,i,&e))return false;dirent_convert(&e,out);return true;}return fat32_list(disk,&fi,i,out);}if(!out||i>=ramfs_count())return false;const char*n=ramfs_name(i);const char*d=ramfs_data(i);u32 k=0;while(n&&n[k]&&k<63){out->name[k]=n[k];k++;}out->name[k]=0;out->size=(u32)ramfs_size(i);out->attr=0;return true;}
bool fs_read_file_impl(const char*n,void*out,u64 cap,u64*outn){if(disk_mode){if(vol_fmt==2)return ext2_read_file(disk,&ei,n,out,cap,outn);return vol_fmt==1?exfat_read_file(disk,&xi,n,out,cap,outn):fat32_read_file(disk,&fi,n,out,cap,outn);}const char*d=0;for(u32 i=0;i<ramfs_count();i++){const char*x=ramfs_name(i);u32 k=0;while(x&&n&&x[k]&&n[k]&&x[k]==n[k])k++;if(x&&n&&x[k]==0&&n[k]==0){d=ramfs_data(i);break;}}if(!d){if(outn)*outn=0;return false;}u64 sz=0;while(d[sz])sz++;u64 take=sz<cap?sz:cap;for(u64 i=0;i<take;i++)((u8*)out)[i]=(u8)d[i];if(outn)*outn=take;return take==sz;}
bool fs_list_impl(const char*path,u32 idx,fat32_dirent_t*out){if(disk_mode){if(vol_fmt==2)return ext2_list_dir(disk,&ei,path,idx,out);if(vol_fmt==1){exfat_dirent_t e;if(!exfat_list_dir(disk,&xi,path,idx,&e))return false;dirent_convert(&e,out);return true;}return fat32_list_dir(disk,&fi,path,idx,out);}if(!path||path[0]!='/'||path[1])return false;return fs_file_info(idx,out);}

/* Serialized public entry points (see the A-7 note at fs_lock). */
bool fs_write_file(const char*n,const void*b,u64 z){ fs_lock(); bool r = fs_write_file_impl(n,b,z); fs_unlock(); return r; }
bool fs_write_range(const char*n,u64 off,const void*b,u64 z){ fs_lock(); bool r = fs_write_range_impl(n,off,b,z); fs_unlock(); return r; }
bool fs_recover(void){ fs_lock(); bool r = fs_recover_impl(); fs_unlock(); return r; }
bool fs_exfat_provision_wal(void){ fs_lock(); bool r = fs_exfat_provision_wal_impl(); fs_unlock(); return r; }
bool fs_read_range(const char*n,u64 off,void*b,u64 z,u64*outn){ fs_lock(); bool r = fs_read_range_impl(n,off,b,z,outn); fs_unlock(); return r; }
bool fs_create_file(const char*n,const void*b,u64 z){ fs_lock(); bool r = fs_create_file_impl(n,b,z); fs_unlock(); if(r) lx_notify_dir_ev(0x100, n, 0); return r; }
bool fs_mkdir(const char*n){ fs_lock(); bool r = fs_mkdir_impl(n); fs_unlock(); if(r) lx_notify_dir_ev(0x100 | 0x40000000, n, 0); return r; }
bool fs_unlink(const char*n){ fs_lock(); bool r = fs_unlink_impl(n); fs_unlock(); if(r){ lx_notify_dir_ev(0x200, n, 0); lx_notify_delete_self(n); } return r; }
bool fs_rename(const char*a,const char*b){ fs_lock(); bool r = fs_rename_impl(a,b); fs_unlock(); if(r) lx_notify_rename(a, b); return r; }
bool fs_path_stat(const char*n,bool follow,u64*ino,u32*mode,u64*size,u32*nlink,bool*dir,u64*at,u64*mt,u64*ct,u32*uid,u32*gid,int*errp){ fs_lock(); bool r = fs_path_stat_impl(n,follow,ino,mode,size,nlink,dir,at,mt,ct,uid,gid,errp); fs_unlock(); return r; }
bool fs_readlink(const char*n,char*buf,u32 cap,u32*outn){ fs_lock(); bool r = fs_readlink_impl(n,buf,cap,outn); fs_unlock(); return r; }
bool fs_readlink_e(const char*n,char*buf,u32 cap,u32*outn,int*errp){ fs_lock(); bool r = fs_readlink_e_impl(n,buf,cap,outn,errp); fs_unlock(); return r; }
bool fs_symlink(const char*target,const char*linkpath){ fs_lock(); bool r = fs_symlink_impl(target,linkpath); fs_unlock(); if(r) lx_notify_dir_ev(0x100, linkpath, 0); return r; }
bool fs_create_sock(const char*n){ fs_lock(); bool r = fs_create_sock_impl(n); fs_unlock(); return r; } bool fs_create_fifo_impl(const char*n,u32 pm){if(vol_fmt!=2)return false;return disk_mode&&disk_writable&&ext2_create_fifo(disk,&ei,n,pm);} bool fs_create_fifo(const char*n,u32 pm){ fs_lock(); bool r = fs_create_fifo_impl(n,pm); fs_unlock(); return r; }
bool fs_link(const char*a,const char*b){ fs_lock(); bool r = fs_link_impl(a,b); fs_unlock(); if(r) lx_notify_dir_ev(0x100, b, 0); return r; }
bool fs_chmod_mode(const char*n,u32 mode){ fs_lock(); bool r = fs_chmod_mode_impl(n,mode); fs_unlock(); return r; }
bool fs_utimens(const char*n,bool follow,u64 a,u64 m){ fs_lock(); bool r = fs_utimens_impl(n,follow,a,m); fs_unlock(); return r; }
bool fs_chown_owner(const char*n,bool follow,u32 uid,u32 gid){ fs_lock(); bool r = fs_chown_owner_impl(n,follow,uid,gid); fs_unlock(); return r; }
bool fs_truncate_file(const char*n,u64 len){ fs_lock(); bool r = fs_truncate_file_impl(n,len); fs_unlock(); return r; }
bool fs_path_info(const char*n,bool*dir,u32*size){ fs_lock(); bool r = fs_path_info_impl(n,dir,size); fs_unlock(); return r; }
bool fs_path_info64(const char*n,bool*dir,u64*size){ fs_lock(); bool r = fs_path_info64_impl(n,dir,size); fs_unlock(); return r; }
bool fs_path_attr(const char*n,u8*attr){ fs_lock(); bool r = fs_path_attr_impl(n,attr); fs_unlock(); return r; }
bool fs_set_attr(const char*n,u8 attr){ fs_lock(); bool r = fs_set_attr_impl(n,attr); fs_unlock(); return r; }
bool fs_file_info(u32 i,fat32_dirent_t*out){ fs_lock(); bool r = fs_file_info_impl(i,out); fs_unlock(); return r; }
bool fs_read_file(const char*n,void*out,u64 cap,u64*outn){ fs_lock(); bool r = fs_read_file_impl(n,out,cap,outn); fs_unlock(); return r; }
bool fs_list(const char*path,u32 idx,fat32_dirent_t*out){ fs_lock(); bool r = fs_list_impl(path,idx,out); fs_unlock(); return r; }
bool fs_list_scan_impl(const char*path,u32 skip,void*ctx,bool (*emit)(void*,const fat32_dirent_t*,u32)){
 if(disk_mode && vol_fmt==2) return ext2_list_scan(disk,&ei,path,skip,ctx,emit);
 fat32_dirent_t ent; u32 idx = skip;   /* FAT/exFAT/ramfs: per-index fallback (their dirs are small) */
 for(;;){
  if(!fs_list_impl(path, idx, &ent)) return true;
  if(!emit(ctx, &ent, idx)) return false;
  idx++;
 }
}
bool fs_list_scan(const char*path,u32 skip,void*ctx,bool (*emit)(void*,const fat32_dirent_t*,u32)){ fs_lock(); bool r = fs_list_scan_impl(path,skip,ctx,emit); fs_unlock(); return r; }
u32 fs_file_count(void){ fs_lock(); u32 r = fs_file_count_impl(); fs_unlock(); return r; }
