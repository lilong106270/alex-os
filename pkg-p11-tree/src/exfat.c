#include "exfat.h"
#include "wal.h"
#include "upcase_table.h"
/* exFAT read-only driver (O53 phase 1). Mirrors fat32.c's discipline:
 * every structure is validated before use, chains are hop-bounded,
 * and names are compared after a UTF-16 -> UTF-8 conversion with an
 * ASCII case fold (the upcase table is not consulted, matching
 * fat32.c's eqi() approximation for LFN names).
 *
 * On-disk facts used here (Microsoft exFAT File System Specification):
 *  - boot sector: "EXFAT   " OEM name at offset 3, bytes 11..63 zero,
 *    geometry as u32 sector counts at 80..96, shifts at 108/109.
 *  - a file is a directory entry SET: primary 0x85 (attrs), stream
 *    extension 0xC0 (flags incl. NoFatChain bit 1, name length,
 *    first cluster, u64 data length), then 0xC1 name entries holding
 *    15 UTF-16LE chars each. Deleted sets have bit 7 of every type
 *    byte clear; a 0x00 type byte ends the directory.
 *  - cluster N lives at heap_lba + (N-2)*sectors_per_cluster; FAT
 *    entries are u32, end of chain >= 0xFFFFFFF8.
 */

static u16 le16(const u8*p){return (u16)p[0]|((u16)p[1]<<8);}
static u32 le32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static u64 le64(const u8*p){return (u64)le32(p)|((u64)le32(p+4)<<32);}

/* Phase 2b (o56c): write staging over the /ALEXWAL journal. Every
 * sector write in this driver goes through xtx_stage and every read
 * consults the stage first, so an operation's metadata (and data,
 * which follows the same path as fat32's tx layer) lands through
 * wal_commit in atomic batches of up to WAL_MAX_SECTORS. With no
 * journal mounted (read-only volumes, provisioning) staged sectors
 * flush straight to the device. */
static wal_t *exfat_wal;
void exfat_set_wal(wal_t*w){exfat_wal=w;}
static block_device_t *xtx_dev;
static u64 xtx_lba[WAL_MAX_SECTORS];
static u8 xtx_img[WAL_MAX_SECTORS][512];
static u32 xtx_n;
static bool xtx_flush(void){
 if(!xtx_n)return true;
 bool ok;
 if(exfat_wal&&exfat_wal->mounted)ok=wal_commit(exfat_wal,xtx_lba,xtx_img,xtx_n);
 else if(xtx_dev&&xtx_dev->write){
  ok=true;
  for(u32 k=0;k<xtx_n;k++)if(!xtx_dev->write(xtx_dev,xtx_lba[k],1,xtx_img[k]))ok=false;
  if(ok&&xtx_dev->flush)ok=xtx_dev->flush(xtx_dev->ctx);
 }else ok=false;
 xtx_n=0;return ok;
}
static void xtx_discard(void){xtx_n=0;}

static bool rdsec(block_device_t*d,u64 l,void*b){
 for(u32 k=0;k<xtx_n;k++)if(xtx_lba[k]==l){const u8*s=xtx_img[k];for(u32 z=0;z<512;z++)((u8*)b)[z]=s[z];return true;}
 return d&&d->read&&d->block_size>=512&&l<d->block_count&&d->read(d,l,1,b);
}

static bool valid(const exfat_info_t*i){
 if(!i||i->bytes_per_sector!=512||!i->sectors_per_cluster||i->sectors_per_cluster>65536||
    (i->sectors_per_cluster&(i->sectors_per_cluster-1))||!i->fat_sectors||
    !i->num_fats||i->num_fats>2||!i->cluster_count||i->cluster_count>0xFFFFFFF5u) return false;
 if(i->root_cluster<2||i->root_cluster>=i->cluster_count+2) return false;
 if((u64)i->fat_lba+(u64)i->num_fats*i->fat_sectors>(u64)i->heap_lba) return false;
 if((u64)i->heap_lba+(u64)i->cluster_count*i->sectors_per_cluster>i->total_sectors) return false;
 return true;
}
static bool cluster_valid(const exfat_info_t*i,u32 cl){return i&&cl>=2&&cl<i->cluster_count+2;}
static u64 cl_lba(const exfat_info_t*i,u32 cl){return i->heap_lba+(u64)(cl-2)*i->sectors_per_cluster;}

bool exfat_mount(block_device_t*d,exfat_info_t*i){
 if(!d||!i||d->block_size!=512)return false;
 u8 b[512];if(!rdsec(d,0,b))return false;
 if(b[0]!=0xEB||b[1]!=0x76||b[2]!=0x90)return false;
 const char*oem="EXFAT   ";for(u32 k=0;k<8;k++)if(b[3+k]!=(u8)oem[k])return false;
 for(u32 k=11;k<64;k++)if(b[k])return false;         /* MustBeZero: a FAT32 BPB is nonzero here */
 if(b[510]!=0x55||b[511]!=0xAA)return false;
 if(b[108]>12||b[108]<9)return false;                /* bytes-per-sector shift: 512..4096 */
 if(b[109]>25)return false;                          /* sectors-per-cluster shift guard */
 exfat_info_t t;
 t.bytes_per_sector=1u<<b[108];
 t.sectors_per_cluster=1u<<b[109];
 t.fat_lba=le32(b+80);t.fat_sectors=le32(b+84);
 t.heap_lba=le32(b+88);t.cluster_count=le32(b+92);
 t.root_cluster=le32(b+96);t.num_fats=b[110];
 t.total_sectors=le64(b+72);
 if(t.total_sectors>d->block_count)return false;
 if(le16(b+104)>>8!=1)return false;                 /* FS revision 1.x */
 *i=t;
 return valid(i);
}

/* Windowed FAT reader, same pattern as fat32.c's fatwin_t. */
typedef struct { u8 b[512]; u64 sec; bool ok; } fatwin_t;
static bool fat_entry(block_device_t*d,const exfat_info_t*i,fatwin_t*w,u32 cl,u32*out){
 u64 off=(u64)cl*4,fs=off/512;
 if(fs>=i->fat_sectors)return false;
 if(!w->ok||w->sec!=fs){if(!rdsec(d,(u64)i->fat_lba+fs,w->b))return false;w->sec=fs;w->ok=true;}
 *out=le32(w->b+(off%512));return true;
}
static bool next_cluster(block_device_t*d,const exfat_info_t*i,fatwin_t*w,u32 cl,u32*out){
 u32 n;if(!cluster_valid(i,cl)||!fat_entry(d,i,w,cl,&n))return false;
 if(n>=0xFFFFFFF8)return false;                     /* end of chain */
 if(!cluster_valid(i,n))return false;
 *out=n;return true;
}
/* Resolve the cluster at chain position idx of a file. */
static bool cluster_at(block_device_t*d,const exfat_info_t*i,const exfat_dirent_t*e,u64 idx,u32*out){
 if(e->nofat){u64 cl=(u64)e->first_cluster+idx;if(cl>0xFFFFFFFFu||!cluster_valid(i,(u32)cl))return false;*out=(u32)cl;return true;}
 fatwin_t w;w.sec=0;w.ok=false;u32 cl=e->first_cluster;
 for(u64 k=0;k<idx;k++){u32 nx;if(!next_cluster(d,i,&w,cl,&nx))return false;cl=nx;}
 *out=cl;return true;
}

/* UTF-16LE (with surrogate pairs) -> UTF-8 into a bounded buffer.
 * Names longer than the buffer are truncated at a sequence boundary,
 * the same 127-byte display bound fat32.c applies to LFN names. */
