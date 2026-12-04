#include "vfs.h"
#include "fs.h"
#include "ramfs.h"

#define ERR_OK 0
#define ERR_INVAL -22
#define ERR_NOENT -2
#define ERR_BADF -9
#define ERR_NOSPC -28
#define ERR_ROFS -30
#define ERR_ISDIR -21
#define ERR_NOTDIR -20
#define ERR_EXIST -17
#define ERR_NOTEMPTY -39
#define ERR_NOSYS -38

#define J_CREATE 1
#define J_WRITE  2
#define J_TRUNC  3
#define J_REMOVE 4
#define J_MKDIR  5

static char cwd[VFS_PATH_MAX] = "/";
static vfs_cache_entry_t cache[VFS_CACHE_BLOCKS];
static vfs_journal_entry_t journal[VFS_JOURNAL_ENTRIES];
static u64 cache_clock, txid;
static char last_error[80];

typedef struct { bool used; bool dir; bool rdonly; bool wr; bool zombie; u32 pins; u32 refs; u32 flags; u64 pos; u64 ino; char path[VFS_PATH_MAX]; } fd_t;   /* o104hunt: refs - dup/fork share the open file description (one slot, one offset), released at the last close */
static fd_t fds[VFS_MAX_FD];
/* Single-file size cap for disk-backed files. The vfs stages whole
 * files in RAM (io_tmp), so the cap is a RAM decision, not a format
 * one: the FAT layer underneath already writes arbitrarily large
 * files through its phased multi-transaction path. 256 KiB matches
 * the spawn path's ELF staging buffer, so any file that can be
 * written can also be spawned. RAM-backed files (no disk mounted)
 * keep the smaller RAMFS_FILE_MAX - ramfs_write enforces it and
 * vfs_write refuses early in that mode. */
#define VFS_FILE_MAX 262144u
#define VFS_DISK_MAX 0x40000000u   /* disk files: range writes stream (O15); the staged fallback stays capped by VFS_FILE_MAX */
static vfs_file_t vf; static fat32_dirent_t ent; static char data[VFS_FILE_MAX]; static u8 io_tmp[VFS_FILE_MAX]; static char io_store[VFS_FILE_MAX];

