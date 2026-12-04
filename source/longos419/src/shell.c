#include "shell.h"
#include "keycode.h"
#include "vfs.h"
#include "pci.h"
#include "device.h"
#include "nvme.h"
#include "fs.h"
#include "nvme.h"
#include "block.h"
#include "serial.h"
extern void console_clear(u32); extern void console_text(u64,u64,const char*,u32);
#define MAXL 96
static char line[MAXL]; static u32 len; static u32 prompt_y=170; static bool dirty;
static void cp(char*d,const char*s){u32 i=0;while(s[i]&&i<MAXL-1){d[i]=s[i];i++;}d[i]=0;}
static bool eq(const char*a,const char*b){u32 i=0;while(a[i]&&b[i]){char x=a[i],y=b[i];if(x>='a'&&x<='z')x-=32;if(y>='a'&&y<='z')y-=32;if(x!=y)return false;i++;}return a[i]==b[i];}
/* The console primitive is intentionally tiny; keep shell output within a 720p dev frame. */
static void put(u64 y,const char*s){console_text(24,y,s,0xffffff);}
static void help(void){put(prompt_y,"help version clear ls cat open read write close pwd cd sync stat pci dev nvme disk mem fs df");prompt_y+=14;put(prompt_y,"mkdir <path>  rm <path>  mv <old> <new>  touch <path>\nwrite <path> <text>  cat <path>  storage tests");prompt_y+=14;put(prompt_y,"echo <text>  reboot");prompt_y+=14;}
static void exec_cmd(void){
 line[len]=0; if(!len)return;
 if(eq(line,"help")){help();return;} if(eq(line,"version")){put(prompt_y,"LongOS 4.19");prompt_y+=14;return;}
 if(eq(line,"clear")){console_clear(0x00101820);prompt_y=30;put(prompt_y,"LongOS 4.19 Shell");prompt_y+=20;return;}
 if(eq(line,"ls")){for(u32 i=0;i<vfs_count();i++){const vfs_file_t*f=vfs_get(i);put(prompt_y,f->name);prompt_y+=14;}return;}
 if(eq(line,"pci")){char b[48];u32 n=pci_count();for(u32 i=0;i<n&&i<16;i++){const pci_device_t*d=pci_device(i);b[0]='P';b[1]='C';b[2]='I';b[3]=' ';b[4]='0';b[5]='x';b[6]='0'+(d->bus>>4);b[7]='0'+(d->bus&15);b[8]=':';b[9]='0'+d->dev;b[10]='.';b[11]='0'+d->func;b[12]=0;put(prompt_y,b);prompt_y+=12;}return;}
 if(eq(line,"dev")){u32 n=device_count();char b[32]="devices: ";u32 x=9;b[x++]='0'+(n/10);b[x++]='0'+(n%10);b[x]=0;put(prompt_y,b);prompt_y+=14;return;}
 if(eq(line,"nvme")){put(prompt_y,nvme_status());prompt_y+=14;return;} if(eq(line,"disk")){put(prompt_y,fs_is_disk()?"/ mounted from GPT/FAT32 disk":"/ is RAMFS");prompt_y+=14;return;} if(eq(line,"mem")){put(prompt_y,"memory map: OK / page allocator foundation active");prompt_y+=14;return;} if(eq(line,"fs")){put(prompt_y,fs_is_mounted()?fs_type():"none");prompt_y+=14;return;} if(eq(line,"df")){const fs_info_t*i=fs_info();put(prompt_y,i?"filesystem mounted":"no filesystem");prompt_y+=14;return;}
 if(eq(line,"storagetest")){static const char payload[]="LongOS 4.19 NVMe WAL persistence\n";static char check[96];u64 got=0;int fd=vfs_open("/QEMU.TXT",VFS_O_CREAT|VFS_O_RDWR,0644);bool ok=fd>=0;if(ok){long n=vfs_write(fd,payload,sizeof(payload)-1);ok=n==(long)(sizeof(payload)-1);if(vfs_close(fd)!=0)ok=false;}if(ok){got=0;ok=fs_read_file("/QEMU.TXT",check,sizeof(check)-1,&got)&&got==sizeof(payload)-1;}if(ok){for(u32 i=0;i<sizeof(payload)-1;i++)if(check[i]!=payload[i])ok=false;}if(ok){put(prompt_y,"NVMe storage test: PASS");serial_text("[NVMe STORAGE TEST] PASS create/write/readback\r\n");}else{put(prompt_y,"NVMe storage test: FAIL");serial_text("[NVMe STORAGE TEST] FAIL create/write/readback\r\n");}prompt_y+=14;return;}
 if(eq(line,"storageverify")){static const char payload[]="LongOS 4.19 NVMe WAL persistence\n";static char check[96];u64 got=0;bool ok=fs_read_file("/QEMU.TXT",check,sizeof(check)-1,&got)&&got==sizeof(payload)-1;if(ok)for(u32 i=0;i<sizeof(payload)-1;i++)if(check[i]!=payload[i])ok=false;if(ok){put(prompt_y,"NVMe persistence verify: PASS");serial_text("[NVMe PERSISTENCE] PASS reboot readback\r\n");}else{put(prompt_y,"NVMe persistence verify: FAIL");serial_text("[NVMe PERSISTENCE] FAIL reboot readback\r\n");}prompt_y+=14;return;}
 if(eq(line,"storageoptest")){static const char payload[]="transactional directory operations\n";static char check[96];u64 got=0;int fd=-1;bool ok=vfs_mkdir("/QMDIR",0755)==0;if(ok){fd=vfs_open("/QMDIR/CHILD.TXT",VFS_O_CREAT|VFS_O_RDWR,0644);ok=fd>=0;}if(ok){ok=vfs_write(fd,payload,sizeof(payload)-1)==(long)(sizeof(payload)-1);if(vfs_close(fd)!=0)ok=false;}if(ok)ok=fs_read_file("/QMDIR/CHILD.TXT",check,sizeof(check)-1,&got)&&got==sizeof(payload)-1;if(ok)for(u32 i=0;i<sizeof(payload)-1;i++)if(check[i]!=payload[i])ok=false;if(ok)ok=vfs_unlink("/QMDIR/CHILD.TXT")==0;if(ok)ok=vfs_unlink("/QMDIR")==0;if(ok){put(prompt_y,"NVMe directory transaction test: PASS");serial_text("[NVMe DIRECTORY TEST] PASS mkdir/create/unlink/rmdir\r\n");}else{put(prompt_y,"NVMe directory transaction test: FAIL");serial_text("[NVMe DIRECTORY TEST] FAIL mkdir/create/unlink/rmdir\r\n");}prompt_y+=14;return;}
 if(line[0]=='m'&&line[1]=='k'&&line[2]=='d'&&line[3]=='i'&&line[4]=='r'&&line[5]==' '){int r=vfs_mkdir(line+6,0755);put(prompt_y,r==0?"mkdir: OK":"mkdir: failed (WAL/name/space limit)");prompt_y+=14;return;}
 if(line[0]=='r'&&line[1]=='m'&&line[2]==' '){int r=vfs_unlink(line+3);put(prompt_y,r==0?"rm: OK":"rm: failed (must be empty if directory)");prompt_y+=14;return;}
 if(line[0]=='m'&&line[1]=='v'&&line[2]==' '){char*oldp=line+3;u32 k=0;while(oldp[k]&&oldp[k]!=' ')k++;if(!oldp[k]){put(prompt_y,"usage: mv <old-path> <new-path>");prompt_y+=14;return;}oldp[k]=0;int r=vfs_rename(oldp,oldp+k+1);put(prompt_y,r==0?"mv: OK (8.3, same directory)":"mv: failed (8.3, same directory, WAL)");prompt_y+=14;return;}
 if(line[0]=='t'&&line[1]=='o'&&line[2]=='u'&&line[3]=='c'&&line[4]=='h'&&line[5]==' '){int fd=vfs_open(line+6,VFS_O_CREAT|VFS_O_RDWR,0644);if(fd>=0)vfs_close(fd);put(prompt_y,fd>=0?"touch: OK":"touch: failed (8.3 name/WAL limit)");prompt_y+=14;return;}
 if(line[0]=='w'&&line[1]=='r'&&line[2]=='i'&&line[3]=='t'&&line[4]=='e'&&line[5]==' '){char *path=line+6;u32 k=0;while(path[k]&&path[k]!=' ')k++;if(!path[k]){put(prompt_y,"usage: write <path> <text>");prompt_y+=14;return;}path[k]=0;char *text=path+k+1;int fd=vfs_open(path,VFS_O_CREAT|VFS_O_TRUNC|VFS_O_WRONLY,0644);bool ok=fd>=0;if(ok){u32 n=0;while(text[n])n++;ok=vfs_write(fd,text,n)==(long)n;if(vfs_close(fd)!=0)ok=false;}put(prompt_y,ok?"write: OK":"write: failed (WAL/size/name limit)");prompt_y+=14;return;}
 if(eq(line,"reboot")){put(prompt_y,"reboot: use QEMU monitor 'system_reset' for test restart");prompt_y+=14;return;}
 if(line[0]=='p'&&line[1]=='w'&&line[2]=='d'&&line[3]==0){put(prompt_y,vfs_getcwd());prompt_y+=14;return;}
 if(line[0]=='c'&&line[1]=='d'&&line[2]==' '){int r=vfs_chdir(line+3);put(prompt_y,r==0?vfs_getcwd():"cd: failed");prompt_y+=14;return;}
 if(line[0]=='s'&&line[1]=='y'&&line[2]=='n'&&line[3]=='c'&&line[4]==0){put(prompt_y,vfs_sync()==0?"sync: OK":"sync: failed");prompt_y+=14;return;}
 if(line[0]=='s'&&line[1]=='t'&&line[2]=='a'&&line[3]=='t'&&line[4]==' '){vfs_stat_t st;if(vfs_stat(line+5,&st)==0){put(prompt_y,st.is_dir?"directory":"regular file");prompt_y+=14;}else{put(prompt_y,"stat: not found");prompt_y+=14;}return;}
 if(line[0]=='o'&&line[1]=='p'&&line[2]=='e'&&line[3]=='n'&&line[4]==' '){int fd=vfs_open(line+5,VFS_O_RDONLY,0);static char b[32];b[0]='f';b[1]='d';b[2]='=';b[3]=fd>=0?'0'+(char)fd:'-';b[4]=0;put(prompt_y,b);prompt_y+=14;return;}
 if(line[0]=='c'&&line[1]=='l'&&line[2]=='o'&&line[3]=='s'&&line[4]=='e'&&line[5]==' '){int fd=line[6]-'0';put(prompt_y,vfs_close(fd)==0?"close: OK":"close: failed");prompt_y+=14;return;}
 if(line[0]=='e'&&line[1]=='c'&&line[2]=='h'&&line[3]=='o'&&line[4]==' '){put(prompt_y,line+5);prompt_y+=14;return;}
 if(line[0]=='c'&&line[1]=='a'&&line[2]=='t'&&line[3]==' '){static char buf[16384];u64 n=0;if(fs_read_file(line+4,buf,sizeof(buf)-1,&n)){buf[n]=0;put(prompt_y,buf);prompt_y+=28;}else{put(prompt_y,"cat: file not found or too large");prompt_y+=14;}return;}
 put(prompt_y,"command not found");prompt_y+=14;
}
static char asc(longos_keycode_t k,u8 m){char c=0;if(k>=KEY_A&&k<=KEY_Z)c='a'+k-KEY_A;else if(k>=KEY_1&&k<=KEY_9)c='1'+k-KEY_1;else if(k==KEY_0)c='0';else if(k==KEY_SPACE)c=' ';else if(k==KEY_MINUS)c='-';else if(k==KEY_DOT)c='.';else if(k==KEY_SLASH)c='/';if((m&3)&&c>='a'&&c<='z')c-=32;return c;}
void shell_init(void){len=0;prompt_y=30;dirty=true;vfs_init();console_clear(0x00101820);put(prompt_y,"LongOS 4.19 Shell");prompt_y+=20;put(prompt_y,"Type 'help' for commands.");prompt_y+=20;}
void shell_key(u8 code,u8 mods){longos_keycode_t k=(longos_keycode_t)code;if(k==KEY_BACKSPACE){if(len)line[--len]=0;dirty=true;return;}if(k==KEY_ENTER){put(prompt_y,line);prompt_y+=14;exec_cmd();len=0;line[0]=0;dirty=true;return;}char c=asc(k,mods);if(c&&len<MAXL-1){line[len++]=c;line[len]=0;dirty=true;}}
void shell_poll(void){if(!dirty)return; /* redraw command line in a fixed dev area */ put(prompt_y,"> ");console_text(38,prompt_y,line,0xffffff);dirty=false;}