static void utf16_to_utf8(const u16*in,u32 n,char*out){
 u32 p=0;
 for(u32 k=0;k<n;k++){
  u32 c=in[k];
  if(c>=0xD800&&c<=0xDBFF&&k+1<n&&in[k+1]>=0xDC00&&in[k+1]<=0xDFFF){c=0x10000+((c-0xD800)<<10)+(in[k+1]-0xDC00);k++;}
  else if(c>=0xD800&&c<=0xDFFF)c='?';
  u32 need=c<0x80?1:c<0x800?2:c<0x10000?3:4;
  if(p+need>126)break;
  if(need==1)out[p++]=(char)c;
  else if(need==2){out[p++]=(char)(0xC0|(c>>6));out[p++]=(char)(0x80|(c&0x3F));}
  else if(need==3){out[p++]=(char)(0xE0|(c>>12));out[p++]=(char)(0x80|((c>>6)&0x3F));out[p++]=(char)(0x80|(c&0x3F));}
  else{out[p++]=(char)(0xF0|(c>>18));out[p++]=(char)(0x80|((c>>12)&0x3F));out[p++]=(char)(0x80|((c>>6)&0x3F));out[p++]=(char)(0x80|(c&0x3F));}
 }
 out[p]=0;
}
static bool name_eq(const char*a,const char*b){
 u32 k=0;for(;;k++){char x=a[k],y=b[k];if(x>='a'&&x<='z')x-=32;if(y>='a'&&y<='z')y-=32;if(x!=y)return false;if(!x)return true;}
}

/* Directory set scanner. Walks one directory's cluster chain entry by
 * entry, assembling file entry sets. With `want` set, stops at the
 * matching name; otherwise returns the entry with ordinal `idx`
 * (files and directories, dot pseudo-entries excluded - exFAT has
 * none on disk). System entries (bitmap 0x81, upcase 0x82, label
 * 0x83, GUID 0xA0) are not file sets and never match. */
typedef struct {
 bool active; u8 secondaries; u8 attr; bool have_stream;
 u8 name_len; u16 namebuf[255]; u32 name_got;
 u32 first_cluster; u64 data_len; u64 valid_len; bool nofat;
} setst_t;
static void set_reset(setst_t*s){s->active=false;s->secondaries=0;s->attr=0;s->have_stream=false;s->name_len=0;s->name_got=0;s->first_cluster=0;s->data_len=0;s->valid_len=0;s->nofat=false;}
static bool set_complete(const setst_t*s){return s->active&&s->have_stream&&s->secondaries==0&&s->name_got>=s->name_len;}
static void set_emit(const setst_t*s,exfat_dirent_t*out){
 utf16_to_utf8(s->namebuf,s->name_len<255?s->name_len:255,out->name);
 out->size=s->data_len;out->valid_len=s->valid_len;out->attr=s->attr;out->first_cluster=s->first_cluster;out->nofat=s->nofat;
}
static bool scan_dir(block_device_t*d,const exfat_info_t*i,u32 dircl,const char*want,u32 idx,exfat_dirent_t*out){
 if(!valid(i)||!cluster_valid(i,dircl))return false;
 u8 sec[512];fatwin_t w;w.sec=0;w.ok=false;
 setst_t st;set_reset(&st);
 u32 seen=0;u32 cl=dircl;
 for(u32 chain=0;chain<1048576;chain++){
  for(u32 s=0;s<i->sectors_per_cluster;s++){
   if(!rdsec(d,cl_lba(i,cl)+s,sec))return false;
   for(u32 off=0;off<512;off+=32){
    const u8*e=sec+off;u8 type=e[0];
    if(type==0x00){if(set_complete(&st)){if(want){exfat_dirent_t t;set_emit(&st,&t);if(name_eq(t.name,want)){*out=t;return true;}}else if(seen++==idx){set_emit(&st,out);return true;}}return false;}
    if(type==0x85){                                   /* new primary: flush previous set */
     if(set_complete(&st)){if(want){exfat_dirent_t t;set_emit(&st,&t);if(name_eq(t.name,want)){*out=t;return true;}}else if(seen++==idx){set_emit(&st,out);return true;}}
     set_reset(&st);st.active=true;st.secondaries=e[1];st.attr=(u8)le16(e+4);continue;
    }
    if(!(type&0x80)){                                 /* deleted entry or deleted set member */
     if(st.active&&st.secondaries)st.secondaries--;
     continue;
    }
    if(!st.active||!st.secondaries)continue;         /* stray secondary / system entry */
    st.secondaries--;
    if(type==0xC0&&!st.have_stream){
     st.have_stream=true;st.nofat=(e[1]&0x02)!=0;st.name_len=e[3];
     st.valid_len=le64(e+8);
     st.first_cluster=le32(e+20);st.data_len=le64(e+24);
    }else if(type==0xC1){
     for(u32 j=0;j<15&&st.name_got<255;j++)st.namebuf[st.name_got++]=le16(e+2+j*2);
    }
   }
  }
  u32 nx;if(!next_cluster(d,i,&w,cl,&nx))break;cl=nx;
 }
 if(set_complete(&st)){if(want){exfat_dirent_t t;set_emit(&st,&t);if(name_eq(t.name,want)){*out=t;return true;}}else if(seen++==idx){set_emit(&st,out);return true;}}
 return false;
}
static bool find_in_dir(block_device_t*d,const exfat_info_t*i,u32 dir,const char*want,exfat_dirent_t*out){
 return scan_dir(d,i,dir,want,0,out);
}
/* Path resolution mirrors fat32.c: components are looked up one
 * directory at a time; "." and ".." are rejected (exFAT stores no
 * dot entries), and a trailing component may be a file or directory. */
static bool resolve(block_device_t*d,const exfat_info_t*i,const char*path,exfat_dirent_t*out){
 if(!path||!valid(i))return false;
 u32 p=0;while(path[p]=='/')p++;
 if(!path[p]){out->name[0]=0;out->size=0;out->attr=0x10;out->first_cluster=i->root_cluster;out->nofat=false;return true;}
 u32 dir=i->root_cluster;
 char comp[128];
 for(;;){
  u32 k=0;while(path[p]&&path[p]!='/'){if(k>=127)return false;comp[k++]=path[p++];}
  if(!k)return false;comp[k]=0;
  while(path[p]=='/')p++;
  if((k==1&&comp[0]=='.')||(k==2&&comp[0]=='.'&&comp[1]=='.'))return false;
  exfat_dirent_t e;if(!find_in_dir(d,i,dir,comp,&e))return false;
  if(!path[p]){*out=e;return true;}
  if(!(e.attr&0x10)||!cluster_valid(i,e.first_cluster))return false;
  dir=e.first_cluster;
 }
}