static void cp(char *d,const char*s,u32 n){u32 i=0;if(!d)return;while(s&&s[i]&&i+1<n){d[i]=s[i];i++;}d[i]=0;}
static bool eq(const char*a,const char*b){u32 i=0;if(!a||!b)return false;while(a[i]&&b[i]){char x=a[i],y=b[i];if(x>='a'&&x<='z')x-=32;if(y>='a'&&y<='z')y-=32;if(x!=y)return false;i++;}return a[i]==b[i];}
static void err(const char*s){cp(last_error,s,sizeof(last_error));}
static u32 hash(const void*p,u32 n){const u8*x=(const u8*)p;u32 h=2166136261u;for(u32 i=0;i<n;i++){h^=x[i];h*=16777619u;}return h;}
static bool normalize(const char*in,char*out){if(!in||!out)return false;u32 p=0,i=0;if(in[0]!='/'){while(cwd[p]&&p<VFS_PATH_MAX-1)out[p]=cwd[p],p++;}else out[p++]='/';if(p==0)out[p++]='/';if(p>1&&out[p-1]!='/')out[p++]='/';while(in[i]&&p<VFS_PATH_MAX-1){while(in[i]=='/')i++;if(!in[i])break;u32 s=i;while(in[i]&&in[i]!='/')i++;u32 n=i-s;if(n==1&&in[s]=='.')continue;if(n==2&&in[s]=='.'&&in[s+1]=='.'){if(p>1){p--;while(p>1&&out[p-1]!='/')p--;}continue;}if(p>1&&out[p-1]!='/')out[p++]='/';for(u32 k=0;k<n&&p<VFS_PATH_MAX-1;k++)out[p++]=in[s+k];}if(p>1&&out[p-1]=='/')p--;out[p]=0;return true;}
static bool backend_read(const char*path,void*buf,u64 cap,u64*outn){return fs_read_file(path,buf,cap,outn);}
static bool ram_path(const char*p){return !fs_is_disk();}
static bool ram_find(const char*p){for(u32 i=0;i<ramfs_count();i++)if(eq(ramfs_name(i),p))return true;return false;}
static int journal_add(u32 op,u64 a,u64 b){for(u32 i=0;i<VFS_JOURNAL_ENTRIES;i++)if(!journal[i].valid){journal[i].valid=true;journal[i].committed=false;journal[i].op=op;journal[i].txid=++txid;journal[i].arg0=a;journal[i].arg1=b;journal[i].checksum=hash(&journal[i].op,sizeof(journal[i].op)+sizeof(journal[i].txid)+sizeof(journal[i].arg0)+sizeof(journal[i].arg1));return (int)i;}return ERR_NOSPC;}
static void journal_commit(int n){if(n>=0&&n<VFS_JOURNAL_ENTRIES)journal[n].committed=true;}
static void cache_touch(u64 block){for(u32 i=0;i<VFS_CACHE_BLOCKS;i++)if(cache[i].valid&&cache[i].block_no==block){cache[i].age=++cache_clock;return;}}
static int cache_slot(u64 block){int freei=-1,old=0;for(u32 i=0;i<VFS_CACHE_BLOCKS;i++){if(cache[i].valid&&cache[i].block_no==block)return (int)i;if(!cache[i].valid&&freei<0)freei=(int)i;if(cache[i].age<cache[old].age)old=(int)i;}return freei>=0?freei:old;}
static void cache_note_read(u64 block,const void*buf){int i=cache_slot(block);if(i<0)return;cache[i].valid=true;cache[i].dirty=false;cache[i].block_no=block;cache[i].refs=1;cache[i].age=++cache_clock;for(u32 k=0;k<512;k++)cache[i].data[k]=((const u8*)buf)[k];}
/* Stable per-path inode (FNV-1a 64). The old ++next_ino minting made every
 * stat of the same file return a different st_ino, which breaks programs
 * that verify file identity across stat/fstat (GNU cp: 'replaced while
 * being copied', tar, find -samefile). A rename changes the ino (same
 * caveat as Linux vfat's entry-position inode). */
