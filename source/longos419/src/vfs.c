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
static u64 cache_clock, next_ino, txid;
static char last_error[80];

typedef struct { bool used; bool dir; u32 flags; u64 pos; u64 ino; char path[VFS_PATH_MAX]; } fd_t;
static fd_t fds[VFS_MAX_FD];
static vfs_file_t vf; static fat32_dirent_t ent; static char data[16384]; static u8 io_tmp[16384]; static char io_store[16384];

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
static int find_node(const char*p,vfs_stat_t*st){if(!p||!st)return ERR_INVAL;if(eq(p,"/")){st->mode=VFS_S_IFDIR|0755;st->size=0;st->ino=1;st->is_dir=true;return 0;}if(fs_is_disk()){bool isdir=false;u32 sz=0;if(fs_path_info(p,&isdir,&sz)){st->mode=(isdir?VFS_S_IFDIR:VFS_S_IFREG)|(isdir?0755:0644);st->size=sz;st->ino=++next_ino;st->is_dir=isdir;return 0;}return ERR_NOENT;}u64 n=0;if(backend_read(p,io_tmp,sizeof(io_tmp),&n)){st->mode=VFS_S_IFREG|0644;st->size=n;st->ino=++next_ino;st->is_dir=false;return 0;}if(ram_path(p)&&ram_find(p)){st->mode=VFS_S_IFREG|0644;st->size=0;st->ino=++next_ino;st->is_dir=false;return 0;}return ERR_NOENT;}
void vfs_init(void){for(u32 i=0;i<VFS_MAX_FD;i++)fds[i].used=false;for(u32 i=0;i<VFS_CACHE_BLOCKS;i++)cache[i].valid=false;for(u32 i=0;i<VFS_JOURNAL_ENTRIES;i++)journal[i].valid=false;cp(cwd,"/",sizeof(cwd));cache_clock=0;next_ino=1;txid=0;err("OK");}
int vfs_open(const char*path,int flags,u32 mode){(void)mode;char p[VFS_PATH_MAX];if(!normalize(path,p)){err("invalid path");return ERR_INVAL;}vfs_stat_t st;int rc=find_node(p,&st);if(rc!=0&&(flags&VFS_O_CREAT)){if(!ram_path(p)){if(!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(!fs_create_file(p,"",0)){err("FAT32 create transaction failed (8.3 names only; WAL limit applies)");return ERR_NOSPC;}rc=find_node(p,&st);}else{int j=journal_add(J_CREATE,hash(p,(u32)sizeof(p)),0);if(j<0)return j;if(!ramfs_add(p,"")){journal[j].valid=false;err("create failed");return ERR_NOSPC;}journal_commit(j);rc=find_node(p,&st);}}if(rc!=0){err("file not found");return rc;}if((flags&VFS_O_DIRECTORY)&&!st.is_dir){err("not a directory");return ERR_NOTDIR;}if((flags&VFS_O_TRUNC)&&!st.is_dir){if(!ram_path(p)){err("filesystem is read-only");return ERR_ROFS;}int j=journal_add(J_TRUNC,hash(p,(u32)sizeof(p)),0);if(j<0)return j;ramfs_write(p,"");journal_commit(j);st.size=0;}for(int fd=3;fd<(int)VFS_MAX_FD;fd++)if(!fds[fd].used){fds[fd].used=true;fds[fd].dir=st.is_dir;fds[fd].flags=(u32)flags;fds[fd].pos=(flags&VFS_O_APPEND)?st.size:0;fds[fd].ino=st.ino;cp(fds[fd].path,p,sizeof(fds[fd].path));return fd;}err("too many open files");return ERR_NOSPC;}
long vfs_read(int fd,void*buf,u64 count){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used||!buf)return ERR_BADF;if(fds[fd].dir)return ERR_ISDIR;u64 n=0;if(count==0)return 0;if(fds[fd].pos>=16384)return 0;u64 cap=sizeof(io_tmp);if(!backend_read(fds[fd].path,io_tmp,cap,&n)){err("read failed");return ERR_NOENT;}if(fds[fd].pos>=n)return 0;u64 take=n-fds[fd].pos;if(take>count)take=count;for(u64 i=0;i<take;i++)((u8*)buf)[i]=io_tmp[fds[fd].pos+i];fds[fd].pos+=take;if(n>=512)cache_note_read(0,io_tmp);return (long)take;}
long vfs_write(int fd,const void*buf,u64 count){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used||!buf)return ERR_BADF;if(fds[fd].dir)return ERR_ISDIR;if((fds[fd].flags&3)==VFS_O_RDONLY)return ERR_BADF;if(!ram_path(fds[fd].path)&&!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(count>16384||fds[fd].pos+count>16384){err("write exceeds VFS staging limit");return ERR_NOSPC;}u64 n=0;if(!backend_read(fds[fd].path,io_tmp,sizeof(io_tmp),&n)){n=0;}if(fds[fd].flags&VFS_O_TRUNC)n=0;if(fds[fd].pos>n)for(u64 i=n;i<fds[fd].pos;i++)io_tmp[i]=0;for(u64 i=0;i<count;i++)io_tmp[fds[fd].pos+i]=((const u8*)buf)[i];u64 endpos=fds[fd].pos+count;u64 nn=endpos>n?endpos:n;if(!ram_path(fds[fd].path)){if(!fs_write_file(fds[fd].path,io_tmp,nn)){err("FAT32 WAL transaction failed or exceeds 8 sectors");return ERR_NOSPC;}fds[fd].pos=nn;return (long)count;}int j=journal_add(J_WRITE,hash(fds[fd].path,(u32)sizeof(fds[fd].path)),nn);if(j<0)return j;static char store[16384];for(u64 i=0;i<nn;i++)io_store[i]=(char)io_tmp[i];io_store[nn]=0;if(!ramfs_write(fds[fd].path,io_store)){journal[j].valid=false;err("write failed");return ERR_NOSPC;}journal_commit(j);fds[fd].pos=nn;return (long)count;}
long vfs_lseek(int fd,long off,int whence){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return ERR_BADF;u64 size=0;vfs_stat_t st;if(find_node(fds[fd].path,&st)==0)size=st.size;long base=whence==VFS_SEEK_SET?0:(whence==VFS_SEEK_CUR?(long)fds[fd].pos:(long)size);long np=base+off;if(np<0)return ERR_INVAL;fds[fd].pos=(u64)np;return np;}
int vfs_close(int fd){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return ERR_BADF;fds[fd].used=false;return 0;}
int vfs_stat(const char*path,vfs_stat_t*st){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;return find_node(p,st);}
int vfs_mkdir(const char*path,u32 mode){(void)mode;char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;if(eq(p,"/"))return ERR_EXIST;vfs_stat_t st;if(find_node(p,&st)==0)return ERR_EXIST;if(!ram_path(p)){if(!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(!fs_mkdir(p)){err("FAT32 mkdir transaction failed (8.3 name, slot, cluster and WAL limits apply)");return ERR_NOSPC;}return 0;}return ERR_NOSYS;}
int vfs_unlink(const char*path){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;if(eq(p,"/"))return ERR_INVAL;vfs_stat_t st;if(find_node(p,&st)!=0)return ERR_NOENT;for(u32 i=3;i<VFS_MAX_FD;i++)if(fds[i].used&&eq(fds[i].path,p))return ERR_INVAL;if(!ram_path(p)){if(!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(!fs_unlink(p)){err("FAT32 unlink transaction failed (directory must be empty; WAL limit applies)");return st.is_dir?ERR_NOTEMPTY:ERR_NOSPC;}return 0;}int j=journal_add(J_REMOVE,hash(p,(u32)sizeof(p)),0);if(j<0)return j;if(!ramfs_remove(p)){journal[j].valid=false;return ERR_NOENT;}journal_commit(j);return 0;}
int vfs_rename(const char*oldpath,const char*newpath){char a[VFS_PATH_MAX],b[VFS_PATH_MAX];if(!normalize(oldpath,a)||!normalize(newpath,b))return ERR_INVAL;if(eq(a,"/")||eq(b,"/"))return ERR_INVAL;if(eq(a,b))return 0;vfs_stat_t st;if(find_node(a,&st)!=0)return ERR_NOENT;if(find_node(b,&st)==0)return ERR_EXIST;if(!ram_path(a)){if(!fs_is_disk_writable()){err("disk write requires a valid reserved WAL region");return ERR_ROFS;}if(!fs_rename(a,b)){err("FAT32 rename failed (8.3 names, same directory and WAL limits apply)");return ERR_NOSPC;}return 0;}err("RAMFS rename not implemented");return ERR_NOSYS;}
int vfs_chdir(const char*path){char p[VFS_PATH_MAX];if(!normalize(path,p))return ERR_INVAL;if(eq(p,"/")){cp(cwd,p,sizeof(cwd));return 0;}vfs_stat_t st;if(find_node(p,&st)!=0||!st.is_dir)return ERR_NOTDIR;cp(cwd,p,sizeof(cwd));return 0;}
const char*vfs_getcwd(void){return cwd;}
int vfs_fsync(int fd){if(fd<0||fd>=(int)VFS_MAX_FD||!fds[fd].used)return ERR_BADF;return vfs_sync();}
int vfs_sync(void){/* Journal is commit-before-publish; clean entries are already durable in RAMFS. */for(u32 i=0;i<VFS_JOURNAL_ENTRIES;i++)if(journal[i].valid&&journal[i].committed)journal[i].valid=false;return 0;}
u32 vfs_count(void){return fs_file_count();}
const vfs_file_t*vfs_get(u32 i){if(!fs_file_info(i,&ent))return 0;vf.name=ent.name;vf.size=ent.size;vf.data="";if(ent.size<sizeof(data)){u64 n=0;if(fs_read_file(ent.name,data,sizeof(data)-1,&n)){data[n]=0;vf.data=data;}}return &vf;}
const vfs_file_t*vfs_find(const char*n){for(u32 i=0;i<vfs_count();i++){const vfs_file_t*v=vfs_get(i);if(v&&eq(v->name,n))return v;}return 0;}
const vfs_cache_entry_t*vfs_cache(void){return cache;}u32 vfs_cache_count(void){u32 n=0;for(u32 i=0;i<VFS_CACHE_BLOCKS;i++)if(cache[i].valid)n++;return n;}u32 vfs_journal_count(void){u32 n=0;for(u32 i=0;i<VFS_JOURNAL_ENTRIES;i++)if(journal[i].valid)n++;return n;}const char*vfs_last_error(void){return last_error;}