bool exfat_path_info(block_device_t*d,const exfat_info_t*i,const char*path,bool*is_dir,u64*size){
 exfat_dirent_t e;if(!d||!resolve(d,i,path,&e))return false;
 if(is_dir)*is_dir=(e.attr&0x10)!=0;if(size)*size=(e.attr&0x10)?0:e.size;return true;
}
bool exfat_path_attr(block_device_t*d,const exfat_info_t*i,const char*path,u8*attr_out){
 exfat_dirent_t e;if(!d||!resolve(d,i,path,&e))return false;
 if(attr_out)*attr_out=e.attr;return true;
}
bool exfat_read_range(block_device_t*d,const exfat_info_t*i,const char*path,u64 off,void*out,u64 len,u64*outn){
 if(outn)*outn=0;
 if(!d||!valid(i)||!path||!out)return false;
 exfat_dirent_t e;if(!resolve(d,i,path,&e)||(e.attr&0x10))return false;
 if(off>=e.size)return true;                          /* at/past EOF: zero bytes */
 if(len>e.size-off)len=e.size-off;
 if(len&&!cluster_valid(i,e.first_cluster))return false;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u64 idx=off/cb;u32 cl;if(!cluster_at(d,i,&e,idx,&cl))return false;
 u8 sec[512];u64 done=0,pos=off;
 fatwin_t w;w.sec=0;w.ok=false;
 /* ValidDataLength: bytes at or beyond it are defined to read as
  * zero and their clusters may hold anything (sparse extension). */
 u64 vlen=e.valid_len;if(vlen>e.size)vlen=e.size;
 while(done<len){
  u32 sidx=(u32)((pos%cb)/512),soff=(u32)(pos%512);
  u64 take=512-soff;if(take>len-done)take=len-done;
  if(pos>=vlen){
   for(u64 z=0;z<take;z++)((u8*)out)[done+z]=0;
  }else{
   if(!rdsec(d,cl_lba(i,cl)+sidx,sec))return false;
   u64 real=take;if(pos+real>vlen)real=vlen-pos;
   for(u64 z=0;z<real;z++)((u8*)out)[done+z]=sec[soff+z];
   for(u64 z=real;z<take;z++)((u8*)out)[done+z]=0;
  }
  done+=take;pos+=take;
  if(pos%cb==0&&done<len){
   idx++;
   if(e.nofat){u64 nc=(u64)e.first_cluster+idx;if(nc>0xFFFFFFFFu||!cluster_valid(i,(u32)nc))return false;cl=(u32)nc;}
   else{u32 nx;if(!next_cluster(d,i,&w,cl,&nx))return false;cl=nx;}
  }
 }
 if(outn)*outn=done;return true;
}
bool exfat_read_file(block_device_t*d,const exfat_info_t*i,const char*path,void*out,u64 cap,u64*outn){
 if(outn)*outn=0;
 exfat_dirent_t e;if(!d||!resolve(d,i,path,&e)||(e.attr&0x10))return false;
 if(outn)*outn=e.size;
 if(cap<e.size)return false;
 u64 got=0;if(e.size&&!exfat_read_range(d,i,path,0,out,e.size,&got))return false;
 return got==e.size;
}
bool exfat_list_dir(block_device_t*d,const exfat_info_t*i,const char*path,u32 idx,exfat_dirent_t*out){
 if(!out||!path)return false;
 exfat_dirent_t dir;if(!resolve(d,i,path,&dir)||!(dir.attr&0x10))return false;
 return scan_dir(d,i,dir.first_cluster,0,idx,out);
}
bool exfat_list(block_device_t*d,const exfat_info_t*i,u32 idx,exfat_dirent_t*out){
 if(!out)return false;
 return scan_dir(d,i,i->root_cluster,0,idx,out);
}
u32 exfat_file_count(block_device_t*d,const exfat_info_t*i){
 u32 n=0;exfat_dirent_t e;while(exfat_list(d,i,n,&e))n++;return n;
}

/* ================= Phase 2a (o56b): direct writes =================
 * Allocation bitmap (root entry 0x81) + FAT chains + entry sets,
 * written in data -> metadata -> directory order. Sets are located
 * through a location-tracking variant of the read scanner: a set's
 * position is its entry index (32-byte units) within the directory
 * stream, and dir_read_at/dir_write_at map stream offsets onto the
 * directory's cluster chain, so sets spanning clusters just work. */

static bool wrsec(block_device_t*d,u64 l,const void*b){
 if(!d||!d->write||l>=d->block_count)return false;
 xtx_dev=d;
 for(u32 k=0;k<xtx_n;k++)if(xtx_lba[k]==l){const u8*s=b;for(u32 z=0;z<512;z++)xtx_img[k][z]=s[z];return true;}
 if(xtx_n>=WAL_MAX_SECTORS&&!xtx_flush())return false;
 u32 k=xtx_n++;xtx_lba[k]=l;const u8*s=b;for(u32 z=0;z<512;z++)xtx_img[k][z]=s[z];
 return true;
}
static void put16(u8*p,u32 v){p[0]=(u8)v;p[1]=(u8)(v>>8);}
static void put32(u8*p,u32 v){p[0]=(u8)v;p[1]=(u8)(v>>8);p[2]=(u8)(v>>16);p[3]=(u8)(v>>24);}
static void put64(u8*p,u64 v){put32(p,(u32)v);put32(p+4,(u32)(v>>32));}

/* FAT entry write (read-modify-write of the containing sector, into
 * every FAT copy so the volume stays consistent for other readers). */
static bool fat_set(block_device_t*d,const exfat_info_t*i,u32 cl,u32 val){
 if(!cluster_valid(i,cl))return false;
 u64 off=(u64)cl*4,fs=off/512;u8 sec[512];
 for(u32 f=0;f<i->num_fats;f++){
  u64 l=(u64)i->fat_lba+(u64)f*i->fat_sectors+fs;
  if(!rdsec(d,l,sec))return false;
  put32(sec+(off%512),val);
  if(!wrsec(d,l,sec))return false;
 }
 return true;
}
static bool fat_get(block_device_t*d,const exfat_info_t*i,u32 cl,u32*out){
 fatwin_t w;w.sec=0;w.ok=false;return fat_entry(d,i,&w,cl,out);
}

/* Allocation bitmap location, from the root directory's 0x81 entry.
 * The bitmap is itself a file (first cluster + length); its own
 * stream flags decide chained vs contiguous mapping. */
typedef struct { u32 first; u64 len; bool nofat; } bitmap_t;
static bool bitmap_locate(block_device_t*d,const exfat_info_t*i,bitmap_t*bm){
 u8 sec[512];fatwin_t w;w.sec=0;w.ok=false;u32 cl=i->root_cluster;
 for(u32 chain=0;chain<4096;chain++){
  for(u32 s=0;s<i->sectors_per_cluster;s++){
   if(!rdsec(d,cl_lba(i,cl)+s,sec))return false;
   for(u32 off=0;off<512;off+=32){
    const u8*e=sec+off;
    if(e[0]==0x00)return false;
    if(e[0]==0x81){bm->first=le32(e+20);bm->len=le64(e+24);bm->nofat=(e[1]&0x02)!=0;return cluster_valid(i,bm->first)&&bm->len>0;}
   }
  }
  u32 nx;if(!next_cluster(d,i,&w,cl,&nx))break;cl=nx;
 }
 return false;
}
static bool bitmap_bit(block_device_t*d,const exfat_info_t*i,const bitmap_t*bm,u32 cl,bool*used){
 u64 bit=cl-2,byte=bit/8;if(byte>=bm->len)return false;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u32 bcl;{exfat_dirent_t be;be.first_cluster=bm->first;be.nofat=bm->nofat;if(!cluster_at(d,i,&be,byte/cb,&bcl))return false;}
 u8 sec[512];if(!rdsec(d,cl_lba(i,bcl)+(byte%cb)/512,sec))return false;
 *used=(sec[byte%512]>>(bit%8))&1;return true;
}
static bool bitmap_setbit(block_device_t*d,const exfat_info_t*i,const bitmap_t*bm,u32 cl,bool used){
 u64 bit=cl-2,byte=bit/8;if(byte>=bm->len)return false;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u32 bcl;{exfat_dirent_t be;be.first_cluster=bm->first;be.nofat=bm->nofat;if(!cluster_at(d,i,&be,byte/cb,&bcl))return false;}
 u64 l=cl_lba(i,bcl)+(byte%cb)/512;u8 sec[512];
 if(!rdsec(d,l,sec))return false;
 if(used)sec[byte%512]|=(u8)(1u<<(bit%8));else sec[byte%512]&=(u8)~(1u<<(bit%8));
 return wrsec(d,l,sec);
}
/* Allocate `count` clusters. Prefers one contiguous run (file is
 * then marked NoFatChain); otherwise links single clusters through
 * the FAT. On failure everything allocated so far is released. */