static u64 path_ino(const char*p){u64 h=1469598103934665603ULL;for(u32 k=0;p[k];k++){h^=(u8)p[k];h*=1099511628211ULL;}if(h<2)h+=2;return h;}
static int find_node_f(const char*p,vfs_stat_t*st,bool follow){if(!p||!st)return ERR_INVAL;if(eq(p,"/")){st->mode=VFS_S_IFDIR|0755;st->size=0;st->ino=1;st->is_dir=true;st->nlink=2;st->atime=0;st->mtime=0;st->ctime=0;st->uid=0;st->gid=0;return 0;}if(fs_is_disk()){if(fs_is_ext2()){u64 ino=0;u32 mode=0,nlink=1;u64 sz=0;bool isdir=false;u64 at=0,mt=0,ct=0;u32 fuid=0,fgid=0;int werr=2;if(fs_path_stat(p,follow,&ino,&mode,&sz,&nlink,&isdir,&at,&mt,&ct,&fuid,&fgid,&werr)){st->mode=mode;st->size=sz;st->ino=ino;st->is_dir=isdir;st->nlink=nlink;st->atime=at;st->mtime=mt;st->ctime=ct;st->uid=fuid;st->gid=fgid;return 0;}return (werr==20||werr==36||werr==40)?-werr:ERR_NOENT;}   /* o104hunt: real owner + walk errno (ENOTDIR/ELOOP) instead of blanket ENOENT */bool isdir=false;u64 sz=0;if(fs_path_info64(p,&isdir,&sz)){u8 at=0x20;fs_path_attr(p,&at);bool ro=(at&0x01)!=0;st->mode=(isdir?VFS_S_IFDIR:VFS_S_IFREG)|(isdir?(ro?0555:0755):(ro?0555:0755));   /* FAT/exFAT store no permission bits: regular files are executable (A-7: shells refuse to exec 0644 files) */st->size=sz;st->ino=path_ino(p);st->is_dir=isdir;st->nlink=1;return 0;}return ERR_NOENT;}u64 n=0;if(backend_read(p,io_tmp,sizeof(io_tmp),&n)){st->mode=VFS_S_IFREG|0755;st->size=n;st->ino=path_ino(p);st->is_dir=false;st->nlink=1;return 0;}if(ram_path(p)&&ram_find(p)){st->mode=VFS_S_IFREG|0755;st->size=0;st->ino=path_ino(p);st->is_dir=false;st->nlink=1;return 0;}return ERR_NOENT;}
static int find_node(const char*p,vfs_stat_t*st){return find_node_f(p,st,true);}
void vfs_init(void){for(u32 i=0;i<VFS_MAX_FD;i++)fds[i].used=false;for(u32 i=0;i<VFS_CACHE_BLOCKS;i++)cache[i].valid=false;for(u32 i=0;i<VFS_JOURNAL_ENTRIES;i++)journal[i].valid=false;cp(cwd,"/",sizeof(cwd));cache_clock=0;txid=0;err("OK");}
static int vfs_open_impl(const char*path,int flags,u32 mode){char p[VFS_PATH_MAX];if(!normalize(path,p)){err("invalid path");return ERR_INVAL;}vfs_stat_t st;int rc=find_node(p,&st);int rc_created=0;if(rc!=0&&(flags&VFS_O_CREAT)){rc_created=1;{u32 pl=0;while(p[pl])pl++;while(pl>1&&p[pl-1]!='/')pl--;u32 parlen=(pl==1)?1:pl-1;if(parlen>1){char savec=p[parlen];p[parlen]=0;vfs_stat_t pst;int prc=find_node(p,&pst);p[parlen]=savec;if(prc!=0){err("parent missing");return ERR_NOENT;}if(!pst.is_dir){err("parent not a directory");return ERR_NOTDIR;}}   /* o228: parent judged in place - the par[VFS_PATH_MAX] copy cost 4KB of stack for nothing */}if(!ram_path(p)){if(!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(!fs_create_file(p,"",0)){err("FAT32 create transaction failed (8.3 names only; WAL limit applies)");return ERR_NOSPC;}rc=find_node(p,&st);}else{int j=journal_add(J_CREATE,hash(p,(u32)sizeof(p)),0);if(j<0)return j;if(!ramfs_add(p,"")){journal[j].valid=false;err("create failed");return ERR_NOSPC;}journal_commit(j);rc=find_node(p,&st);}}if(rc==0 && rc_created && !ram_path(p) && fs_is_ext2()) fs_chmod_mode(p, mode);   /* o97: creation honored neither the open mode arg nor umask - ext2_create_file hardcodes 0644; apply the caller's (already umask-masked) mode here. FAT volumes store no unix perms, ramfs keeps 0755. */
if(rc!=0){err("file not found");return rc;}bool created=(rc_created!=0);(void)created;if((flags&VFS_O_DIRECTORY)&&!st.is_dir){err("not a directory");return ERR_NOTDIR;}
 /* Read-only enforcement + create-mode landing (disk files): the FAT
    read-only attr bit is the one source of truth; st.mode mirrors it. */
 bool want_write=((flags&3)!=VFS_O_RDONLY)||(flags&VFS_O_TRUNC);
 if(!ram_path(p)&&fs_is_disk()){
  if(want_write&&!rc_created&&!fs_is_ext2()&&(st.mode&0200)==0){err("read-only file");return ERR_ROFS;}   /* o120perm: this is the FAT read-only ATTRIBUTE check; on ext2 the mode bits are real permissions and the LX layer enforces them against credentials (root included) - scoping it to non-ext2 is what lets root write a 0555 file (access02) */
  if(rc_created&&(mode&0200)==0){u8 at=0x20;if(fs_path_attr(p,&at))fs_set_attr(p,(u8)(at|0x01));st.mode&=~0222;}
 }if((flags&VFS_O_TRUNC)&&!st.is_dir&&ram_path(p)){int j=journal_add(J_TRUNC,hash(p,(u32)sizeof(p)),0);if(j<0)return j;ramfs_write(p,"");journal_commit(j);st.size=0;} /* FAT disk paths: TRUNC is applied by vfs_write's staging (n=0); ext2 truncates at open (o80) so ranged writes stay consistent */if((flags&VFS_O_TRUNC)&&!st.is_dir&&!ram_path(p)&&fs_is_ext2()){if(fs_truncate_file(p,0))st.size=0;}for(int fd=3;fd<(int)VFS_MAX_FD;fd++)if(!fds[fd].used){fds[fd].used=true;fds[fd].zombie=false;fds[fd].pins=0;fds[fd].refs=1;fds[fd].dir=st.is_dir;fds[fd].rdonly=(st.mode&0200)==0&&!rc_created&&!fs_is_ext2();   /* o120perm: as above - the rdonly write block is FAT-attr semantics, not ext2 permission semantics */fds[fd].flags=(u32)flags;fds[fd].pos=(flags&VFS_O_APPEND)?st.size:0;fds[fd].ino=st.ino;fds[fd].wr=false;cp(fds[fd].path,p,sizeof(fds[fd].path));return fd;}err("too many open files");return -24;   /* o104: fd-table exhaustion is EMFILE, not ENOSPC (LTP open04 expected EMFILE, got 28) */}
long vfs_read(int fd,void*buf,u64 count){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used||(!buf&&count))return ERR_BADF;   /* o120: NULL buf + count 0 legal, as in write */if(fds[fd].dir)return ERR_ISDIR;u64 n=0;if(count==0)return 0;if(!ram_path(fds[fd].path)){u64 got=0;if(fs_read_range(fds[fd].path,fds[fd].pos,buf,count,&got)){fds[fd].pos+=got;return (long)got;}}if(fds[fd].pos>=VFS_FILE_MAX)return 0;u64 cap=sizeof(io_tmp);if(!backend_read(fds[fd].path,io_tmp,cap,&n)){err("read failed");return ERR_NOENT;}if(fds[fd].pos>=n)return 0;u64 take=n-fds[fd].pos;if(take>count)take=count;for(u64 i=0;i<take;i++)((u8*)buf)[i]=io_tmp[fds[fd].pos+i];fds[fd].pos+=take;if(n>=512)cache_note_read(0,io_tmp);return (long)take;}
const char* vfs_fd_path(int fd){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return 0;return fds[fd].path;}
int vfs_fd_flags(int fd){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return -1;return (int)fds[fd].flags;}
int vfs_dup_fd(int fd){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return ERR_BADF;if(fds[fd].zombie)return ERR_BADF;fds[fd].refs++;return fd;}   /* o104hunt: a dup is a second reference to the SAME description - offset, flags and path are shared by construction (the old whole-slot copy snapshot pos, so dup207's lseek on one fd was invisible to the other and fork10's child seek never reached the parent) */
int vfs_open(const char*path,int flags,u32 mode){int fd=vfs_open_impl(path,flags,mode);if(fd>=3&&!fds[fd].dir)lx_notify_file(0x20,fds[fd].path);return fd;}
static long vfs_write_impl(int fd,const void*buf,u64 count){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used||(!buf&&count))return ERR_BADF;   /* o120: NULL buf with count 0 is legal (write02 expects 0); the !buf rejection below the count==0 return made it unreachable */if(fds[fd].dir)return ERR_ISDIR;if((fds[fd].flags&3)==VFS_O_RDONLY)return ERR_BADF;if(fds[fd].rdonly)return ERR_ROFS;if(!ram_path(fds[fd].path)&&!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}u64 lim=ram_path(fds[fd].path)?RAMFS_FILE_MAX:VFS_DISK_MAX; if(count>lim||fds[fd].pos+count>lim){err("write exceeds file size limit");return ERR_NOSPC;}if(count==0)return 0;
 /* Disk path (O9): write the range in place via fat32_write_range -
  * a small patch no longer reads + rewrites the whole file. TRUNC is
  * landed first as an empty whole-file write (a single small WAL
  * transaction), then the range lands on the empty file. If the range
  * primitive refuses (chain beyond its bookkeeping bound), fall
  * through to the staged whole-file path below. */
 if(!ram_path(fds[fd].path)){
  if(fds[fd].flags&VFS_O_TRUNC){if(!fs_write_file(fds[fd].path,"",0)){err("FAT32 WAL transaction failed");return ERR_NOSPC;}fds[fd].flags&=~(u32)VFS_O_TRUNC;}
  if(fs_write_range(fds[fd].path,fds[fd].pos,buf,count)){fds[fd].pos+=count;return (long)count;} if(!fs_recover()){err("WAL recovery failed");return ERR_NOSPC;} /* a torn range commit may leave a committed WAL header pending: replay it before the staged fallback's own commits, which would otherwise clear it unreplayed */
 }
 if(!ram_path(fds[fd].path)&&fds[fd].pos+count>VFS_FILE_MAX){err("range write refused and file exceeds staged limit");return ERR_NOSPC;} /* staged path stages through io_tmp: never overflow it (O15) */
 u64 n=0;if(!backend_read(fds[fd].path,io_tmp,sizeof(io_tmp),&n)){n=0;}if(fds[fd].flags&VFS_O_TRUNC){n=0;fds[fd].flags&=~(u32)VFS_O_TRUNC;} /* TRUNC applies once, on the first write - clearing it here keeps later writes appending at pos instead of re-truncating (broke multi-write redirects and cp) */if(fds[fd].pos>n)for(u64 i=n;i<fds[fd].pos;i++)io_tmp[i]=0;for(u64 i=0;i<count;i++)io_tmp[fds[fd].pos+i]=((const u8*)buf)[i];u64 endpos=fds[fd].pos+count;u64 nn=endpos>n?endpos:n;if(!ram_path(fds[fd].path)){if(!fs_write_file(fds[fd].path,io_tmp,nn)){err("FAT32 WAL transaction failed");return ERR_NOSPC;}fds[fd].pos=endpos;return (long)count;}int j=journal_add(J_WRITE,hash(fds[fd].path,(u32)sizeof(fds[fd].path)),nn);if(j<0)return j;static char store[VFS_FILE_MAX];for(u64 i=0;i<nn;i++)io_store[i]=(char)io_tmp[i];io_store[nn]=0;if(!ramfs_write(fds[fd].path,io_store)){journal[j].valid=false;err("write failed");return ERR_NOSPC;}journal_commit(j);fds[fd].pos=endpos;return (long)count;}
