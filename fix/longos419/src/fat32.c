#include "fat32.h"
void fat32_chain_cache_drop(void);   /* O50: defined beside fat32_read_range */
static u16 le16(const u8*p){return (u16)p[0]|((u16)p[1]<<8);} static u32 le32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static bool eqi(const char*a,const char*b){u32 i=0;for(;;i++){char x=a[i],y=b[i];if(x>='a'&&x<='z')x-=32;if(y>='a'&&y<='z')y-=32;if(x!=y)return false;if(!x)return true;}}
bool fat32_read_sector(block_device_t*d,u64 l,void*b){return d&&d->read&&d->block_size==512&&l<d->block_count&&d->read(d,l,1,b);} /* s125 */
static u32 cluster_limit(const fat32_info_t*i){if(!i||!i->sectors_per_cluster||i->total_sectors<=i->data_lba)return 0;u64 n=((u64)i->total_sectors-i->data_lba)/i->sectors_per_cluster+2;if(n>0x0ffffff7u)return 0;return (u32)n;}
static bool cluster_valid(const fat32_info_t*i,u32 cl){u32 lim=cluster_limit(i);return lim>2&&cl>=2&&cl<lim;}
static bool valid(const fat32_info_t*i){
 if(!i||i->bytes_per_sector!=512||!i->sectors_per_cluster||i->sectors_per_cluster>128||
    (i->sectors_per_cluster&(i->sectors_per_cluster-1))||!i->reserved||!i->sectors_per_fat||
    !i->fats||i->fats>2||i->root_cluster<2||!i->total_sectors||i->data_lba>=i->total_sectors||
    i->fat_lba!=i->reserved)return false;
 u64 fat_end=(u64)i->fat_lba+(u64)i->fats*i->sectors_per_fat;
 if(fat_end>i->data_lba||i->data_lba!=fat_end)return false;
 u32 lim=cluster_limit(i);if(!cluster_valid(i,i->root_cluster))return false;
 if((u64)i->sectors_per_fat*128u<lim||lim>0x0ffffff7u)return false;
 return true;
}
bool fat32_mount(block_device_t*d,fat32_info_t*i){
 if(!d||!i||d->block_size!=512)return false;u8 b[512];if(!fat32_read_sector(d,0,b))return false;if(b[510]!=0x55||b[511]!=0xaa)return false;
 u32 tot=le16(b+19);if(!tot)tot=le32(b+32);u32 spf=le32(b+36);u16 rsv=le16(b+14);u8 nf=b[16],spc=b[13];u32 root=le32(b+44);
 if(le16(b+11)!=512||!spc||spc>128||(spc&(spc-1))||!nf||nf>2||!rsv||!spf||root<2||!tot||tot>d->block_count)return false;
 u64 data=(u64)rsv+(u64)nf*spf;if(data>=tot||data>0xffffffffu)return false;
 i->bytes_per_sector=512;i->sectors_per_cluster=spc;i->reserved=rsv;i->fsinfo_sector=le16(b+48);i->backup_boot_sector=le16(b+50);i->fats=nf;i->sectors_per_fat=spf;i->root_cluster=root;i->total_sectors=tot;i->fat_lba=rsv;i->data_lba=(u32)data;i->root_dir_cluster_count=0;
 return valid(i);
}
static bool fat_entry(block_device_t*d,const fat32_info_t*i,u32 cl,u32*out){if(!valid(i)||!cluster_valid(i,cl))return false;u8 b[512];u64 off=(u64)cl*4,fs=off/512;if(fs>=i->sectors_per_fat)return false;u64 lba=(u64)i->fat_lba+fs;if(lba>=i->data_lba||!fat32_read_sector(d,lba,b))return false;*out=le32(b+(off%512))&0x0fffffff;return true;}
static u64 cl_lba(const fat32_info_t*i,u32 cl){if(!cluster_valid(i,cl))return i?i->total_sectors:0;return i->data_lba+(u64)(cl-2)*i->sectors_per_cluster;}
static bool next_cluster(block_device_t*d,const fat32_info_t*i,u32 cl,u32*out){u32 n;if(!cluster_valid(i,cl)||!fat_entry(d,i,cl,&n))return false;if(n>=0x0ffffff8)return false;if(n<2||n>=0x0ffffff0||!cluster_valid(i,n))return false;*out=n;return true;}
static void short_name(const u8*e,char*out){u32 p=0;for(u32 i=0;i<8&&e[i]!=' ';i++)out[p++]=(char)e[i];if(e[8]!=' '){out[p++]='.';for(u32 i=8;i<11&&e[i]!=' ';i++)out[p++]=(char)e[i];}out[p]=0;}
typedef struct {char name[128];u8 checksum;u8 expected;bool active;bool valid;} lfn_state_t;
static void lfn_reset(lfn_state_t*s){for(u32 z=0;z<128;z++)s->name[z]=0;s->checksum=0;s->expected=0;s->active=false;s->valid=true;}
static u8 lfn_checksum(const u8 n[11]);
static void lfn_add(lfn_state_t*s,const u8*e){
 u8 ord=e[0]&0x1f;if(e[0]&0x40){lfn_reset(s);s->active=true;s->expected=ord;s->checksum=e[13];if(!ord||ord>10)s->valid=false;}
 if(!s->active||!ord||ord>10||ord!=s->expected||e[13]!=s->checksum||e[11]!=0x0f||e[12]!=0||le16(e+26)!=0){s->valid=false;return;}
 u32 base=(ord-1)*13;const u8 pos[]={1,3,5,7,9,14,16,18,20,22,24,28,30};for(u32 j=0;j<13;j++){u16 c=le16(e+pos[j]);if(base+j<127){if(c==0||c==0xffff)s->name[base+j]=0;else s->name[base+j]=(c<128)?(char)c:'?';}}
 s->expected--;
}
static bool lfn_finish(lfn_state_t*s,const u8*e,char*out){bool ok=s->active&&s->valid&&s->expected==0&&s->checksum==lfn_checksum(e);if(ok){u32 k=0;while(k<127&&s->name[k]){out[k]=s->name[k];k++;}out[k]=0;ok=k>0;}s->active=false;return ok;}
static bool find_in_dir(block_device_t*d,const fat32_info_t*i,u32 dir,const char*want,u32*outcl,u32*outsize,u8*outattr){if(!valid(i)||!cluster_valid(i,dir)||!want)return false;u8 sec[512];lfn_state_t lfn;lfn_reset(&lfn);u32 cl=dir;for(u32 chain=0;chain<262144;chain++){for(u32 s=0;s<i->sectors_per_cluster;s++){if(!fat32_read_sector(d,cl_lba(i,cl)+s,sec))return false;for(u32 off=0;off<512;off+=32){u8*e=sec+off;if(e[0]==0x00)return false;if(e[0]==0xe5){lfn_reset(&lfn);continue;}u8 attr=e[11];if(attr==0x0f){lfn_add(&lfn,e);continue;}if(attr&0x08){lfn_reset(&lfn);continue;}char name[128];if(!lfn_finish(&lfn,e,name))short_name(e,name);lfn_reset(&lfn);if(e[0]=='.')continue;if(eqi(name,want)){u32 first=((u32)le16(e+20)<<16)|le16(e+26);if(outcl)*outcl=first;if(outsize)*outsize=le32(e+28);if(outattr)*outattr=attr;return true;}}}u32 n;if(!next_cluster(d,i,cl,&n))return false;cl=n;}return false;}
static bool resolve_parent(block_device_t*d,const fat32_info_t*i,const char*path,u32*out_dir,char*out_leaf){
 if(!path||!out_dir||!out_leaf||!valid(i))return false;u32 dir=i->root_cluster,p=0;char comp[128];
 while(path[p]=='/')p++;if(!path[p])return false;
 for(;;){u32 k=0;while(path[p]&&path[p]!='/'){if(k>=127)return false;comp[k++]=path[p++];}if(!k)return false;comp[k]=0;
  while(path[p]=='/')p++;if(!path[p]){for(u32 j=0;j<=k;j++)out_leaf[j]=comp[j];*out_dir=dir;return true;}
  if((k==1&&comp[0]=='.')||(k==2&&comp[0]=='.'&&comp[1]=='.'))return false;
  u32 cl=0,sz=0;u8 attr=0;if(!find_in_dir(d,i,dir,comp,&cl,&sz,&attr)||!(attr&0x10)||!cluster_valid(i,cl))return false;dir=cl;
 }
}
bool fat32_read_file(block_device_t*d,const fat32_info_t*i,const char*path,void*out,u64 cap,u64*outn){if(outn)*outn=0;if(!valid(i)||!path||!out)return false;u32 dir=0;char leaf[128];if(!resolve_parent(d,i,path,&dir,leaf))return false;u32 first=0,size=0;u8 attr=0;if(!find_in_dir(d,i,dir,leaf,&first,&size,&attr)||attr&0x10||(size&&!cluster_valid(i,first)))return false;if(outn)*outn=size;if(cap<size)return false;u8 sec[512];u64 done=0;u32 cl=first;for(u32 chain=0;chain<262144&&done<size;chain++){for(u32 s=0;s<i->sectors_per_cluster&&done<size;s++){if(!fat32_read_sector(d,cl_lba(i,cl)+s,sec))return false;u64 take=512;if(take>size-done)take=size-done;for(u64 z=0;z<take;z++)((u8*)out)[done+z]=sec[z];done+=take;}if(done>=size)break;if(!next_cluster(d,i,cl,&cl))return false;}return done==size;}
u32 fat32_file_count(block_device_t*d,const fat32_info_t*i){if(!valid(i))return 0;u32 n=0;u8 sec[512];u32 cl=i->root_cluster;lfn_state_t lfn;lfn_reset(&lfn);for(u32 chain=0;chain<262144;chain++){for(u32 s=0;s<i->sectors_per_cluster;s++){if(!fat32_read_sector(d,cl_lba(i,cl)+s,sec))return n;for(u32 off=0;off<512;off+=32){u8*e=sec+off;if(e[0]==0x00)return n;if(e[0]==0xe5){lfn_reset(&lfn);continue;}if(e[11]==0x0f){lfn_add(&lfn,e);continue;}if(!(e[11]&0x08))n++;lfn_reset(&lfn);}}u32 nx;if(!next_cluster(d,i,cl,&nx))break;cl=nx;}return n;}
bool fat32_list(block_device_t*d,const fat32_info_t*i,u32 idx,fat32_dirent_t*out){if(!out||!valid(i))return false;u8 sec[512];u32 cl=i->root_cluster,n=0;lfn_state_t lfn;lfn_reset(&lfn);for(u32 chain=0;chain<262144;chain++){for(u32 s=0;s<i->sectors_per_cluster;s++){if(!fat32_read_sector(d,cl_lba(i,cl)+s,sec))return false;for(u32 off=0;off<512;off+=32){u8*e=sec+off;if(e[0]==0x00)return false;if(e[0]==0xe5){lfn_reset(&lfn);continue;}u8 a=e[11];if(a==0x0f){lfn_add(&lfn,e);continue;}if(a&0x08){lfn_reset(&lfn);continue;}if(n++==idx){if(!lfn_finish(&lfn,e,out->name))short_name(e,out->name);out->size=le32(e+28);out->attr=a;return true;}lfn_reset(&lfn);}}u32 nx;if(!next_cluster(d,i,cl,&nx))return false;cl=nx;}return false;}