static bool alloc_clusters(block_device_t*d,const exfat_info_t*i,u32 count,u32*first_out,bool*nofat_out){
 *first_out=0;*nofat_out=true;
 if(!count)return true;
 bitmap_t bm;if(!bitmap_locate(d,i,&bm))return false;
 u32 total=i->cluster_count;                    /* clusters 2..total+1 */
 /* contiguous run search */
 u32 run=0,run_start=0;
 for(u32 cl=2;cl<total+2;cl++){
  bool u;if(!bitmap_bit(d,i,&bm,cl,&u))return false;
  if(!u){if(!run)run_start=cl;if(++run>=count){for(u32 k=0;k<count;k++)if(!bitmap_setbit(d,i,&bm,run_start+k,true))return false;*first_out=run_start;*nofat_out=true;return true;}}
  else run=0;
 }
 /* chained fallback: first-fit singles linked through the FAT */
 u32 first=0,prev=0,got=0;
 for(u32 cl=2;cl<total+2&&got<count;cl++){
  bool u;if(!bitmap_bit(d,i,&bm,cl,&u))return false;
  if(u)continue;
  if(!bitmap_setbit(d,i,&bm,cl,true)){/* roll back */break;}
  if(prev){if(!fat_set(d,i,prev,cl)){bitmap_setbit(d,i,&bm,cl,false);break;}}
  else first=cl;
  prev=cl;got++;
 }
 if(got==count&&prev){if(fat_set(d,i,prev,0xFFFFFFFFu)){*first_out=first;*nofat_out=false;return true;}}
 /* failure: release the partial chain */
 if(first){u32 cl=first;for(u32 k=0;k<got;k++){u32 nx=0;(void)fat_get(d,i,cl,&nx);bitmap_setbit(d,i,&bm,cl,false);fat_set(d,i,cl,0);if(nx<2||nx>=0xFFFFFFF8u)break;cl=nx;}}
 return false;
}
static void free_clusters(block_device_t*d,const exfat_info_t*i,u32 first,bool nofat,u64 size){
 if(!first)return;
 bitmap_t bm;if(!bitmap_locate(d,i,&bm))return;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u64 count=(size+cb-1)/cb;if(!count)count=1;
 if(nofat){for(u64 k=0;k<count;k++){u32 cl=first+(u32)k;if(cluster_valid(i,cl))bitmap_setbit(d,i,&bm,cl,false);}return;}
 u32 cl=first;for(u64 k=0;k<count+2;k++){if(!cluster_valid(i,cl))break;u32 nx=0;(void)fat_get(d,i,cl,&nx);bitmap_setbit(d,i,&bm,cl,false);fat_set(d,i,cl,0);if(nx>=0xFFFFFFF8u)break;cl=nx;}
}
/* Turn an existing contiguous run into a FAT chain (needed before a
 * NoFatChain file or directory can grow non-contiguously). */
static bool chainify(block_device_t*d,const exfat_info_t*i,u32 first,u64 count){
 for(u64 k=0;k<count;k++){u32 cl=first+(u32)k;u32 val=(k+1<count)?(u32)(cl+1):0xFFFFFFFFu;if(!fat_set(d,i,cl,val))return false;}
 return count>0;
}
static bool zero_cluster(block_device_t*d,const exfat_info_t*i,u32 cl){
 static const u8 z[512]={0};
 for(u32 s=0;s<i->sectors_per_cluster;s++)if(!wrsec(d,cl_lba(i,cl)+s,z))return false;
 return true;
}
/* Last cluster of a FAT-chained directory/file (bounded walk). */
static bool chain_last(block_device_t*d,const exfat_info_t*i,u32 first,u32*last_out,u64*count_out){
 fatwin_t w;w.sec=0;w.ok=false;u32 cl=first;u64 n=0;
 for(u32 hop=0;hop<1048576;hop++){n++;u32 nx;if(!next_cluster(d,i,&w,cl,&nx)){*last_out=cl;if(count_out)*count_out=n;return true;}cl=nx;}
 return false;
}
/* Directory stream IO: byte offsets over the directory's own chain
 * (directories are always FAT-chained in this implementation, the
 * root included - the read scanner walks them the same way). */
static bool dir_io(block_device_t*d,const exfat_info_t*i,u32 dircl,u64 off,void*buf,u64 len,bool wr){
 u64 cb=(u64)i->sectors_per_cluster*512;
 u64 idx=off/cb;u32 cl=dircl;
 fatwin_t w;w.sec=0;w.ok=false;
 for(u64 k=0;k<idx;k++){u32 nx;if(!next_cluster(d,i,&w,cl,&nx))return false;cl=nx;}
 u8 sec[512];u64 done=0,pos=off;
 while(done<len){
  u32 sidx=(u32)((pos%cb)/512),soff=(u32)(pos%512);
  u64 l=cl_lba(i,cl)+sidx;
  u64 take=512-soff;if(take>len-done)take=len-done;
  if(wr){
   if(soff==0&&take==512){if(!wrsec(d,l,(const u8*)buf+done))return false;}
   else{if(!rdsec(d,l,sec))return false;for(u64 z=0;z<take;z++)sec[soff+z]=((const u8*)buf)[done+z];if(!wrsec(d,l,sec))return false;}
  }else{
   if(!rdsec(d,l,sec))return false;
   for(u64 z=0;z<take;z++)((u8*)buf)[done+z]=sec[soff+z];
  }
  done+=take;pos+=take;
  if(pos%cb==0&&done<len){u32 nx;if(!next_cluster(d,i,&w,cl,&nx))return false;cl=nx;}
 }
 return true;
}
static bool dir_capacity(block_device_t*d,const exfat_info_t*i,u32 dircl,u64*slots_out,u64*term_out){
 u64 cnt=0;if(!chain_last(d,i,dircl,0,&cnt))return false;
 u64 slots=cnt*((u64)i->sectors_per_cluster*512/32);
 u64 term=slots;u8 e[32];
 for(u64 s=0;s<slots;s++){if(!dir_io(d,i,dircl,s*32,e,32,false))return false;if(e[0]==0x00){term=s;break;}}
 *slots_out=slots;*term_out=term;return true;
}

/* Location-tracking scanner: like scan_dir, but reports the entry
 * index (32-byte units from the directory start) and slot count of
 * the matching set, which is what in-place updates/deletes need. */
static bool scan_dir_loc(block_device_t*d,const exfat_info_t*i,u32 dircl,const char*want,exfat_dirent_t*out,u64*idx_out,u32*cnt_out){
 if(!valid(i)||!cluster_valid(i,dircl))return false;
 u8 sec[512];fatwin_t w;w.sec=0;w.ok=false;
 setst_t st;set_reset(&st);
 u64 eidx=0,cur_start=0;u32 cur_cnt=0;u32 cl=dircl;
 for(u32 chain=0;chain<1048576;chain++){
  for(u32 s=0;s<i->sectors_per_cluster;s++){
   if(!rdsec(d,cl_lba(i,cl)+s,sec))return false;
   for(u32 off=0;off<512;off+=32,eidx++){
    const u8*e=sec+off;u8 type=e[0];
    if(type==0x00){if(set_complete(&st)){exfat_dirent_t t;set_emit(&st,&t);if(name_eq(t.name,want)){*out=t;*idx_out=cur_start;*cnt_out=cur_cnt;return true;}}return false;}
    if(type==0x85){
     if(set_complete(&st)){exfat_dirent_t t;set_emit(&st,&t);if(name_eq(t.name,want)){*out=t;*idx_out=cur_start;*cnt_out=cur_cnt;return true;}}
     set_reset(&st);st.active=true;st.secondaries=e[1];st.attr=(u8)le16(e+4);cur_start=eidx;cur_cnt=1+e[1];continue;
    }
    if(!(type&0x80)){if(st.active&&st.secondaries)st.secondaries--;continue;}
    if(!st.active||!st.secondaries)continue;
    st.secondaries--;
    if(type==0xC0&&!st.have_stream){
     st.have_stream=true;st.nofat=(e[1]&0x02)!=0;st.name_len=e[3];st.valid_len=le64(e+8);
     st.first_cluster=le32(e+20);st.data_len=le64(e+24);
    }else if(type==0xC1){
     for(u32 j=0;j<15&&st.name_got<255;j++)st.namebuf[st.name_got++]=le16(e+2+j*2);
    }
   }
  }
  u32 nx;if(!next_cluster(d,i,&w,cl,&nx))break;cl=nx;
 }
 if(set_complete(&st)){exfat_dirent_t t;set_emit(&st,&t);if(name_eq(t.name,want)){*out=t;*idx_out=cur_start;*cnt_out=cur_cnt;return true;}}
 return false;
}
static bool split_parent(block_device_t*d,const exfat_info_t*i,const char*path,u32*dir_out,char*leaf){
 if(!path||!valid(i))return false;
 const char*last=path;for(const char*p=path;*p;p++)if(*p=='/')last=p+1;
 if(!*last)return false;
 u32 ll=0;while(last[ll]){if(ll>=127)return false;leaf[ll]=last[ll];ll++;}
 leaf[ll]=0;
 if((ll==1&&leaf[0]=='.')||(ll==2&&leaf[0]=='.'&&leaf[1]=='.'))return false;
 for(u32 k=0;k<ll;k++){u8 c=(u8)leaf[k];if(c<0x20||c=='"'||c=='*'||c==':'||c=='<'||c=='>'||c=='?'||c=='\\'||c=='|')return false;}
 u32 dir=i->root_cluster;
 const char*p=path;while(*p=='/')p++;
 char comp[128];
 while(p<last){
  u32 k=0;while(p<last&&*p!='/'){if(k>=127)return false;comp[k++]=*p++;}
  if(!k)return false;comp[k]=0;
  while(p<last&&*p=='/')p++;
  if((k==1&&comp[0]=='.')||(k==2&&comp[0]=='.'&&comp[1]=='.'))return false;
  exfat_dirent_t e;if(!find_in_dir(d,i,dir,comp,&e))return false;
  if(!(e.attr&0x10)||!cluster_valid(i,e.first_cluster))return false;
  dir=e.first_cluster;
 }
 *dir_out=dir;return true;
}
/* UTF-8 -> UTF-16 units (with surrogate pairs). Returns unit count,
 * or 0 on invalid input / overflow past the 255-unit exFAT limit. */