long vfs_lseek(int fd,long off,int whence){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return ERR_BADF;u64 size=0;vfs_stat_t st;if(find_node(fds[fd].path,&st)==0)size=st.size;long base=whence==VFS_SEEK_SET?0:(whence==VFS_SEEK_CUR?(long)fds[fd].pos:(long)size);long np=base+off;if(np<0)return ERR_INVAL;fds[fd].pos=(u64)np;return np;}
long vfs_write(int fd,const void*buf,u64 count){long r=vfs_write_impl(fd,buf,count);if(r>0&&fd>=0&&fd<(int)VFS_MAX_FD&&fds[fd].used){fds[fd].wr=true;lx_notify_file(0x2,fds[fd].path);}return r;}
int vfs_close(int fd){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return ERR_BADF;if(fds[fd].zombie)return 0;if(fds[fd].refs>1){fds[fd].refs--;return 0;}fds[fd].refs=0;if(!fds[fd].dir)lx_notify_file(fds[fd].wr?0x8:0x10,fds[fd].path);if(fds[fd].pins>0){fds[fd].zombie=true;return 0;}fds[fd].used=false;return 0;}   /* o104hunt: close drops one reference; the description (and its inotify close event) goes away only at the last one */
/* o104: a MAP_SHARED registration pins its vfd so the slot cannot be
 * recycled while a deferred flush still targets it (b4's results file
 * lost its first block to an LTP checkpoint page this way). Close on a
 * pinned slot only marks it zombie; the last unpin releases it. */
