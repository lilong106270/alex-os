#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <strings.h>
#define LONGOS_TYPES_TEST
#include "../src/types.h"
#include "../src/vfs.h"
#include "../src/fs.h"

static struct {char name[256]; char data[16384]; u64 size; bool used;} rf[32];
static bool disk=false;
void ramfs_init(void){} u32 ramfs_count(void){u32 n=0;for(int i=0;i<32;i++)if(rf[i].used)n++;return n;}
const char*ramfs_name(u32 n){u32 k=0;for(int i=0;i<32;i++)if(rf[i].used&&k++==n)return rf[i].name;return 0;}
const char*ramfs_data(u32 n){u32 k=0;for(int i=0;i<32;i++)if(rf[i].used&&k++==n)return rf[i].data;return 0;}
u64 ramfs_size(u32 n){u32 k=0;for(int i=0;i<32;i++)if(rf[i].used&&k++==n)return rf[i].size;return 0;}
static int find(const char*n){for(int i=0;i<32;i++)if(rf[i].used&&!strcasecmp(rf[i].name,n))return i;return -1;}
bool ramfs_add(const char*n,const char*d){for(int i=0;i<32;i++)if(!rf[i].used){rf[i].used=true;strncpy(rf[i].name,n,255);strncpy(rf[i].data,d,16383);rf[i].size=strlen(d);return true;}return false;}
bool ramfs_write(const char*n,const char*d){int i=find(n);if(i<0)return ramfs_add(n,d);strncpy(rf[i].data,d,16383);rf[i].data[16383]=0;rf[i].size=strlen(rf[i].data);return true;}
bool ramfs_remove(const char*n){int i=find(n);if(i<0)return false;rf[i].used=false;return true;}
void fs_init(void){disk=false;}
bool fs_mount_ramfs(void){disk=false;return true;} bool fs_mount_fat32(block_device_t*d){(void)d;return false;} bool fs_mount_disk(block_device_t*d){(void)d;return false;}
const fs_info_t*fs_info(void){return 0;} const char*fs_type(void){return "ramfs";} bool fs_is_mounted(void){return true;} bool fs_is_disk(void){return disk;} bool fs_is_disk_writable(void){return false;} bool fs_write_file(const char*n,const void*b,u64 z){(void)n;(void)b;(void)z;return false;} bool fs_write_range(const char*n,u64 o,const void*b,u64 z){(void)n;(void)o;(void)b;(void)z;return false;} bool fs_read_range(const char*n,u64 o,void*b,u64 z,u64*g){(void)n;(void)o;(void)b;(void)z;if(g)*g=0;return false;} bool fs_recover(void){return true;} bool fs_create_file(const char*n,const void*b,u64 z){(void)n;(void)b;(void)z;return false;} bool fs_mkdir(const char*n){(void)n;return false;} bool fs_unlink(const char*n){(void)n;return false;} bool fs_rename(const char*a,const char*b){(void)a;(void)b;return false;} bool fs_path_info(const char*n,bool*d,u32*z){(void)n;(void)d;(void)z;return false;} bool fs_path_info64(const char*n,bool*d,u64*z){(void)n;(void)d;(void)z;return false;} bool fs_path_attr(const char*n,u8*a){(void)n;(void)a;return false;} bool fs_set_attr(const char*n,u8 a){(void)n;(void)a;return false;}
u32 fs_file_count(void){return ramfs_count();}
bool fs_file_info(u32 i,fat32_dirent_t*out){const char*n=ramfs_name(i);if(!n)return false;strncpy(out->name,n,63);out->name[63]=0;out->size=(u32)ramfs_size(i);out->attr=0;return true;}
bool fs_list(const char*p,u32 idx,fat32_dirent_t*out){(void)p;return fs_file_info(idx,out);} /* L5: vfs_list() routes here; the ramfs stub lists its flat namespace */
bool fs_read_file(const char*n,void*out,u64 cap,u64*outn){int i=find(n);if(i<0)return false;if(outn)*outn=rf[i].size;if(cap<rf[i].size)return false;memcpy(out,rf[i].data,rf[i].size);return true;}
int main(void){vfs_init();int fd=vfs_open("/hello.txt",VFS_O_CREAT|VFS_O_RDWR,0644);if(fd<0){puts("open FAIL");return 1;}char m[600];for(int i=0;i<600;i++)m[i]=(char)('a'+i%26);if(vfs_write(fd,m,sizeof(m))!=(long)sizeof(m)){puts("write FAIL");return 2;}if(vfs_lseek(fd,0,VFS_SEEK_SET)!=0){puts("seek FAIL");return 3;}char b[700]={0};long n=vfs_read(fd,b,sizeof(b));if(n!=(long)sizeof(m)||memcmp(b,m,sizeof(m))){puts("read FAIL");return 4;}if(vfs_close(fd)!=0){puts("close FAIL");return 5;}if(vfs_cache_count()==0||vfs_journal_count()==0){puts("cache/journal FAIL");return 6;}if(vfs_sync()!=0||vfs_journal_count()!=0){puts("sync FAIL");return 7;}puts("VFS HOST TEST: PASS");return 0;}