static u32 utf8_to_utf16(const char*s,u16*out){
 u32 n=0;const u8*p=(const u8*)s;
 while(*p){
  u32 c;u32 adv;
  if(*p<0x80){c=*p;adv=1;}
  else if((*p&0xE0)==0xC0){c=*p&0x1F;adv=2;}
  else if((*p&0xF0)==0xE0){c=*p&0x0F;adv=3;}
  else if((*p&0xF8)==0xF0){c=*p&0x07;adv=4;}
  else return 0;
  for(u32 k=1;k<adv;k++){if((p[k]&0xC0)!=0x80)return 0;c=(c<<6)|(p[k]&0x3F);}
  if(adv==2&&c<0x80)return 0;if(adv==3&&c<0x800)return 0;if(adv==4&&(c<0x10000||c>0x10FFFF))return 0;
  if(c>=0xD800&&c<=0xDFFF)return 0;
  if(c<0x10000){if(n>=255)return 0;out[n++]=(u16)c;}
  else{if(n+2>255)return 0;c-=0x10000;out[n++]=(u16)(0xD800+(c>>10));out[n++]=(u16)(0xDC00+(c&0x3FF));}
  p+=adv;
 }
 return n;
}
static u16 rot_add(const u8*p,u32 n,bool skip_ck){
 u16 h=0;for(u32 k=0;k<n;k++){if(skip_ck&&(k==2||k==3))continue;h=(u16)(((h&1)<<15)+(h>>1)+p[k]);}return h;
}
static u16 name_hash(const u16*units,u32 n){
 u8 buf[510];for(u32 k=0;k<n;k++){u32 c=units[k];if(c>='a'&&c<='z')c-=32;buf[2*k]=(u8)c;buf[2*k+1]=(u8)(c>>8);}
 return rot_add(buf,2*n,false);
}
#define EXFAT_TS_FIXED 0x58A46000u   /* 2026-10-25 12:00:00 in exFAT packed format */
static u32 build_set(const char*name,u8 attr,u32 first,bool nofat,u64 valid,u64 size,u8*out){
 u16 units[255];u32 nu=utf8_to_utf16(name,units);if(!nu)return 0;
 u32 nname=(nu+14)/15,total=(2+nname)*32;
 for(u32 k=0;k<total;k++)out[k]=0;
 out[0]=0x85;out[1]=(u8)(1+nname);put16(out+4,attr);
 put32(out+8,EXFAT_TS_FIXED);put32(out+12,EXFAT_TS_FIXED);put32(out+16,EXFAT_TS_FIXED);
 u8*st=out+32;st[0]=0xC0;st[1]=(u8)(0x01|(nofat?0x02:0));st[3]=(u8)nu;
 put16(st+4,name_hash(units,nu));put64(st+8,valid);put32(st+20,first);put64(st+24,size);
 for(u32 e=0;e<nname;e++){u8*ne=out+(2+e)*32;ne[0]=0xC1;for(u32 j=0;j<15;j++){u32 idx=e*15+j;if(idx<nu)put16(ne+2+j*2,units[idx]);}}
 put16(out+2,rot_add(out,total,true));
 return total;
}
/* Find where a new set of `need` entries goes in a directory:
 * a deleted-slot run, the terminator, or fresh clusters appended to
 * the directory chain (which is then extended in place). */
static bool find_insert_slot(block_device_t*d,const exfat_info_t*i,u32 dircl,u32 need,u64*at_out){
 u64 slots,term;if(!dir_capacity(d,i,dircl,&slots,&term))return false;
 u64 run=0,run_start=0;u8 e[32];
 for(u64 s=0;s<term;s++){
  if(!dir_io(d,i,dircl,s*32,e,32,false))return false;
  if(e[0]!=0x00&&(e[0]&0x80)==0){if(!run)run_start=s;if(++run>=need){*at_out=run_start;return true;}}
  else run=0;
 }
 while(term+need>slots){
  u32 first=0;bool nf;if(!alloc_clusters(d,i,1,&first,&nf))return false;
  if(!zero_cluster(d,i,first)){free_clusters(d,i,first,true,(u64)i->sectors_per_cluster*512);return false;}
  u32 last=0;if(!chain_last(d,i,dircl,&last,0)){free_clusters(d,i,first,true,(u64)i->sectors_per_cluster*512);return false;}
  if(!fat_set(d,i,last,first)||!fat_set(d,i,first,0xFFFFFFFFu)){free_clusters(d,i,first,true,(u64)i->sectors_per_cluster*512);return false;}
  slots+=(u64)i->sectors_per_cluster*16;
 }
 *at_out=term;return true;
}
static bool insert_set(block_device_t*d,const exfat_info_t*i,u32 dircl,const u8*set,u32 total){
 u64 at;if(!find_insert_slot(d,i,dircl,total/32,&at))return false;
 if(!dir_io(d,i,dircl,at*32,(void*)set,total,true))return false;
 u64 slots,term;if(!dir_capacity(d,i,dircl,&slots,&term))return false;
 if(at+total/32<slots){static const u8 z[32]={0};if(!dir_io(d,i,dircl,(at+total/32)*32,(void*)z,32,true))return false;}
 return true;
}
/* Read a whole set, patch its stream entry, fix the checksum, write
 * it back - the single path for size/cluster updates. */
static bool update_set_stream(block_device_t*d,const exfat_info_t*i,u32 dircl,u64 set_idx,u32 first,bool nofat,u64 valid,u64 size){
 u8 prim[32];if(!dir_io(d,i,dircl,set_idx*32,prim,32,false))return false;
 if(prim[0]!=0x85)return false;
 u32 total=(1u+prim[1])*32;if(total>32*24)return false;
 static u8 set[32*24];
 if(!dir_io(d,i,dircl,set_idx*32,set,total,false))return false;
 u8*st=set+32;if(st[0]!=0xC0)return false;
 st[1]=(u8)(0x01|(nofat?0x02:0));put64(st+8,valid);put32(st+20,first);put64(st+24,size);
 put16(set+2,0);put16(set+2,rot_add(set,total,true));
 return dir_io(d,i,dircl,set_idx*32,set,total,true);
}
static bool delete_set(block_device_t*d,const exfat_info_t*i,u32 dircl,u64 set_idx){
 u8 prim[32];if(!dir_io(d,i,dircl,set_idx*32,prim,32,false))return false;
 if(prim[0]!=0x85)return false;
 u32 cnt=1u+prim[1];
 for(u32 k=0;k<cnt;k++){u8 t;if(!dir_io(d,i,dircl,(set_idx+k)*32,&t,1,false))return false;t&=(u8)0x7F;if(!dir_io(d,i,dircl,(set_idx+k)*32,&t,1,true))return false;}
 return true;
}
/* Write file payload bytes at a file offset through the file's own
 * cluster mapping (contiguous or chained). */