/* Alex OS 4.9: bounded FAT32 write transactions. All target sectors are staged
 * in memory and published through one WAL redo transaction. A write is rejected
 * before commit if its complete data+metadata footprint exceeds WAL_MAX_SECTORS. */
static bool locate_entry(block_device_t*d,const fat32_info_t*i,u32 dir,const char*want,u64*out_lba,u32*out_off,u32*outcl,u32*outsize){u8 sec[512];lfn_state_t lfn;lfn_reset(&lfn);u32 cl=dir;for(u32 chain=0;chain<262144;chain++){for(u32 s=0;s<i->sectors_per_cluster;s++){u64 l=cl_lba(i,cl)+s;if(!fat32_read_sector(d,l,sec))return false;for(u32 off=0;off<512;off+=32){u8*e=sec+off;if(e[0]==0)return false;if(e[0]==0xe5){lfn_reset(&lfn);continue;}if(e[11]==0x0f){lfn_add(&lfn,e);continue;}if(e[11]&0x08){lfn_reset(&lfn);continue;}char name[128];if(!lfn_finish(&lfn,e,name))short_name(e,name);lfn_reset(&lfn);if(e[0]=='.')continue;if(eqi(name,want)){if(out_lba)*out_lba=l;if(out_off)*out_off=off;if(outcl)*outcl=((u32)le16(e+20)<<16)|le16(e+26);if(outsize)*outsize=le32(e+28);return true;}}}u32 nx;if(!next_cluster(d,i,cl,&nx))return false;cl=nx;}return false;}
static wal_t *fat32_wal;
void fat32_set_wal(wal_t *w){fat32_wal=w;}
#define FAT_TX_MAX WAL_MAX_SECTORS
static u64 tx_lba[FAT_TX_MAX];
static u8 tx_image[FAT_TX_MAX][512];
static u32 tx_count;
static int tx_sector(block_device_t*d,u64 lba){
 if(lba>=d->block_count)return -1;
 for(u32 i=0;i<tx_count;i++)if(tx_lba[i]==lba)return (int)i;
 if(tx_count>=FAT_TX_MAX)return -1;
 u32 n=tx_count++;if(!fat32_read_sector(d,lba,tx_image[n])){tx_count--;return -1;}tx_lba[n]=lba;return (int)n;
}
static u32 tx_get32(const u8*p){return le32(p);}
static void tx_put32(u8*p,u32 v){p[0]=(u8)v;p[1]=(u8)(v>>8);p[2]=(u8)(v>>16);p[3]=(u8)(v>>24);}
static bool tx_fat_set(block_device_t*d,const fat32_info_t*i,u32 cl,u32 value){
 if(cl<2)return false;u64 off=(u64)cl*4;u32 fs=(u32)(off/512),pos=(u32)(off%512);
 for(u32 f=0;f<i->fats;f++){u64 l=(u64)i->fat_lba+(u64)f*i->sectors_per_fat+fs;int k=tx_sector(d,l);if(k<0)return false;u32 old=tx_get32(tx_image[k]+pos);tx_put32(tx_image[k]+pos,(old&0xf0000000u)|(value&0x0fffffffu));}
 return true;
}
/* Windowed FAT reader for chain walks and free-cluster scans: both
 * move monotonically through FAT sectors, so reading entry-by-entry
 * through fat_entry() re-read the same sector up to 128 times. The
 * window keeps the current FAT sector in a caller-owned buffer.
 * Semantics are identical to fat_entry() (first FAT copy). */
typedef struct { u8 b[512]; u64 sec; bool ok; } fatwin_t;
static bool fatwin_get(block_device_t*d,const fat32_info_t*i,fatwin_t*w,u32 cl,u32*out){
 u64 off=(u64)cl*4,fs=off/512;
 if(!w->ok||w->sec!=fs){
  if(fs>=i->sectors_per_fat)return false;
  u64 lba=(u64)i->fat_lba+fs;
  if(lba>=i->data_lba||!fat32_read_sector(d,lba,w->b))return false;
  w->sec=fs;w->ok=true;
 }
 *out=le32(w->b+(off%512))&0x0fffffff;return true;
}
/* Batched BACKWARD chain linking for chain growth (shared by
 * fat32_write_file phase A and fat32_write_range). Entries are set
 * from the tail backwards - EOC on the last new cluster first, the
 * old chain's last entry last of all - and committed whenever the
 * 8-sector tx staging fills. At every commit boundary the old chain
 * is untouched (still EOC-terminated) and the already-linked new
 * clusters form an unreachable, internally valid island: a crash
 * leaks clusters but can never leave a pointer into a zero FAT
 * entry, which would poison every later chain walk of the file.
 * (The previous forward one-link-per-transaction order had exactly
 * that dangling state between its transactions.) Staging is rolled
 * back per entry so a FAT entry's mirror copies never split across
 * two transactions. */