void vfs_pin(int fd){if(fd>=3&&fd<(int)VFS_MAX_FD&&fds[fd].used)fds[fd].pins++;}
void vfs_unpin(int fd){if(fd<3||fd>=(int)VFS_MAX_FD||!fds[fd].used)return;if(fds[fd].pins>0)fds[fd].pins--;if(fds[fd].pins==0&&fds[fd].zombie&&fds[fd].refs==0){fds[fd].used=false;fds[fd].zombie=false;}}   /* o104hunt: a zombie is freed only when pins AND refs are both gone */
int vfs_stat(const char*path,vfs_stat_t*st){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;return find_node(p,st);}
int vfs_stat_nofollow(const char*path,vfs_stat_t*st){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;return find_node_f(p,st,false);}
/* chmod: only the owner-write bit is meaningful - it maps onto the FAT
   read-only attr (set when mode has no owner-write). Other attr bits
   (archive/hidden/system/directory) are preserved. */
int vfs_chmod(const char*path,u32 mode){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;if(eq(p,"/"))return 0;if(ram_path(p))return ERR_NOSYS;vfs_stat_t st;if(find_node(p,&st)!=0)return ERR_NOENT;if(fs_is_ext2())return fs_chmod_mode(p,mode)?0:ERR_NOSPC;u8 at=0;if(!fs_path_attr(p,&at))return ERR_NOENT;u8 na=(u8)((at&~0x01)|((mode&0200)?0:0x01));if(na==at)return 0;if(!fs_is_disk_writable())return ERR_ROFS;return fs_set_attr(p,na)?0:ERR_NOSPC;}
/* chown: real uid/gid on ext2; FAT/ramfs have no owner concept - accept (o82: tar-as-root extraction chowns every file and treats ENOSYS as fatal) */
int vfs_chown(const char*path,bool follow,u32 uid,u32 gid){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;if(eq(p,"/"))return 0;if(ram_path(p))return 0;vfs_stat_t st;if((follow?find_node(p,&st):find_node_f(p,&st,false))!=0)return ERR_NOENT;if(fs_is_ext2())return fs_chown_owner(p,follow,uid,gid)?0:ERR_NOSPC;return 0;}
int vfs_fstat(int fd,vfs_stat_t*st){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used||!st)return ERR_BADF;return find_node(fds[fd].path,st);}
int vfs_mkdir(const char*path,u32 mode){(void)mode;char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;if(eq(p,"/"))return ERR_EXIST;vfs_stat_t st;if(find_node(p,&st)==0)return ERR_EXIST;if(!ram_path(p)){if(!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(!fs_mkdir(p)){err("FAT32 mkdir transaction failed (8.3 name, slot, cluster and WAL limits apply)");return ERR_NOSPC;}if((mode&0200)==0){u8 at=0x10;if(fs_path_attr(p,&at))fs_set_attr(p,(u8)(at|0x01));}return 0;}return ERR_NOSYS;}
int vfs_unlink(const char*path){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;if(eq(p,"/"))return ERR_INVAL;vfs_stat_t st;if(find_node(p,&st)!=0)return ERR_NOENT;if(!ram_path(p)&&!fs_is_ext2()&&(st.mode&0200)==0){err("read-only file");return ERR_ROFS;}   /* o120perm: on ext2, unlink permission lives in the containing directory (LX layer), never in the file's own mode bits */for(u32 i=3;i<VFS_MAX_FD;i++)if(fds[i].used&&eq(fds[i].path,p))return ERR_INVAL;if(!ram_path(p)){if(!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(!fs_unlink(p)){err("FAT32 unlink transaction failed (directory must be empty; WAL limit applies)");return st.is_dir?ERR_NOTEMPTY:ERR_NOSPC;}return 0;}int j=journal_add(J_REMOVE,hash(p,(u32)sizeof(p)),0);if(j<0)return j;if(!ramfs_remove(p)){journal[j].valid=false;return ERR_NOENT;}journal_commit(j);return 0;}
int vfs_rename(const char*oldpath,const char*newpath){char a[VFS_PATH_MAX],b[VFS_PATH_MAX];if(!normalize(oldpath,a)||!normalize(newpath,b))return ERR_INVAL;if(eq(a,"/")||eq(b,"/"))return ERR_INVAL;if(eq(a,b))return 0;vfs_stat_t st;if(find_node(a,&st)!=0)return ERR_NOENT;if(find_node(b,&st)==0&&!fs_is_ext2())return ERR_EXIST;   /* ext2 rename replaces, like Linux */if(!ram_path(a)){if(!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(!fs_rename(a,b)){err("FAT32 rename failed (8.3 names, same directory and WAL limits apply)");return ERR_NOSPC;}return 0;}err("RAMFS rename not implemented");return ERR_NOSYS;}
int vfs_chdir(const char*path){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;if(eq(p,"/")){cp(cwd,p,sizeof(cwd));return 0;}vfs_stat_t st;if(find_node(p,&st)!=0||!st.is_dir)return ERR_NOTDIR;cp(cwd,p,sizeof(cwd));return 0;}
const char*vfs_getcwd(void){return cwd;}
int vfs_fsync(int fd){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return ERR_BADF;return vfs_sync();}
int vfs_sync(void){/* Journal is commit-before-publish; clean entries are already durable in RAMFS. */for(u32 i=0;i<VFS_JOURNAL_ENTRIES;i++)if(journal[i].valid&&journal[i].committed)journal[i].valid=false;return 0;}
u32 vfs_count(void){return fs_file_count();}
const vfs_file_t*vfs_get(u32 i){if(!fs_file_info(i,&ent))return 0;vf.name=ent.name;vf.size=ent.size;vf.is_dir=(ent.attr&0x10)!=0;vf.data="";if(ent.size<sizeof(data)){u64 n=0;if(fs_read_file(ent.name,data,sizeof(data)-1,&n)){data[n]=0;vf.data=data;}}return &vf;}
const vfs_file_t*vfs_find(const char*n){for(u32 i=0;i<vfs_count();i++){const vfs_file_t*v=vfs_get(i);if(v&&eq(v->name,n))return v;}return 0;}
const vfs_cache_entry_t*vfs_cache(void){return cache;}u32 vfs_cache_count(void){u32 n=0;for(u32 i=0;i<VFS_CACHE_BLOCKS;i++)if(cache[i].valid)n++;return n;}u32 vfs_journal_count(void){u32 n=0;for(u32 i=0;i<VFS_JOURNAL_ENTRIES;i++)if(journal[i].valid)n++;return n;}const char*vfs_last_error(void){return last_error;}
bool vfs_list(const char*path,u32 idx,char*name,u64*size,bool*isdir,u64*ino,u8*dtype){char p[VFS_PATH_MAX];if(!normalize(path,p))return false;fat32_dirent_t e;e.ino=0;if(!fs_list(p,idx,&e))return false;cp(name,e.name,64);if(size)*size=e.size;if(isdir)*isdir=(e.attr&0x10)!=0;if(ino)*ino=e.ino;if(dtype)*dtype=(e.attr&0x10)?4:((e.attr==0xA0)?10:8);return true;}
struct vls_ad { void* ctx; bool (*emit)(void*, const char*, u64, bool, u64, u8, u32); };
static bool vls_adapt(void* p, const fat32_dirent_t* e, u32 idx){
 struct vls_ad* a = (struct vls_ad*)p;
 u8 dt = (e->attr & 0x10) ? 4 : ((e->attr == 0xA0) ? 10 : 8);
 return a->emit(a->ctx, e->name, e->size, (e->attr & 0x10) != 0, e->ino, dt, idx);
}
bool vfs_list_scan(const char*path,u32 skip,void*ctx,bool (*emit)(void*,const char*,u64,bool,u64,u8,u32)){char p[VFS_PATH_MAX];if(!normalize(path,p))return false;struct vls_ad a;a.ctx=ctx;a.emit=emit;return fs_list_scan(p,skip,&a,vls_adapt);}