static bool write_data(block_device_t*d,const exfat_info_t*i,u32 first,bool nofat,u64 off,const void*src,u64 len){
 if(!len)return true;
 if(!first)return false;
 exfat_dirent_t de;de.first_cluster=first;de.nofat=nofat;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u64 idx=off/cb;u32 cl;if(!cluster_at(d,i,&de,idx,&cl))return false;
 u8 sec[512];u64 done=0,pos=off;fatwin_t w;w.sec=0;w.ok=false;
 while(done<len){
  u32 sidx=(u32)((pos%cb)/512),soff=(u32)(pos%512);
  u64 l=cl_lba(i,cl)+sidx;
  u64 take=512-soff;if(take>len-done)take=len-done;
  if(soff==0&&take==512){if(!wrsec(d,l,(const u8*)src+done))return false;}
  else{if(!rdsec(d,l,sec))return false;for(u64 z=0;z<take;z++)sec[soff+z]=((const u8*)src)[done+z];if(!wrsec(d,l,sec))return false;}
  done+=take;pos+=take;
  if(pos%cb==0&&done<len){
   idx++;
   if(nofat){u64 nc=(u64)first+idx;if(nc>0xFFFFFFFFu||!cluster_valid(i,(u32)nc))return false;cl=(u32)nc;}
   else{u32 nx;if(!next_cluster(d,i,&w,cl,&nx))return false;cl=nx;}
  }
 }
 return true;
}

/* Physically zero a file range (the hole between ValidDataLength
 * and a write offset further out). Real exFAT writers zero the gap
 * before ValidDataLength may advance across it; batched multi-sector
 * writes keep multi-GiB holes practical. */
static bool zero_range(block_device_t*d,const exfat_info_t*i,u32 first,bool nofat,u64 off,u64 len){
 static const u8 zeros[65536]={0};
 if(!len)return true;
 if(!xtx_flush())return false;   /* staged metadata lands before direct bulk writes */
 if(!first)return false;
 exfat_dirent_t de;de.first_cluster=first;de.nofat=nofat;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u64 idx=off/cb;u32 cl;if(!cluster_at(d,i,&de,idx,&cl))return false;
 u8 sec[512];u64 done=0,pos=off;fatwin_t w;w.sec=0;w.ok=false;
 while(done<len){
  u64 seg_end=((pos/cb)+1)*cb;u64 seg=seg_end-pos;if(seg>len-done)seg=len-done;
  u32 soff=(u32)(pos%512);
  u64 l0=cl_lba(i,cl)+(pos%cb)/512;
  u64 rem=seg;
  if(soff){ /* partial head sector: read-modify-write */
   if(!rdsec(d,l0,sec))return false;
   u64 take=512-soff;if(take>rem)take=rem;
   for(u64 z=0;z<take;z++)sec[soff+z]=0;
   if(!wrsec(d,l0,sec))return false;
   rem-=take;pos+=take;done+=take;l0++;
  }
  while(rem>=512){
   u32 secs=(u32)(rem/512);if(secs>128)secs=128;
   if(!d->write(d,l0,secs,zeros))return false;
   rem-=(u64)secs*512;pos+=(u64)secs*512;done+=(u64)secs*512;l0+=secs;
  }
  if(rem){ /* partial tail sector */
   if(!rdsec(d,l0,sec))return false;
   for(u64 z=0;z<rem;z++)sec[z]=0;
   if(!wrsec(d,l0,sec))return false;
   pos+=rem;done+=rem;
  }
  if(done<len){
   idx++;
   if(nofat){u64 nc=(u64)first+idx;if(nc>0xFFFFFFFFu||!cluster_valid(i,(u32)nc))return false;cl=(u32)nc;}
   else{u32 nx;if(!next_cluster(d,i,&w,cl,&nx))return false;cl=nx;}
  }
 }
 return true;
}
static bool exfat_create_file_impl(block_device_t*d,const exfat_info_t*i,const char*path,const void*src,u64 size){
 if(!d||!i||!d->write||!valid(i)||(!src&&size))return false;
 u32 dir;char leaf[128];if(!split_parent(d,i,path,&dir,leaf))return false;
 exfat_dirent_t ex;u64 di;u32 dc;if(scan_dir_loc(d,i,dir,leaf,&ex,&di,&dc))return false;   /* must not exist */
 u64 cb=(u64)i->sectors_per_cluster*512;
 u32 need=(u32)((size+cb-1)/cb);if((u64)need*cb<size&&size)return false;
 u32 first=0;bool nofat=true;
 if(need&&!alloc_clusters(d,i,need,&first,&nofat))return false;
 if(size&&!write_data(d,i,first,nofat,0,src,size)){free_clusters(d,i,first,nofat,size);return false;}
 static u8 set[608];u32 total=build_set(leaf,0x20,first,nofat,size,size,set);
 if(!total||!insert_set(d,i,dir,set,total)){free_clusters(d,i,first,nofat,size);return false;}
 return true;
}
static bool exfat_write_file_impl(block_device_t*d,const exfat_info_t*i,const char*path,const void*src,u64 size){
 if(!d||!i||!d->write||!valid(i)||(!src&&size))return false;
 u32 dir;char leaf[128];if(!split_parent(d,i,path,&dir,leaf))return false;
 if(exfat_wal&&dir==i->root_cluster&&name_eq(leaf,"ALEXWAL"))return false;   /* the journal file is untouchable while mounted */
 exfat_dirent_t e;u64 sidx;u32 scnt;if(!scan_dir_loc(d,i,dir,leaf,&e,&sidx,&scnt))return false;
 if(e.attr&0x10)return false;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u32 need=(u32)((size+cb-1)/cb);
 u32 first=0;bool nofat=true;
 if(need&&!alloc_clusters(d,i,need,&first,&nofat))return false;
 if(size&&!write_data(d,i,first,nofat,0,src,size)){free_clusters(d,i,first,nofat,size);return false;}
 if(!update_set_stream(d,i,dir,sidx,first,nofat,size,size)){free_clusters(d,i,first,nofat,size);return false;}
 free_clusters(d,i,e.first_cluster,e.nofat,e.size);
 return true;
}
static bool exfat_write_range_impl(block_device_t*d,const exfat_info_t*i,const char*path,u64 off,const void*src,u64 len){
 if(!d||!i||!d->write||!valid(i)||(!src&&len))return false;
 if(!len)return true;
 u32 dir;char leaf[128];if(!split_parent(d,i,path,&dir,leaf))return false;
 if(exfat_wal&&dir==i->root_cluster&&name_eq(leaf,"ALEXWAL"))return false;   /* the journal file is untouchable while mounted */
 exfat_dirent_t e;u64 sidx;u32 scnt;if(!scan_dir_loc(d,i,dir,leaf,&e,&sidx,&scnt))return false;
 if(e.attr&0x10)return false;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u64 end=off+len;if(end<off)return false;
 u64 newsize=e.size>end?e.size:end;
 u64 have=e.first_cluster?(e.size+cb-1)/cb:0;
 u64 need=(newsize+cb-1)/cb;
 u32 first=e.first_cluster;bool nofat=e.nofat;
 if(need>have){
  if(!first){
   if(!alloc_clusters(d,i,(u32)need,&first,&nofat))return false;
  }else if(nofat){
   /* try to grow the contiguous run in place */
   bitmap_t bm;bool ok=false;
   if(bitmap_locate(d,i,&bm)){
    ok=true;
    for(u64 k=have;k<need;k++){bool u;if(!bitmap_bit(d,i,&bm,first+(u32)k,&u)||u){ok=false;break;}}
    if(ok)for(u64 k=have;k<need;k++)if(!bitmap_setbit(d,i,&bm,first+(u32)k,true)){ok=false;break;}
   }
   if(!ok){
    if(!chainify(d,i,first,have))return false;
    nofat=false;
    u32 last=0;if(!chain_last(d,i,first,&last,0))return false;
    for(u64 k=have;k<need;k++){u32 c;bool nf;if(!alloc_clusters(d,i,1,&c,&nf))return false;if(!fat_set(d,i,last,c)||!fat_set(d,i,c,0xFFFFFFFFu))return false;last=c;}
   }
  }else{
   u32 last=0;if(!chain_last(d,i,first,&last,0))return false;
   for(u64 k=have;k<need;k++){u32 c;bool nf;if(!alloc_clusters(d,i,1,&c,&nf))return false;if(!fat_set(d,i,last,c)||!fat_set(d,i,c,0xFFFFFFFFu))return false;last=c;}
  }
 }
 u64 newvalid=e.valid_len;
 if(end>e.valid_len){
  if(off>e.valid_len&&!zero_range(d,i,first,nofat,e.valid_len,off-e.valid_len))return false;
  newvalid=end;
 }
 if(!write_data(d,i,first,nofat,off,src,len))return false;
 return update_set_stream(d,i,dir,sidx,first,nofat,newvalid,newsize);
}
static bool exfat_mkdir_impl(block_device_t*d,const exfat_info_t*i,const char*path){
 if(!d||!i||!d->write||!valid(i))return false;
 u32 dir;char leaf[128];if(!split_parent(d,i,path,&dir,leaf))return false;
 exfat_dirent_t ex;u64 di;u32 dc;if(scan_dir_loc(d,i,dir,leaf,&ex,&di,&dc))return false;
 u32 first=0;bool nf;if(!alloc_clusters(d,i,1,&first,&nf))return false;
 if(!zero_cluster(d,i,first)){free_clusters(d,i,first,true,(u64)i->sectors_per_cluster*512);return false;}
 if(!fat_set(d,i,first,0xFFFFFFFFu)){free_clusters(d,i,first,true,(u64)i->sectors_per_cluster*512);return false;}
 u64 cb=(u64)i->sectors_per_cluster*512;
 static u8 set[608];u32 total=build_set(leaf,0x10,first,false,cb,cb,set);
 if(!total||!insert_set(d,i,dir,set,total)){fat_set(d,i,first,0);free_clusters(d,i,first,true,cb);return false;}
 return true;
}
static bool exfat_unlink_impl(block_device_t*d,const exfat_info_t*i,const char*path){
 if(!d||!i||!d->write||!valid(i))return false;
 u32 dir;char leaf[128];if(!split_parent(d,i,path,&dir,leaf))return false;
 if(exfat_wal&&dir==i->root_cluster&&name_eq(leaf,"ALEXWAL"))return false;   /* the journal file is untouchable while mounted */
 exfat_dirent_t e;u64 sidx;u32 scnt;if(!scan_dir_loc(d,i,dir,leaf,&e,&sidx,&scnt))return false;
 if(e.attr&0x10){                              /* directory: only when empty */
  exfat_dirent_t any;if(scan_dir(d,i,e.first_cluster,0,0,&any))return false;
 }
 if(!delete_set(d,i,dir,sidx))return false;
 free_clusters(d,i,e.first_cluster,e.nofat,e.size);
 return true;
}
static bool exfat_rename_impl(block_device_t*d,const exfat_info_t*i,const char*oldpath,const char*newpath){
 if(!d||!i||!d->write||!valid(i))return false;
 u32 odir;char oleaf[128];if(!split_parent(d,i,oldpath,&odir,oleaf))return false;
 if(exfat_wal&&odir==i->root_cluster&&name_eq(oleaf,"ALEXWAL"))return false;
 exfat_dirent_t e;u64 sidx;u32 scnt;if(!scan_dir_loc(d,i,odir,oleaf,&e,&sidx,&scnt))return false;
 u32 ndir;char nleaf[128];if(!split_parent(d,i,newpath,&ndir,nleaf))return false;
 if(exfat_wal&&ndir==i->root_cluster&&name_eq(nleaf,"ALEXWAL"))return false;
 if(odir==ndir&&name_eq(oleaf,nleaf))return true;
 exfat_dirent_t ex;u64 di;u32 dc;if(scan_dir_loc(d,i,ndir,nleaf,&ex,&di,&dc))return false;   /* target must be free */
 static u8 set[608];u32 total=build_set(nleaf,e.attr,e.first_cluster,e.nofat,e.valid_len,e.size,set);
 if(!total||!insert_set(d,i,ndir,set,total))return false;
 return delete_set(d,i,odir,sidx);
}
static bool exfat_set_attr_impl(block_device_t*d,const exfat_info_t*i,const char*path,u8 attr){
 if(!d||!i||!d->write||!valid(i))return false;
 u32 dir;char leaf[128];if(!split_parent(d,i,path,&dir,leaf))return false;
 if(exfat_wal&&dir==i->root_cluster&&name_eq(leaf,"ALEXWAL"))return false;   /* the journal file is untouchable while mounted */
 exfat_dirent_t e;u64 sidx;u32 scnt;if(!scan_dir_loc(d,i,dir,leaf,&e,&sidx,&scnt))return false;
 u8 prim[32];if(!dir_io(d,i,dir,sidx*32,prim,32,false))return false;
 if(prim[0]!=0x85)return false;
 u32 total=(1u+prim[1])*32;if(total>32*24)return false;
 static u8 set[32*24];
 if(!dir_io(d,i,dir,sidx*32,set,total,false))return false;
 put16(set+4,attr);put16(set+2,0);put16(set+2,rot_add(set,total,true));
 return dir_io(d,i,dir,sidx*32,set,total,true);
}