static bool tx_link_batch(block_device_t*d,const fat32_info_t*i,const u32*chain,u32 no,u32 need){
 tx_count=0;
 for(u32 kk=need;kk-->no;){
  u32 want=(kk+1<need)?chain[kk+1]:0x0fffffffu;
  u32 snap=tx_count;
  if(!tx_fat_set(d,i,chain[kk],want)){
   tx_count=snap;
   if(snap&&!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
   tx_count=0;
   if(!tx_fat_set(d,i,chain[kk],want))return false;
  }
 }
 if(no){
  u32 snap=tx_count;
  if(!tx_fat_set(d,i,chain[no-1],chain[no])){
   tx_count=snap;
   if(snap&&!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
   tx_count=0;
   if(!tx_fat_set(d,i,chain[no-1],chain[no]))return false;
  }
 }
 if(tx_count&&!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
 return true;
}
static u32 tx_cluster_limit(const fat32_info_t*i){if(i->total_sectors<=i->data_lba)return 0;return (i->total_sectors-i->data_lba)/i->sectors_per_cluster+2;}
static bool tx_is_allocated(const u32*a,u32 n,u32 c){for(u32 k=0;k<n;k++)if(a[k]==c)return true;return false;}
/* N9: the scan takes a start hint. The accumulation loops below pick
 * strictly ascending clusters (each pick is the lowest cluster that
 * is free on disk and not already picked in this call, so every
 * cluster below the previous pick is on-disk-used or already in the
 * exclusion array). Restarting the scan at cluster 2 for every pick
 * made a whole-file write O(need^3) in exclusion checks - a 15 MiB
 * file on a 1-sector-cluster volume (~30k clusters) never finished.
 * Starting at prev_pick+1 skips only clusters that would be rejected
 * anyway and returns the identical pick; single-shot callers pass 2
 * and keep the original behavior. */
static bool tx_find_free(block_device_t*d,const fat32_info_t*i,const u32*a,u32 n,u32 start,u32*out){u32 lim=tx_cluster_limit(i);fatwin_t w;w.sec=0;w.ok=false;for(u32 c=start<2?2:start;c<lim;c++){u32 v;if(!fatwin_get(d,i,&w,c,&v))return false;if(v==0&&!tx_is_allocated(a,n,c)){*out=c;return true;}}return false;}
static bool tx_collect(block_device_t*d,const fat32_info_t*i,u32 first,u32*out,u32 cap,u32*n){*n=0;if(first<2)return true;fatwin_t w;w.sec=0;w.ok=false;u32 c=first;for(u32 k=0;k<cap;k++){for(u32 j=0;j<*n;j++)if(out[j]==c)return false;out[(*n)++]=c;u32 v;if(!fatwin_get(d,i,&w,c,&v))return false;if(v>=0x0ffffff8)return true;if(v<2||v>=0x0ffffff0)return false;c=v;}return false;}
static bool tx_write_file_data(block_device_t*d,const fat32_info_t*i,u32 cl,u64 file_off,const u8*src,u64 size){u64 cb=(u64)i->sectors_per_cluster*512;for(u32 s=0;s<i->sectors_per_cluster;s++){u64 l=cl_lba(i,cl)+s;int k=tx_sector(d,l);if(k<0)return false;for(u32 q=0;q<512;q++){u64 p=file_off+(u64)s*512+q;tx_image[k][q]=p<size?src[p]:0;}}(void)cb;return true;}
bool fat32_write_file(block_device_t*d,const fat32_info_t*i,const char*path,const void*src,u64 size){fat32_chain_cache_drop();
 if(!d||!i||!path||(!src&&size)||!d->write||!valid(i)||size>0xffffffffu||!fat32_wal||!fat32_wal->mounted)return false;
 /* The on-disk WAL is only accepted inside BPB-reserved sectors 12..21. */
 if(i->reserved < 12u+WAL_REGION_SECTORS || (i->fsinfo_sector>=12u&&i->fsinfo_sector<12u+WAL_REGION_SECTORS) || (i->backup_boot_sector>=12u&&i->backup_boot_sector<12u+WAL_REGION_SECTORS) || fat32_wal->dev!=d || fat32_wal->start_lba!=12 || fat32_wal->region_sectors!=WAL_REGION_SECTORS)return false;
 u32 dir=0;char leaf[128];if(!resolve_parent(d,i,path,&dir,leaf))return false;
 u64 ent_lba=0;u32 ent_off=0,first=0,oldsize=0;if(!locate_entry(d,i,dir,leaf,&ent_lba,&ent_off,&first,&oldsize))return false;
 u8 entsec[512];if(!fat32_read_sector(d,ent_lba,entsec)||(entsec[ent_off+11]&0x10))return false;
 (void)oldsize;
 u32 cap=tx_cluster_limit(i);if(cap<2||cap>262144)return false;static u32 oldchain[262144],allocated[262144],newchain[262144];u32 no=0,na=0;
 if(!tx_collect(d,i,first,oldchain,cap,&no))return false;
 u64 cb=(u64)i->sectors_per_cluster*512;u32 need=(u32)((size+cb-1)/cb);if(need>cap||need>262144)return false;
 /* Determine allocations without mutating the live filesystem. */
 while(no+na<need){u32 c;if(!tx_find_free(d,i,allocated,na,na?allocated[na-1]+1:2,&c))return false;allocated[na++]=c;}
 for(u32 k=0;k<need;k++)newchain[k]=k<no?oldchain[k]:allocated[k-no];
 /* Publish the whole write as ONE WAL transaction whenever its exact
  * footprint fits (data sectors + changed FAT sectors in every copy +
  * the directory sector <= WAL_MAX_SECTORS): every crash cut then
  * recovers either the complete old file or the complete new file,
  * the guarantee the original bounded writer gave. Only an oversized
  * write falls back to the phased path further below. */
 {
  u32 seen_sec[64]; u32 nsec=0; bool ofat=false;
  for(u32 k=0;k<need&&!ofat;k++){
   u32 want=(k+1<need)?newchain[k+1]:0x0fffffffu; u32 cur=0;
   if(!fat_entry(d,i,newchain[k],&cur))return false;
   if((cur&0x0fffffffu)!=want){ u32 fs=(u32)(((u64)newchain[k]*4)/512); bool dup=false; for(u32 j=0;j<nsec;j++)if(seen_sec[j]==fs)dup=true; if(!dup){ if(nsec>=64)ofat=true; else seen_sec[nsec++]=fs; } }
  }
  for(u32 k=need;k<no&&!ofat;k++){
   u32 cur=0; if(!fat_entry(d,i,oldchain[k],&cur))return false;
   if(cur!=0){ u32 fs=(u32)(((u64)oldchain[k]*4)/512); bool dup=false; for(u32 j=0;j<nsec;j++)if(seen_sec[j]==fs)dup=true; if(!dup){ if(nsec>=64)ofat=true; else seen_sec[nsec++]=fs; } }
  }
  u64 data_secs=(u64)need*i->sectors_per_cluster;
  if(!ofat && data_secs + (u64)nsec*i->fats + 1 <= WAL_MAX_SECTORS){
   tx_count=0;
   for(u32 k=0;k<need;k++){
    u32 want=(k+1<need)?newchain[k+1]:0x0fffffffu;
    if(!tx_write_file_data(d,i,newchain[k],(u64)k*cb,(const u8*)src,size))return false;
    u32 cur=0; if(!fat_entry(d,i,newchain[k],&cur))return false;
    if((cur&0x0fffffffu)!=want&&!tx_fat_set(d,i,newchain[k],want))return false;
   }
   for(u32 k=need;k<no;k++){
    u32 cur=0; if(!fat_entry(d,i,oldchain[k],&cur))return false;
    if(cur!=0&&!tx_fat_set(d,i,oldchain[k],0))return false;
   }
   {int ek=tx_sector(d,ent_lba);if(ek<0)return false;u8*e=tx_image[ek]+ent_off;u32 nf=need?newchain[0]:0;e[20]=(u8)(nf>>16);e[21]=(u8)(nf>>24);e[26]=(u8)nf;e[27]=(u8)(nf>>8);tx_put32(e+28,(u32)size);}
   return wal_commit(fat32_wal,tx_lba,tx_image,tx_count);
  }
 }
 /* Multi-transaction fallback for oversized writes (a single redo
  * record caps at WAL_MAX_SECTORS, so a large file's data + both FATs
  * + dir entry can never be one transaction). Phases, each committed
  * atomically:
  *  A. link newly allocated clusters into the chain, BACKWARD from
  *     the tail in FAT-capacity batches (see tx_link_batch);
  *  B. payload sectors, up to 8 per transaction;
  *  C. directory entry (first cluster + size) plus, when shrinking,
  *     the end-of-chain mark on the new last cluster;
  *  D. release the shrunken tail, one cluster per transaction.
  * A crash between phases leaves either the old size or the new size
  * in the directory; the chain is valid at every phase boundary. */
 if(need>no&&!tx_link_batch(d,i,newchain,no,need))return false; /* when no==0 the first cluster is unreferenced until phase C: a crash leaks it, never corrupts */
 /* Phase B: payload in batches of WAL_MAX_SECTORS sector images. */
 {
  u64 total_secs=(u64)need*i->sectors_per_cluster;
  for(u64 base=0;base<total_secs;){
   u32 batch=(u32)((total_secs-base)>WAL_MAX_SECTORS?WAL_MAX_SECTORS:(total_secs-base));
   tx_count=0;
   for(u32 s2=0;s2<batch;s2++){
    u64 secidx=base+s2;
    u32 cl=newchain[secidx/i->sectors_per_cluster];
    u64 l=cl_lba(i,cl)+(secidx%i->sectors_per_cluster);
    int k=tx_sector(d,l);if(k<0)return false;
    u64 foff=secidx*512;
    for(u32 q=0;q<512;q++){u64 p=foff+q;tx_image[k][q]=p<size?((const u8*)src)[p]:0;}
   }
   if(!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
   base+=batch;
  }
 }
 /* Phase C: directory entry (+ EOC fix when shrinking). */
 tx_count=0;
 if(need&&need<no&&!tx_fat_set(d,i,newchain[need-1],0x0fffffff))return false;
 {int ek=tx_sector(d,ent_lba);if(ek<0)return false;u8*e=tx_image[ek]+ent_off;u32 nf=need?newchain[0]:0;e[20]=(u8)(nf>>16);e[21]=(u8)(nf>>24);e[26]=(u8)nf;e[27]=(u8)(nf>>8);tx_put32(e+28,(u32)size);}
 if(!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
 /* Phase D: release the tail clusters one transaction at a time. */
 for(u32 k=need;k<no;k++){
  tx_count=0;
  if(!tx_fat_set(d,i,oldchain[k],0))return false;
  if(!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
 }
 return true;
}


/* ---- O9 ranged I/O ------------------------------------------------
 * In-place byte-range read/write, so a small patch to a large file no
 * longer costs a whole-file read + rewrite. Chain bookkeeping is
 * bounded at RANGE_MAX_CHAIN clusters; longer chains return false and
 * the caller (vfs) falls back to the staged whole-file path, so the
 * bound costs speed on huge files, never correctness. */
#define RANGE_MAX_CHAIN 8192u
static u32 rg_old[RANGE_MAX_CHAIN], rg_alloc[RANGE_MAX_CHAIN], rg_chain[RANGE_MAX_CHAIN];

static u32 cc_first; static u64 cc_idx; static u32 cc_cl; static bool cc_ok;
void fat32_chain_cache_drop(void){ cc_ok = false; }
bool fat32_read_range(block_device_t*d,const fat32_info_t*i,const char*path,u64 off,void*out,u64 len,u64*outn){
 if(outn)*outn=0;
 if(!valid(i)||!path||!out||!d)return false;
 u32 dir=0;char leaf[128];if(!resolve_parent(d,i,path,&dir,leaf))return false;
 u32 first=0,size=0;u8 attr=0;if(!find_in_dir(d,i,dir,leaf,&first,&size,&attr)||(attr&0x10))return false;
 if(off>=size)return true; /* at/past EOF: zero bytes, not an error */
 if(len>size-off)len=size-off;
 if(len&&!cluster_valid(i,first))return false;
 u64 cb=(u64)i->sectors_per_cluster*512;
 u32 cl=first;u64 skip=off/cb;
 /* O50: sequential chain cache — range reads of one file in ascending
    order resume the cluster walk where the last call stopped instead
    of re-walking from the first cluster (a 27 MB ELF load through
    per-page reads was O(n^2) FAT hops). Any write op drops the cache. */
 if(cc_ok && cc_first == first && skip >= cc_idx){ cl = cc_cl; for(u64 k = cc_idx; k < skip; k++){ u32 nx; if(!next_cluster(d,i,cl,&nx))return false; cl = nx; } }
   else { for(u64 k=0;k<skip;k++){u32 nx;if(!next_cluster(d,i,cl,&nx))return false;cl=nx;} }
   cc_first = first; cc_idx = skip; cc_cl = cl; cc_ok = true;
 u8 sec[512];u64 done=0,pos=off;
 while(done<len){
  u32 sidx=(u32)((pos%cb)/512),soff=(u32)(pos%512);
  if(!fat32_read_sector(d,cl_lba(i,cl)+sidx,sec))return false;
  u64 take=512-soff;if(take>len-done)take=len-done;
  for(u64 z=0;z<take;z++)((u8*)out)[done+z]=sec[soff+z];
  done+=take;pos+=take;
  if(pos%cb==0&&done<len){u32 nx;if(!next_cluster(d,i,cl,&nx))return false;cl=nx;}
 }
 if(outn)*outn=done;
 return true;
}

/* Stage file sector sidx of the patched file into the tx buffers.
 * Bytes inside [span_lo,span_hi) come from the patch (src at off) or
 * the zero gap; bytes of freshly allocated clusters past the old EOF
 * are zeroed; everything else keeps its current on-disk content. */
static bool rg_stage_sector(block_device_t*d,const fat32_info_t*i,u64 sidx,u64 span_lo,u64 span_hi,u64 off,const u8*src,u64 oldsize,u32 no){
 u32 cidx=(u32)(sidx/i->sectors_per_cluster);
 u32 cl=rg_chain[cidx];
 int k=tx_sector(d,cl_lba(i,cl)+(u32)(sidx%i->sectors_per_cluster));if(k<0)return false;
 u64 base=sidx*512;bool fresh=cidx>=no;
 for(u32 q=0;q<512;q++){
  u64 p=base+q;
  if(p>=span_lo&&p<span_hi)tx_image[k][q]=p<off?(u8)0:src[p-off];
  else if(fresh&&p>=oldsize)tx_image[k][q]=0;
 }
 return true;
}
static bool rg_stage_dirent(block_device_t*d,u64 ent_lba,u32 ent_off,u32 first,u64 newsize){
 int ek=tx_sector(d,ent_lba);if(ek<0)return false;u8*e=tx_image[ek]+ent_off;
 e[20]=(u8)(first>>16);e[21]=(u8)(first>>24);e[26]=(u8)first;e[27]=(u8)(first>>8);tx_put32(e+28,(u32)newsize);return true;
}

bool fat32_write_range(block_device_t*d,const fat32_info_t*i,const char*path,u64 off,const void*src,u64 len){fat32_chain_cache_drop();
 if(!d||!i||!path||(!src&&len)||!d->write||!valid(i)||!fat32_wal||!fat32_wal->mounted)return false;
 if(i->reserved < 12u+WAL_REGION_SECTORS || (i->fsinfo_sector>=12u&&i->fsinfo_sector<12u+WAL_REGION_SECTORS) || (i->backup_boot_sector>=12u&&i->backup_boot_sector<12u+WAL_REGION_SECTORS) || fat32_wal->dev!=d || fat32_wal->start_lba!=12 || fat32_wal->region_sectors!=WAL_REGION_SECTORS)return false;
 u32 dir=0;char leaf[128];if(!resolve_parent(d,i,path,&dir,leaf))return false;
 u64 ent_lba=0;u32 ent_off=0,first=0,oldsize=0;if(!locate_entry(d,i,dir,leaf,&ent_lba,&ent_off,&first,&oldsize))return false;
 u8 entsec[512];if(!fat32_read_sector(d,ent_lba,entsec)||(entsec[ent_off+11]&0x10))return false;
 u64 newsize=off+len>oldsize?off+len:oldsize;
 if(newsize>0xffffffffu)return false;
 u64 cb=(u64)i->sectors_per_cluster*512;
 if(tx_cluster_limit(i)<2)return false;
 u32 no=0,na=0;
 if(!tx_collect(d,i,first,rg_old,RANGE_MAX_CHAIN,&no))return false;
 u32 need=(u32)((newsize+cb-1)/cb);
 if(need>RANGE_MAX_CHAIN)return false;
 while(no+na<need){u32 c;if(!tx_find_free(d,i,rg_alloc,na,na?rg_alloc[na-1]+1:2,&c))return false;rg_alloc[na++]=c;}
 for(u32 k=0;k<need;k++)rg_chain[k]=k<no?rg_old[k]:rg_alloc[k-no];
 if(len==0&&newsize==oldsize)return true;
 u64 span_lo=off<oldsize?off:oldsize, span_hi=off+len;
 u64 sec_lo=span_lo/512, sec_hi=(span_hi+511)/512;
 bool grow=need>no;
 bool dirent_changes=(newsize!=oldsize)||(first==0&&need>0);
 /* Single-transaction fast path: link changes + data sectors + the
  * directory sector all fit one WAL commit -> old-or-new atomicity,
  * the common case for small patches and short appends. */
 {
  u32 seen[16];u32 ns=0;
  if(grow)for(u32 k=no?no-1:0;k<need;k++){u32 fs=(u32)(((u64)rg_chain[k]*4)/512);bool dup=false;for(u32 j=0;j<ns;j++)if(seen[j]==fs)dup=true;if(!dup&&ns<16)seen[ns++]=fs;}
  u64 foot=(sec_hi-sec_lo)+(u64)ns*i->fats+(dirent_changes?1:0);
  if(foot<=WAL_MAX_SECTORS){
   tx_count=0;
   if(grow)for(u32 k=no?no-1:0;k<need;k++){u32 want=(k+1<need)?rg_chain[k+1]:0x0fffffffu;if(!tx_fat_set(d,i,rg_chain[k],want))return false;}
   for(u64 s2=sec_lo;s2<sec_hi;s2++)if(!rg_stage_sector(d,i,s2,span_lo,span_hi,off,(const u8*)src,oldsize,no))return false;
   if(dirent_changes&&!rg_stage_dirent(d,ent_lba,ent_off,need?rg_chain[0]:0,newsize))return false;
   return wal_commit(fat32_wal,tx_lba,tx_image,tx_count);
  }
 }
 /* Phased path (same discipline as fat32_write_file): A link new
  * clusters one transaction each, B data in <=8-sector batches,
  * C the directory entry. The size only becomes visible at C, so a
  * crash mid-write keeps the old size with a valid chain; data
  * inside the old size may be partially patched, exactly the
  * guarantee class of the oversized path in fat32_write_file. */
 if(grow&&!tx_link_batch(d,i,rg_chain,no,need))return false;
 for(u64 base=sec_lo;base<sec_hi;){
  u32 batch=(u32)((sec_hi-base)>WAL_MAX_SECTORS?WAL_MAX_SECTORS:(sec_hi-base));
  tx_count=0;
  for(u32 s2=0;s2<batch;s2++)if(!rg_stage_sector(d,i,base+s2,span_lo,span_hi,off,(const u8*)src,oldsize,no))return false;
  if(!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
  base+=batch;
 }
 if(dirent_changes){
  tx_count=0;
  if(!rg_stage_dirent(d,ent_lba,ent_off,need?rg_chain[0]:0,newsize))return false;
  if(!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
 }
 return true;
}

/* Create a regular or bounded ASCII-LFN entry in the same redo transaction as
 * data/FAT changes. Directory growth is staged atomically when short-name slots
 * are exhausted; LFN growth remains fail-closed until alias allocation is safe. */
static bool tx_short_name(const char *name,u8 out[11]){
 u32 n=0,base=0,ext=0;bool dot=false;
 for(u32 k=0;name[k];k++){
  char c=name[k];
  if(c=='\\'||c=='/'||c==':')return false;
  if(c=='.'){if(dot)return false;dot=true;continue;}
  if(c<33||c>126||c=='"'||c=='*'||c=='+'||c==','||c==';'||c=='<'||c=='='||c=='>'||c=='?'||c=='['||c==']'||c=='|')return false;
  if(c>='a'&&c<='z')c=(char)(c-32);
  if(!dot){if(base>=8)return false;out[base++]=(u8)c;}else{if(ext>=3)return false;out[8+ext++]=(u8)c;}
  n++;
 }
 if(!n||base==0)return false;
 while(base<8)out[base++]=' ';
 while(ext<3)out[8+ext++]=' ';
 return true;
}
static bool tx_find_slot(block_device_t*d,const fat32_info_t*i,u32 dir,const u8 shortname[11],u64*out_lba,u32*out_off){
 u8 sec[512];u32 cl=dir;bool have=false;u64 candidate_lba=0;u32 candidate_off=0;
 for(u32 chain=0;chain<262144;chain++){
  for(u32 s=0;s<i->sectors_per_cluster;s++){
   u64 l=cl_lba(i,cl)+s;if(!fat32_read_sector(d,l,sec))return false;
   for(u32 off=0;off<512;off+=32){u8*e=sec+off;
    if(e[0]==0xe5){if(!have){have=true;candidate_lba=l;candidate_off=off;}continue;}
    if(e[0]==0){if(!have&&off<=448){have=true;candidate_lba=l;candidate_off=off;}goto scanned;}
    if(e[11]==0x0f||(e[11]&0x08))continue;
    bool same=true;for(u32 k=0;k<11;k++){u8 a=e[k],b=shortname[k];if(a>='a'&&a<='z')a=(u8)(a-32);if(a!=b){same=false;break;}}
    if(same)return false;
   }
  }
  {u32 nx;if(!next_cluster(d,i,cl,&nx))break;cl=nx;}
 }
scanned:
 if(!have)return false;if(out_lba)*out_lba=candidate_lba;if(out_off)*out_off=candidate_off;return true;
}

/* LFN support is deliberately bounded to one existing directory sector. This
 * keeps the LFN sequence + short entry WAL-atomic without silently growing a
 * directory chain. The caller gets a hard failure when no contiguous run fits. */
static u8 lfn_checksum(const u8 n[11]){u8 sum=0;for(u32 k=0;k<11;k++)sum=(u8)(((sum&1)?0x80:0)+(sum>>1)+n[k]);return sum;}
static bool tx_find_slots(block_device_t*d,const fat32_info_t*i,u32 dir,const u8 shortname[11],u32 slots,u64*out_lba,u32*out_off){
 if(!slots||slots>16)return false;u8 sec[512];u32 cl=dir;bool have=false;u64 best_lba=0;u32 best_off=0;
 for(u32 chain=0;chain<262144;chain++){
  for(u32 s=0;s<i->sectors_per_cluster;s++){
   u64 l=cl_lba(i,cl)+s;if(!fat32_read_sector(d,l,sec))return false;u32 run=0,runoff=0;
   for(u32 off=0;off<512;off+=32){u8*e=sec+off;
    if(e[0]==0xe5||e[0]==0){if(!run)runoff=off;run++;if(run>=slots&&!have){have=true;best_lba=l;best_off=runoff;}continue;}
    run=0;if(e[11]==0x0f||(e[11]&0x08))continue;bool same=true;for(u32 k=0;k<11;k++){u8 a=e[k],b=shortname[k];if(a>='a'&&a<='z')a=(u8)(a-32);if(a!=b){same=false;break;}}if(same)return false;
   }
  }
  u32 nx;if(!next_cluster(d,i,cl,&nx))break;cl=nx;
 }
 if(!have)return false;if(out_lba)*out_lba=best_lba;if(out_off)*out_off=best_off;return true;
}
static bool tx_alias_exists(block_device_t*d,const fat32_info_t*i,u32 dir,const u8 sn[11]){
 u8 sec[512];u32 cl=dir;for(u32 hop=0;hop<262144;hop++){
  for(u32 s=0;s<i->sectors_per_cluster;s++){if(!fat32_read_sector(d,cl_lba(i,cl)+s,sec))return true;
   for(u32 off=0;off<512;off+=32){u8*e=sec+off;if(e[0]==0)return false;if(e[0]==0xe5||e[11]==0x0f||(e[11]&0x08))continue;bool same=true;for(u32 k=0;k<11;k++){u8 a=e[k],b=sn[k];if(a>='a'&&a<='z')a=(u8)(a-32);if(a!=b){same=false;break;}}if(same)return true;}
  }
  u32 v;if(!fat_entry(d,i,cl,&v))return true;if(v>=0x0ffffff8)return false;if(v<2||v>=0x0ffffff0||!cluster_valid(i,v))return true;cl=v;
 }
 return true;
}
/* 4.19: choose a fresh directory cluster when existing slots are exhausted.
 * The reservation is not published until the caller WAL-commits zeroing, FAT
 * mirrors and the directory entry together. */
static bool tx_find_slots_grow(block_device_t*d,const fat32_info_t*i,u32 dir,u32 slots,u64*out_lba,u32*out_off,u32*out_tail,u32*out_new){
 if(!slots||slots>16||!valid(i))return false;u32 cl=dir,tail=0;
 bool ended=false;
 for(u32 hop=0;hop<262144;hop++){if(!cluster_valid(i,cl))return false;tail=cl;u32 v;if(!fat_entry(d,i,cl,&v))return false;if(v>=0x0ffffff8){ended=true;break;}if(v<2||v>=0x0ffffff0||!cluster_valid(i,v))return false;cl=v;}
 if(!tail||!ended)return false;u32 fresh;if(!tx_find_free(d,i,0,0,2,&fresh)||fresh==tail)return false;
 *out_lba=cl_lba(i,fresh);*out_off=0;*out_tail=tail;*out_new=fresh;return true;
}
static bool tx_stage_dir_growth(block_device_t*d,const fat32_info_t*i,u32 tail,u32 fresh){
 for(u32 s=0;s<i->sectors_per_cluster;s++){int k=tx_sector(d,cl_lba(i,fresh)+s);if(k<0)return false;for(u32 q=0;q<512;q++)tx_image[k][q]=0;}
 return tx_fat_set(d,i,tail,fresh)&&tx_fat_set(d,i,fresh,0x0fffffff);
}
static bool lfn_name_valid(const char*n,u32*chars){u32 k=0;if(!n||!n[0])return false;for(;n[k];k++){u8 c=(u8)n[k];if(k>=120||c<32||c>126||c=='/'||c=='\\'||c==':'||c=='*'||c=='?'||c=='"'||c=='<'||c=='>'||c=='|' )return false;}if(n[k-1]==' '||n[k-1]=='.')return false;*chars=k;return true;}
static bool make_lfn_alias(const char*name,u32 suffix,u8 out[11]){
 for(u32 z=0;z<11;z++)out[z]=' ';u32 dot=0;for(u32 k=0;name[k];k++)if(name[k]=='.')dot=k;
 u32 p=0;for(u32 k=0;name[k]&&k<dot&&p<6;k++){char c=name[k];if(c==' '||c=='.')continue;if(c>='a'&&c<='z')c-=32;if(c>='A'&&c<='Z')out[p++]=(u8)c;else if(c>='0'&&c<='9')out[p++]=(u8)c;else out[p++]='_';}
 if(!p)out[p++]='F';out[p++]='~';out[p++]=(u8)('0'+suffix);
 if(dot){u32 x=0;for(u32 k=dot+1;name[k]&&x<3;k++){char c=name[k];if(c>='a'&&c<='z')c-=32;if((c>='A'&&c<='Z')||(c>='0'&&c<='9'))out[8+x++]=(u8)c;}}
 return true;
}
static void tx_lfn_entry(u8*e,const char*name,u32 chars,u32 ord,u32 total,u8 sum){
 static const u8 pos[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};for(u32 z=0;z<32;z++)e[z]=0xff;
 e[0]=(u8)ord;if(ord==total)e[0]|=0x40;e[11]=0x0f;e[12]=0;e[13]=sum;e[26]=0;e[27]=0;
 for(u32 j=0;j<13;j++){u32 ix=(ord-1)*13+j;u16 c=ix<chars?(u8)name[ix]:(ix==chars?0:0xffff);e[pos[j]]=(u8)c;e[pos[j]+1]=(u8)(c>>8);}
}
/* O51: when a new entry lands beyond a 0x00 end-of-directory marker
   (LFN slot runs can occupy a later sector of a multi-sector
   directory), every 0x00 slot before it must become 0xE5 (free) or
   directory scans stop at the marker and never reach the new entry.
   Staged in the caller's transaction; must be called after the
   caller's tx_count reset. */
static bool tx_flip_terminators(block_device_t*d,const fat32_info_t*i,u32 dir,u64 stop_lba,u32 stop_off){
 u8 sec[512];u32 cl=dir;
 for(u32 chain=0;chain<262144;chain++){
  for(u32 s=0;s<i->sectors_per_cluster;s++){
   u64 l=cl_lba(i,cl)+s;
   bool is_stop=(l==stop_lba);
   if(!fat32_read_sector(d,l,sec))return false;
   bool dirty=false;
   for(u32 off=0;off<512;off+=32){
    if(is_stop&&off>=stop_off)break;
    if(sec[off]==0){dirty=true;break;}
   }
   if(dirty){
    int k=tx_sector(d,l);if(k<0)return false;
    for(u32 off=0;off<512;off+=32){
     if(is_stop&&off>=stop_off)break;
     if(tx_image[k][off]==0)tx_image[k][off]=0xE5;
    }
   }
   if(is_stop)return true;
  }
  u32 nx;if(!next_cluster(d,i,cl,&nx))return true;
  cl=nx;
 }
 return true;
}
bool fat32_create_file(block_device_t*d,const fat32_info_t*i,const char*path,const void*src,u64 size){fat32_chain_cache_drop();
 if(!d||!i||!path||(!src&&size)||!d->write||!valid(i)||size>0xffffffffu||!fat32_wal||!fat32_wal->mounted)return false;
 if(i->reserved<12u+WAL_REGION_SECTORS||(i->fsinfo_sector>=12u&&i->fsinfo_sector<12u+WAL_REGION_SECTORS)||(i->backup_boot_sector>=12u&&i->backup_boot_sector<12u+WAL_REGION_SECTORS)||fat32_wal->dev!=d||fat32_wal->start_lba!=12||fat32_wal->region_sectors!=WAL_REGION_SECTORS)return false;
 u32 dir=0;char leaf[128];if(!resolve_parent(d,i,path,&dir,leaf))return false;
 u8 sn[11];for(u32 z=0;z<11;z++)sn[z]=' ';bool lfn=false;u32 chars=0,lfn_count=0;
 if(!tx_short_name(leaf,sn)){if(!lfn_name_valid(leaf,&chars))return false;lfn=true;lfn_count=(chars+1+12)/13;if(!lfn_count||lfn_count>10)return false;bool alias_found=false;for(u32 suffix=1;suffix<=9;suffix++){make_lfn_alias(leaf,suffix,sn);u64 test_lba;u32 test_off;if(tx_find_slots(d,i,dir,sn,lfn_count+1,&test_lba,&test_off)){alias_found=true;break;}}if(!alias_found)return false;}
 else { /* slot availability is resolved below; allow transactional growth */ }
 if(find_in_dir(d,i,dir,leaf,0,0,0))return false;
 u64 ent_lba=0;u32 ent_off=0,grow_tail=0,grow_cl=0;
 if(!tx_find_slots(d,i,dir,sn,lfn_count+1,&ent_lba,&ent_off)){
  if(lfn||tx_alias_exists(d,i,dir,sn)||!tx_find_slots_grow(d,i,dir,lfn_count+1,&ent_lba,&ent_off,&grow_tail,&grow_cl))return false;
 }
 u64 cb=(u64)i->sectors_per_cluster*512;u32 need=(u32)((size+cb-1)/cb);u32 cap=tx_cluster_limit(i);if(cap<2||cap>262144||need>cap||need>262144)return false;
 static u32 allocated[262144],chain[262144];u32 na=0;if(grow_cl)allocated[na++]=grow_cl;
 while(na<need+(grow_cl?1u:0u)){u32 c;if(!tx_find_free(d,i,allocated,na,na>(grow_cl?1u:0u)?allocated[na-1]+1:2,&c))return false;allocated[na++]=c;}
 for(u32 k=0;k<need;k++)chain[k]=allocated[k+(grow_cl?1u:0u)];tx_count=0;
 if(grow_cl&&!tx_stage_dir_growth(d,i,grow_tail,grow_cl))return false;
 for(u32 k=0;k<need;k++)if(!tx_write_file_data(d,i,chain[k],(u64)k*cb,(const u8*)src,size))return false;
 for(u32 k=0;k<need;k++)if(!tx_fat_set(d,i,chain[k],k+1<need?chain[k+1]:0x0fffffff))return false;
 if(!tx_flip_terminators(d,i,dir,ent_lba,ent_off))return false;
 int ek=tx_sector(d,ent_lba);if(ek<0)return false;u8*sector=tx_image[ek];
 if(lfn){u8 sum=lfn_checksum(sn);for(u32 ord=lfn_count;ord>=1;ord--){tx_lfn_entry(sector+ent_off+(lfn_count-ord)*32,leaf,chars,ord,lfn_count,sum);}}
 u8*e=sector+ent_off+lfn_count*32;for(u32 z=0;z<32;z++)e[z]=0;for(u32 z=0;z<11;z++)e[z]=sn[z];e[11]=0x20;
 u32 first=need?chain[0]:0;e[20]=(u8)(first>>16);e[21]=(u8)(first>>24);e[26]=(u8)first;e[27]=(u8)(first>>8);tx_put32(e+28,(u32)size);
 return wal_commit(fat32_wal,tx_lba,tx_image,tx_count);
}


/* Resolve an on-disk path and return the short entry's metadata. */
bool fat32_path_info(block_device_t*d,const fat32_info_t*i,const char*path,bool*is_dir,u32*size){
 if(!d||!i||!path||!valid(i))return false;
 if(path[0]=='/'&&path[1]==0){if(is_dir)*is_dir=true;if(size)*size=0;return true;}
 u32 dir=0,cl=0,sz=0;u8 attr=0;char leaf[128];
 if(!resolve_parent(d,i,path,&dir,leaf)||!find_in_dir(d,i,dir,leaf,&cl,&sz,&attr))return false;
 if(is_dir)*is_dir=(attr&0x10)!=0;if(size)*size=sz;return true;
}
/* Like fat32_path_info but also returns the raw FAT attribute byte. */
bool fat32_path_attr(block_device_t*d,const fat32_info_t*i,const char*path,u8*attr_out){
 if(!d||!i||!path||!valid(i))return false;
 if(path[0]=='/'&&path[1]==0){if(attr_out)*attr_out=0x10;return true;}
 u32 dir=0,cl=0,sz=0;u8 attr=0;char leaf[128];
 if(!resolve_parent(d,i,path,&dir,leaf)||!find_in_dir(d,i,dir,leaf,&cl,&sz,&attr))return false;
 if(attr_out)*attr_out=attr;return true;
}
static bool tx_wal_ready(block_device_t*d,const fat32_info_t*i){
 return d&&i&&d->write&&valid(i)&&fat32_wal&&fat32_wal->mounted&&
  i->reserved>=12u+WAL_REGION_SECTORS&&
  !(i->fsinfo_sector>=12u&&i->fsinfo_sector<12u+WAL_REGION_SECTORS)&&
  !(i->backup_boot_sector>=12u&&i->backup_boot_sector<12u+WAL_REGION_SECTORS)&&
  fat32_wal->dev==d&&fat32_wal->start_lba==12&&fat32_wal->region_sectors==WAL_REGION_SECTORS;
}
/* WAL-atomic attribute update: stages the one directory sector that holds
   the entry and rewrites only its attr byte (offset 11). Works for LFN
   files too - locate_entry matches the display name and lands on the
   short entry, which is where the attr lives. */
bool fat32_set_attr(block_device_t*d,const fat32_info_t*i,const char*path,u8 new_attr){
 if(!tx_wal_ready(d,i)||!path)return false;
 u32 dir=0;char leaf[128];
 if(!resolve_parent(d,i,path,&dir,leaf))return false;
 u64 ent_lba=0;u32 ent_off=0;
 if(!locate_entry(d,i,dir,leaf,&ent_lba,&ent_off,0,0))return false;
 tx_count=0;int ek=tx_sector(d,ent_lba);if(ek<0)return false;
 tx_image[ek][ent_off+11]=new_attr;
 return wal_commit(fat32_wal,tx_lba,tx_image,tx_count);
}
static bool tx_parent_and_leaf(block_device_t*d,const fat32_info_t*i,const char*path,u32*outdir,char leaf[128],u8 sn[11]){
 if(!resolve_parent(d,i,path,outdir,leaf)||!tx_short_name(leaf,sn))return false;
 /* Refuse dot components and paths that resolve to the volume root. */
 if((sn[0]=='.'&&sn[1]==' ')||(sn[0]=='.'&&sn[1]=='.'))return false;
 return true;
}

/* WAL-atomic same-directory rename for 8.3 short names. LFN sequences and
 * cross-directory moves are rejected rather than partially rewritten. */
bool fat32_rename(block_device_t*d,const fat32_info_t*i,const char*oldpath,const char*newpath){
 if(!tx_wal_ready(d,i)||!oldpath||!newpath)return false;
 u32 olddir=0,newdir=0;char oldleaf[128],newleaf[128];u8 oldsn[11],newsn[11];
 if(!tx_parent_and_leaf(d,i,oldpath,&olddir,oldleaf,oldsn)||
    !tx_parent_and_leaf(d,i,newpath,&newdir,newleaf,newsn)||olddir!=newdir)return false;
 bool same=true;for(u32 k=0;k<11;k++)if(oldsn[k]!=newsn[k]){same=false;break;}
 if(same)return true;
 u32 dummy=0,sz=0;u8 attr=0;
 if(!find_in_dir(d,i,olddir,oldleaf,&dummy,&sz,&attr)||(attr&0x08))return false;
 if(find_in_dir(d,i,newdir,newleaf,0,0,0))return false;
 u64 ent_lba=0;u32 ent_off=0;
 if(!locate_entry(d,i,olddir,oldleaf,&ent_lba,&ent_off,0,0))return false;
 u8 sec[512];if(!fat32_read_sector(d,ent_lba,sec))return false;
 /* Match the requested old 8.3 alias exactly; never rename via an LFN alias. */
 for(u32 k=0;k<11;k++){u8 a=sec[ent_off+k],b=oldsn[k];if(a>='a'&&a<='z')a=(u8)(a-32);if(a!=b)return false;}
 tx_count=0;int ek=tx_sector(d,ent_lba);if(ek<0)return false;
 for(u32 k=0;k<11;k++)tx_image[ek][ent_off+k]=newsn[k];
 return wal_commit(fat32_wal,tx_lba,tx_image,tx_count);
}
bool fat32_mkdir(block_device_t*d,const fat32_info_t*i,const char*path){
 if(!tx_wal_ready(d,i)||!path)return false;
 u32 parent=0;char leaf[128];u8 sn[11];if(!tx_parent_and_leaf(d,i,path,&parent,leaf,sn)||find_in_dir(d,i,parent,leaf,0,0,0))return false;
 u64 ent_lba=0;u32 ent_off=0,grow_tail=0,grow_cl=0;
 if(!tx_find_slot(d,i,parent,sn,&ent_lba,&ent_off)){if(!tx_find_slots_grow(d,i,parent,1,&ent_lba,&ent_off,&grow_tail,&grow_cl))return false;}
 u32 cl=0;if(!tx_find_free(d,i,grow_cl?&grow_cl:0,grow_cl?1:0,2,&cl))return false;
 /* Directory contents, optional parent-directory growth, FAT copies and parent
  * entry are staged in one WAL transaction; over-capacity fails before commit. */
 tx_count=0;u64 cb=(u64)i->sectors_per_cluster*512;
 if(grow_cl&&!tx_stage_dir_growth(d,i,grow_tail,grow_cl))return false;
 for(u32 s=0;s<i->sectors_per_cluster;s++){int k=tx_sector(d,cl_lba(i,cl)+s);if(k<0)return false;for(u32 q=0;q<512;q++)tx_image[k][q]=0;}
 int dk=tx_sector(d,cl_lba(i,cl));if(dk<0)return false;u8*dot=tx_image[dk];
 for(u32 z=0;z<11;z++){dot[z]=' ';dot[32+z]=' ';}
 dot[0]='.';dot[11]=0x10;dot[20]=(u8)(cl>>16);dot[21]=(u8)(cl>>24);dot[26]=(u8)cl;dot[27]=(u8)(cl>>8);
 dot[32]='.';dot[33]='.';dot[43]=0x10;dot[52]=(u8)(parent>>16);dot[53]=(u8)(parent>>24);dot[58]=(u8)parent;dot[59]=(u8)(parent>>8);
 (void)cb;
 if(!tx_fat_set(d,i,cl,0x0fffffff))return false;
 int ek=tx_sector(d,ent_lba);if(ek<0)return false;u8*e=tx_image[ek]+ent_off;for(u32 z=0;z<32;z++)e[z]=0;
 for(u32 z=0;z<11;z++)e[z]=sn[z];e[11]=0x10;e[20]=(u8)(cl>>16);e[21]=(u8)(cl>>24);e[26]=(u8)cl;e[27]=(u8)(cl>>8);tx_put32(e+28,0);
 return wal_commit(fat32_wal,tx_lba,tx_image,tx_count);
}
static bool tx_dir_empty(block_device_t*d,const fat32_info_t*i,u32 first){
 if(first<2)return false;u8 sec[512];u32 cl=first;
 for(u32 hop=0;hop<262144;hop++){
  for(u32 s=0;s<i->sectors_per_cluster;s++){if(!fat32_read_sector(d,cl_lba(i,cl)+s,sec))return false;
   for(u32 off=0;off<512;off+=32){u8*e=sec+off;if(e[0]==0)return true;if(e[0]==0xe5||e[11]==0x0f||(e[11]&0x08))continue;if(e[0]=='.'&&(e[1]==' '||e[1]=='.'))continue;return false;}
  }
  u32 nx;if(!next_cluster(d,i,cl,&nx))return true;cl=nx;
 }
 return false;
}
bool fat32_unlink(block_device_t*d,const fat32_info_t*i,const char*path){fat32_chain_cache_drop();
 if(!tx_wal_ready(d,i)||!path)return false;
 u32 parent=0;char leaf[128];if(!resolve_parent(d,i,path,&parent,leaf))return false;
 u32 first=0,size=0;u8 attr=0;if(!find_in_dir(d,i,parent,leaf,&first,&size,&attr))return false;
 if((attr&0x08)||((attr&0x10)&&!tx_dir_empty(d,i,first)))return false;
 u64 ent_lba=0;u32 ent_off=0;if(!locate_entry(d,i,parent,leaf,&ent_lba,&ent_off,&first,&size))return false;
 u32 cap=tx_cluster_limit(i);if(cap<2||cap>262144)return false;static u32 chain[262144];u32 nc=0;
 if(first>=2&&!tx_collect(d,i,first,chain,cap,&nc))return false;
 /* N9: delete the directory entry FIRST (its own transaction), then
  * free the chain in staging-sized batches. The old single-transaction
  * version staged every chain entry at once, so unlink failed outright
  * once the chain spanned more distinct FAT sectors than FAT_TX_MAX
  * (a file over ~512 KiB on a 1-sector-cluster volume could never be
  * deleted - a 15 MiB package payload survived pkg remove). Entry-first
  * ordering keeps the file's crash discipline: a crash mid-free leaks
  * the un-freed tail clusters instead of resurrecting a file whose
  * chain is half-freed (same leak-over-corruption rule as write_file).
  * A tx_fat_set failure rolls the staging back to the entry's snapshot
  * before committing, so a FAT entry's mirror copies never split
  * across two transactions (tx_link_batch discipline). */
 tx_count=0;
 {int ek=tx_sector(d,ent_lba);if(ek<0)return false;tx_image[ek][ent_off]=0xe5;}
 if(!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
 for(u32 base=0;base<nc;){
  tx_count=0;u32 k=base;
  while(k<nc){u32 snap=tx_count;if(!tx_fat_set(d,i,chain[k],0)){tx_count=snap;break;}k++;}
  if(tx_count&&!wal_commit(fat32_wal,tx_lba,tx_image,tx_count))return false;
  if(k==base)return false;   /* one entry (<= fats sectors) must always fit */
  base=k;
 }
 return true;
}

bool fat32_list_dir(block_device_t*d,const fat32_info_t*i,const char*path,u32 idx,fat32_dirent_t*out){
 if(!out||!valid(i)||!path)return false;
 u32 dircl;
 if(path[0]=='/'&&!path[1])dircl=i->root_cluster;
 else{
  u32 par=0;char leaf[128];u32 cl=0,sz=0;u8 at=0;
  if(!resolve_parent(d,i,path,&par,leaf))return false;
  if(!find_in_dir(d,i,par,leaf,&cl,&sz,&at)||!(at&0x10)||!cluster_valid(i,cl))return false;
  dircl=cl;
 }
 u8 sec[512];u32 cl=dircl,n=0;lfn_state_t lfn;lfn_reset(&lfn);
 for(u32 chain=0;chain<262144;chain++){
  for(u32 s2=0;s2<i->sectors_per_cluster;s2++){
   if(!fat32_read_sector(d,cl_lba(i,cl)+s2,sec))return false;
   for(u32 off=0;off<512;off+=32){u8*e=sec+off;if(e[0]==0x00)return false;if(e[0]==0xe5){lfn_reset(&lfn);continue;}u8 a=e[11];if(a==0x0f){lfn_add(&lfn,e);continue;}if(a&0x08){lfn_reset(&lfn);continue;}if(n++==idx){if(!lfn_finish(&lfn,e,out->name))short_name(e,out->name);out->size=le32(e+28);out->attr=a;return true;}lfn_reset(&lfn);}
  }
  u32 nx;if(!next_cluster(d,i,cl,&nx))return false;cl=nx;
 }
 return false;
}

/* ---- Alex OS installer support: format a fresh FAT32 volume ----
   Geometry mirrors what fat32_mount/valid() accept: 512-byte sectors,
   reserved=32 (WAL lives at sectors 12..21), 2 FATs, root cluster 2,
   FSInfo at 1, backup boot at 6. spc is chosen by the caller (1 for
   the 128 MiB ESP); spf is iterated to the standard fixed point. */
static u8 fmt_buf[65536] __attribute__((aligned(4096)));
static void fmt_zero(void*p,u32 n){u8*x=(u8*)p;for(u32 i=0;i<n;i++)x[i]=0;}
static void sput16(u8*p,u32 o,u16 v){p[o]=(u8)v;p[o+1]=(u8)(v>>8);}
static void sput32(u8*p,u32 o,u32 v){p[o]=(u8)v;p[o+1]=(u8)(v>>8);p[o+2]=(u8)(v>>16);p[o+3]=(u8)(v>>24);}
static bool fmt_write(block_device_t*d,u64 lba,const void*b,u32 secs){return d->write(d,lba,secs,b);}
bool fat32_format(block_device_t*d,const char*label,u32 spc,u32 volid){
 if(!d||!d->write||d->block_size!=512||!spc||spc>128||(spc&(spc-1)))return false;
 u64 total=d->block_count; if(total<65536||total>0xffffffffULL)return false;
 const u32 reserved=32, nfats=2;
 u32 spf=1;
 for(int it=0;it<16;it++){
  u64 data_secs=total-reserved-(u64)nfats*spf; if(data_secs<=0)return false;
  u64 clusters=data_secs/spc; if(clusters<65525||clusters>0x0ffffff0ULL)return false;
  u32 need=(u32)(((clusters+2)*4+511)/512);
  if(need==spf)break;
  spf=need;
 }
 u64 data_secs=total-reserved-(u64)nfats*spf; u64 clusters=data_secs/spc;
 if((u64)spf*128<clusters+2)return false;
 u8 b[512]; fmt_zero(b,sizeof b);
 b[0]=0xeb;b[1]=0x58;b[2]=0x90; const char*oem="ALEXOS  "; for(int i=0;i<8;i++)b[3+i]=(u8)oem[i];
 sput16(b,11,512); b[13]=(u8)spc; sput16(b,14,(u16)reserved); b[16]=(u8)nfats;
 b[21]=0xf8; sput16(b,24,63); sput16(b,26,255); sput32(b,32,(u32)total); sput32(b,36,spf);
 sput32(b,44,2); sput16(b,48,1); sput16(b,50,6); b[64]=0x80; b[66]=0x29; sput32(b,67,volid);
 for(int i=0;i<11;i++)b[71+i]=(u8)(label&&label[i]?label[i]:' ');
 const char*ft="FAT32   "; for(int i=0;i<8;i++)b[82+i]=(u8)ft[i];
 b[510]=0x55;b[511]=0xaa;
 if(!fmt_write(d,0,b,1))return false;
 if(!fmt_write(d,6,b,1))return false;
 u8 fi2[512]; fmt_zero(fi2,sizeof fi2);
 sput32(fi2,0,0x41615252); sput32(fi2,484,0x61417272); sput32(fi2,488,(u32)(clusters-1)); sput32(fi2,492,3); sput32(fi2,508,0xaa550000);
 if(!fmt_write(d,1,fi2,1))return false;
 if(!fmt_write(d,7,fi2,1))return false;
 /* FATs: entries 0,1 reserved, root cluster (2) end-of-chain; the
    rest zero. Written in 128-sector chunks from fmt_buf. */
 fmt_zero(fmt_buf,sizeof fmt_buf);
 sput32(fmt_buf,0,0x0ffffff8); sput32(fmt_buf,4,0xffffffff); sput32(fmt_buf,8,0x0fffffff);
 for(u32 f=0;f<nfats;f++){
  u64 base=(u64)reserved+(u64)f*spf;
  if(!fmt_write(d,base,fmt_buf,1))return false;
  u32 done=1;
  fmt_zero(fmt_buf,20);
  while(done<spf){u32 n=spf-done;if(n>128)n=128;if(!fmt_write(d,base+done,fmt_buf,n))return false;done+=n;}
 }
 /* root directory cluster: zeroed */
 fmt_zero(fmt_buf,sizeof fmt_buf);
 u64 data_lba=(u64)reserved+(u64)nfats*spf;
 for(u32 s=0;s<spc;s+=128){u32 n=spc-s;if(n>128)n=128;if(!fmt_write(d,data_lba+s,fmt_buf,n))return false;}
 return d->flush?d->flush(d->ctx):true;
}