/* Public write ops: run the implementation, then land the staged
 * sectors (through the journal when one is mounted). A failed op
 * discards its uncommitted stage; batches already auto-flushed stay,
 * the same guarantee level as the FAT32 tx layer. */
bool exfat_create_file(block_device_t*d,const exfat_info_t*i,const char*p,const void*s,u64 z){bool ok=exfat_create_file_impl(d,i,p,s,z);if(ok)return xtx_flush();xtx_discard();return false;}
bool exfat_write_file(block_device_t*d,const exfat_info_t*i,const char*p,const void*s,u64 z){bool ok=exfat_write_file_impl(d,i,p,s,z);if(ok)return xtx_flush();xtx_discard();return false;}
bool exfat_write_range(block_device_t*d,const exfat_info_t*i,const char*p,u64 o,const void*s,u64 z){bool ok=exfat_write_range_impl(d,i,p,o,s,z);if(ok)return xtx_flush();xtx_discard();return false;}
bool exfat_mkdir(block_device_t*d,const exfat_info_t*i,const char*p){bool ok=exfat_mkdir_impl(d,i,p);if(ok)return xtx_flush();xtx_discard();return false;}
bool exfat_unlink(block_device_t*d,const exfat_info_t*i,const char*p){bool ok=exfat_unlink_impl(d,i,p);if(ok)return xtx_flush();xtx_discard();return false;}
bool exfat_rename(block_device_t*d,const exfat_info_t*i,const char*a,const char*b){bool ok=exfat_rename_impl(d,i,a,b);if(ok)return xtx_flush();xtx_discard();return false;}
bool exfat_set_attr(block_device_t*d,const exfat_info_t*i,const char*p,u8 a){bool ok=exfat_set_attr_impl(d,i,p,a);if(ok)return xtx_flush();xtx_discard();return false;}

/* /ALEXWAL: the journal file. It must be one contiguous run of at
 * least WAL_REGION_SECTORS sectors at the start of the volume's data
 * area usage; the WAL superblock lives in its first sectors, written
 * by wal_format through a temporary wal_t. */
bool exfat_locate_alexwal(block_device_t*d,const exfat_info_t*i,u32*first_out,u64*size_out,bool*nofat_out){
 exfat_dirent_t e;if(!find_in_dir(d,i,i->root_cluster,"ALEXWAL",&e))return false;
 if(e.attr&0x10)return false;
 if(first_out)*first_out=e.first_cluster;
 if(size_out)*size_out=e.size;
 if(nofat_out)*nofat_out=e.nofat;
 return true;
}
bool exfat_provision_wal(block_device_t*d,const exfat_info_t*i,u32*first_out){
 u32 first;u64 size;bool nofat;
 if(exfat_locate_alexwal(d,i,&first,&size,&nofat)){
  if(!nofat||size<(u64)WAL_REGION_SECTORS*512)return false;   /* exists but unusable */
  if(first_out)*first_out=first;
  return true;
 }
 static const u8 zeros[WAL_REGION_SECTORS*512]={0};
 if(!exfat_create_file(d,i,"/ALEXWAL",zeros,sizeof(zeros)))return false;
 if(!exfat_locate_alexwal(d,i,&first,&size,&nofat))return false;
 if(!nofat)return false;
 wal_t tw;if(!wal_format(&tw,d,cl_lba(i,first),WAL_REGION_SECTORS))return false;
 if(first_out)*first_out=first;
 return true;
}

/* ================= Phase 3 (o57): formatter =================
 * Raw layout writer for a fresh exFAT volume on a partition device
 * (used by the installer on the TARGET disk: direct device writes,
 * never staged, never through a mounted journal). Geometry mirrors
 * mkfs.exfat's choices where practical: FAT at sector 2048, one FAT,
 * cluster size by volume size. The upcase table is the canonical
 * table in compressed storage form (upcase_table.h). */
wal_t* exfat_get_wal(void){return exfat_wal;}
static u32 rot_add32(const u8*p,u64 n,bool boot_skip){
 u32 h=0;for(u64 k=0;k<n;k++){if(boot_skip&&(k==106||k==107||k==112))continue;h=((h&1)<<31)+(h>>1)+p[k];}return h;
}
static bool raw_wr(block_device_t*d,u64 l,const void*b,u32 secs){return d&&d->write&&d->write(d,l,secs,b);}
bool exfat_format(block_device_t*d,u32 serial){
 xtx_discard();
 if(!d||!d->write||d->block_size!=512)return false;
 u64 S=d->block_count;
 if(S<32768)return false;                       /* >= 16 MiB */
 u32 spc=S>2097152?64:(S>262144?16:4);
 u32 spc_shift=0;while((1u<<spc_shift)<spc)spc_shift++;
 u64 cb=(u64)spc*512;
 u32 fat_off=2048;
 u64 clusters=(S-fat_off)/spc;
 u32 fat_secs=0;
 for(int it=0;it<4;it++){fat_secs=(u32)(((clusters+2)*4+511)/512);clusters=(S-fat_off-fat_secs)/spc;}
 u64 heap_off=fat_off+fat_secs;
 if(clusters<16||clusters>0xFFFFFFF0u)return false;
 u64 bm_bytes=(clusters+7)/8;
 u32 bm_clusters=(u32)((bm_bytes+cb-1)/cb);
 u32 uc_clusters=(u32)((sizeof(upcase_compressed)+cb-1)/cb);
 u32 bm_cl=2,uc_cl=bm_cl+bm_clusters,root_cl=uc_cl+uc_clusters;
 if(root_cl>=clusters+2)return false;
 static u8 sec[512];
 /* ---- boot sectors (main 0..11, backup 12..23) ---- */
 static u8 boot[12*512];
 for(u32 k=0;k<sizeof(boot);k++)boot[k]=0;
 boot[0]=0xEB;boot[1]=0x76;boot[2]=0x90;
 { const char*oem="EXFAT   ";for(u32 k=0;k<8;k++)boot[3+k]=(u8)oem[k]; }
 put64(boot+72,S);
 put32(boot+80,fat_off);put32(boot+84,fat_secs);
 put32(boot+88,(u32)heap_off);put32(boot+92,(u32)clusters);
 put32(boot+96,root_cl);put32(boot+100,serial);
 boot[104]=0;boot[105]=1;                       /* FS revision 1.0 */
 boot[108]=9;boot[109]=(u8)spc_shift;boot[110]=1;boot[111]=0x80;
 boot[510]=0x55;boot[511]=0xAA;
 u32 bchk=rot_add32(boot,11*512,true);
 for(u32 k=0;k<128;k++)put32(boot+11*512+k*4,bchk);
 for(u32 s=0;s<12;s++)if(!raw_wr(d,s,boot+s*512,1))return false;
 for(u32 s=0;s<12;s++)if(!raw_wr(d,12+s,boot+s*512,1))return false;
 /* ---- FAT: media entries + chains for bitmap/upcase/root ---- */
 for(u32 s=0;s<fat_secs;s++){
  for(u32 k=0;k<512;k++)sec[k]=0;
  for(u32 e=0;e<128;e++){
   u32 c=s*128+e;u32 v=0;bool has=true;
   if(c==0)v=0xFFFFFFF8u;
   else if(c==1)v=0xFFFFFFFFu;
   else if(c>=bm_cl&&c<bm_cl+bm_clusters)v=(c+1<bm_cl+bm_clusters)?c+1:0xFFFFFFFFu;
   else if(c>=uc_cl&&c<uc_cl+uc_clusters)v=(c+1<uc_cl+uc_clusters)?c+1:0xFFFFFFFFu;
   else if(c==root_cl)v=0xFFFFFFFFu;
   else has=false;
   if(has)put32(sec+e*4,v);
  }
  if(!raw_wr(d,fat_off+s,sec,1))return false;
 }
 /* ---- allocation bitmap ---- */
 {
  static u8 bmsec[512];
  for(u64 byte=0;byte<bm_bytes;byte+=512){
   for(u32 k=0;k<512;k++)bmsec[k]=0;
   for(u64 b=byte;b<byte+512&&b<bm_bytes;b++){
    for(u32 z=0;z<8;z++){u64 cl=b*8+z+2;   /* bitmap bit n describes cluster n+2 */
     if(cl>=bm_cl&&cl<=root_cl)bmsec[b-byte]|=(u8)(1u<<z);}
   }
   if(!raw_wr(d,heap_off+(bm_cl-2)*(u64)spc+byte/512,bmsec,1))return false;
  }
  /* zero the rest of the bitmap's last cluster */
  u64 used_secs=(bm_bytes+511)/512,tot_secs=(u64)bm_clusters*spc;
  for(u32 k=0;k<512;k++)bmsec[k]=0;
  for(u64 s=used_secs;s<tot_secs;s++)if(!raw_wr(d,heap_off+(bm_cl-2)*(u64)spc+s,bmsec,1))return false;
 }
 /* ---- upcase table: canonical table in compressed storage form,
  * exactly as mkfs.exfat writes it. The entry checksum covers the
  * stored (compressed) bytes - verified against fsck.exfat. ---- */
 {
  u32 uc_len=sizeof(upcase_compressed);
  u32 uchk=rot_add32(upcase_compressed,uc_len,false);
  u64 uc_lba=heap_off+(uc_cl-2)*(u64)spc;
  if(!raw_wr(d,uc_lba,upcase_compressed,(uc_len+511)/512))return false;
  static const u8 z[512]={0};
  u64 want=(u64)uc_clusters*spc,have=(uc_len+511)/512;
  for(u64 s=have;s<want;s++)if(!raw_wr(d,uc_lba+s,z,1))return false;
  /* ---- root directory ---- */
  static u8 root[512];
  for(u32 k=0;k<512;k++)root[k]=0;
  u8*e=root;
  e[0]=0x81;put32(e+20,bm_cl);put64(e+24,bm_bytes);
  e=root+32;e[0]=0x82;put32(e+4,uchk);put32(e+20,uc_cl);put64(e+24,sizeof(upcase_compressed));
  e=root+64;e[0]=0x83;e[1]=8;
  { const char*lab="ALEXDATA";for(u32 k=0;k<8;k++){u16 ch=(u16)lab[k];e[2+k*2]=(u8)ch;e[3+k*2]=0;} }
  u64 root_lba=heap_off+(root_cl-2)*(u64)spc;
  if(!raw_wr(d,root_lba,root,1))return false;
  for(u32 k=0;k<512;k++)root[k]=0;
  for(u32 s=1;s<spc;s++)if(!raw_wr(d,root_lba+s,root,1))return false;
 }
 return d->flush?d->flush(d->ctx):true;
}
