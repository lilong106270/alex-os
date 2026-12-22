#include "gpt.h"
static u16 le16(const u8*p){return (u16)p[0]|((u16)p[1]<<8);}
static u32 le32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static u64 le64(const u8*p){return (u64)le32(p)|((u64)le32(p+4)<<32);}
static void copy(u8*d,const u8*s,u32 n){for(u32 i=0;i<n;i++)d[i]=s[i];}
static bool allzero(const u8*p,u32 n){for(u32 i=0;i<n;i++)if(p[i])return false;return true;}
static u32 crc32_update(u32 crc,const u8*p,u32 n){crc=~crc;for(u32 i=0;i<n;i++){crc^=p[i];for(u32 b=0;b<8;b++)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);}return ~crc;}
static u32 crc_region(block_device_t*d,u64 lba,u64 bytes){static u8 buf[4096] __attribute__((aligned(4096)));u32 crc=0;while(bytes){u32 n=bytes>sizeof(buf)?sizeof(buf):(u32)bytes;u32 sec=(n+511)/512;if(!d->read(d,lba,sec,buf))return 0xffffffffu;crc=crc32_update(crc,buf,n);lba+=sec;bytes-=n;}return crc;}
static bool header_ok(block_device_t*d,u8*h){if(!d||!h)return false;const char sig[8]={'E','F','I',' ','P','A','R','T'};for(u32 i=0;i<8;i++)if(h[i]!=(u8)sig[i])return false;u32 hs=le32(h+12);if(hs<92||hs>512)return false;u32 saved=le32(h+16);h[16]=h[17]=h[18]=h[19]=0;u32 got=crc32_update(0,h,hs);h[16]=(u8)saved;h[17]=(u8)(saved>>8);h[18]=(u8)(saved>>16);h[19]=(u8)(saved>>24);return got==saved;}
/* Each partition device carries its own context. The old design kept
   parent/base in file statics, so building a partition device for a
   second disk (the installer does exactly that) silently redirected
   the mounted system volume's I/O to the other disk. */
typedef struct { block_device_t *parent; u64 base; } part_ctx_t;
static part_ctx_t ctx_pool[32]; static u32 ctx_n;
static bool pread(block_device_t*self,u64 l,u32 n,void*b){part_ctx_t*c=self?self->ctx:0;if(!c||!c->parent||!c->parent->read)return false;return l<=self->block_count&&n<=self->block_count-l&&c->parent->read(c->parent,c->base+l,n,b);}
static bool pwrite(block_device_t*self,u64 l,u32 n,const void*b){part_ctx_t*c=self?self->ctx:0;if(!c||!c->parent||!c->parent->write)return false;return l<=self->block_count&&n<=self->block_count-l&&c->parent->write(c->parent,c->base+l,n,b);}
static bool pflush(void*ctx){part_ctx_t*c=ctx;return c&&c->parent&&c->parent->flush&&c->parent->flush(c->parent->ctx);}
bool gpt_find_nth(block_device_t*d,u32 want,gpt_partition_t*out){
 if(!d||!out||!d->read||d->block_size!=512||d->block_count<34)return false; /* s125 */u8 h[512];if(!d->read(d,1,1,h)||!header_ok(d,h))return false;
 u64 my=le64(h+24),backup=le64(h+32),first_usable=le64(h+40),last_usable=le64(h+48),ent_lba=le64(h+72);u32 ent_n=le32(h+80),ent_sz=le32(h+84),ent_crc=le32(h+88);
 if(my!=1||backup>=d->block_count||first_usable>last_usable||last_usable>=d->block_count||ent_n==0||ent_sz<128||ent_sz>512)return false;
 u64 ent_bytes=(u64)ent_n*ent_sz,ent_secs=(ent_bytes+511)/512;if(ent_lba+ent_secs>d->block_count)return false;if(crc_region(d,ent_lba,ent_bytes)!=ent_crc)return false;
 static u8 sec[4096] __attribute__((aligned(4096)));u64 idx=0;u32 per=sizeof(sec)/512;
 while(idx<ent_n){u64 lba=ent_lba+(idx*ent_sz)/512;u32 n=per;if(lba+n>d->block_count)n=(u32)(d->block_count-lba);if(!d->read(d,lba,n,sec))return false;u64 off=(idx*ent_sz)%512;u8*e=sec+off;u64 batch=(u64)n*512-off;u32 cnt=(u32)(batch/ent_sz);if(cnt==0)cnt=1;if(cnt>ent_n-idx)cnt=ent_n-idx;
  for(u32 j=0;j<cnt;j++){e=sec+off+(u64)j*ent_sz;if(!allzero(e,16)){u64 first=le64(e+32),last=le64(e+40);if(first>=first_usable&&last>=first&&last<=last_usable&&last<d->block_count){if(want--==0){copy(out->type_guid,e,16);copy(out->unique_guid,e+16,16);out->first_lba=first;out->last_lba=last;out->sectors=last-first+1;u32 k=0;for(u32 q=0;q<36&&k<39;q++){u16 c=le16(e+56+q*2);if(!c)break;out->name[k++]=(c<128&&c>=32)?(char)c:'?';}out->name[k]=0;return true;}}}}
  idx+=cnt;
 }
 return false;
}
bool gpt_find_first(block_device_t*d,gpt_partition_t*out){return gpt_find_nth(d,0,out);}
bool gpt_make_partition_device(block_device_t*disk,const gpt_partition_t*p,block_device_t*out){if(!disk||!p||!out||p->sectors==0)return false;/* dedupe: the same (parent, base) partition always maps to the same context. Probing and re-opening (the installer's verify pass re-opens the ESP it created minutes earlier) must not burn a fresh slot per call - the old leak-forever pool crossed 16 mid-install and the verify reopen failed (o102 4/5 at P9 close). */for(u32 i=0;i<ctx_n;i++)if(ctx_pool[i].parent==disk&&ctx_pool[i].base==p->first_lba){part_ctx_t*c=&ctx_pool[i];out->id=0;out->block_size=disk->block_size;out->block_count=p->sectors;out->read=pread;out->write=pwrite;out->ctx=c;out->flush=disk->flush?pflush:0;return true;}if(ctx_n>=32)return false;part_ctx_t*c=&ctx_pool[ctx_n++];c->parent=disk;c->base=p->first_lba;out->id=0;out->block_size=disk->block_size;out->block_count=p->sectors;out->read=pread;out->write=pwrite;out->ctx=c;out->flush=disk->flush?pflush:0;return true;}

/* ---- GPT writer (installer): protective MBR + primary/backup
   headers and entry arrays, CRCs computed with the same crc32 the
   reader validates. parts[i] needs type_guid, unique_guid, first_lba,
   last_lba and a short ASCII name. ---- */
static void set16(u8*p,u32 o,u16 v){p[o]=(u8)v;p[o+1]=(u8)(v>>8);}
static void set32(u8*p,u32 o,u32 v){p[o]=(u8)v;p[o+1]=(u8)(v>>8);p[o+2]=(u8)(v>>16);p[o+3]=(u8)(v>>24);}
static void set64(u8*p,u32 o,u64 v){set32(p,o,(u32)v);set32(p,o+4,(u32)(v>>32));}
static u8 gpt_entries[128*128];
static void gpt_header(block_device_t*d,u8*h,u64 current,u64 backup,u64 entries_lba,const u8*disk_guid,u32 entries_crc){
 for(u32 i=0;i<512;i++)h[i]=0;
 const char sig[8]={'E','F','I',' ','P','A','R','T'};for(u32 i=0;i<8;i++)h[i]=(u8)sig[i];
 set32(h,8,0x00010000);set32(h,12,92);
 set64(h,24,current);set64(h,32,backup);set64(h,40,34);set64(h,48,d->block_count-34);
 copy(h+56,disk_guid,16);set64(h,72,entries_lba);set32(h,80,128);set32(h,84,128);set32(h,88,entries_crc);
 set32(h,16,crc32_update(0,h,92));
}
bool gpt_write_layout(block_device_t*d,const gpt_partition_t*parts,u32 count,const u8*disk_guid){
 if(!d||!d->write||d->block_size!=512||d->block_count<68||!parts||!count||count>128)return false;
 u64 total=d->block_count;
 for(u32 i=0;i<sizeof(gpt_entries);i++)gpt_entries[i]=0;
 for(u32 i=0;i<count;i++){
  const gpt_partition_t*p=&parts[i];u8*e=gpt_entries+i*128;
  if(p->first_lba<34||p->last_lba>=total-33||p->last_lba<p->first_lba)return false;
  copy(e,p->type_guid,16);copy(e+16,p->unique_guid,16);
  set64(e,32,p->first_lba);set64(e,40,p->last_lba);
  u32 k=0;while(p->name[k]&&k<36){set16(e,56+k*2,(u16)(u8)p->name[k]);k++;}
 }
 u32 ecrc=crc32_update(0,gpt_entries,sizeof(gpt_entries));
 static u8 sec[512];
 for(u32 i=0;i<512;i++)sec[i]=0;
 for(u32 l=0;l<34;l++)if(!d->write(d,l,1,sec))return false;
 for(u64 l=total-33;l<total;l++)if(!d->write(d,l,1,sec))return false;
 /* protective MBR */
 sec[446+4]=0xee;set32(sec,446+8,1);set32(sec,446+12,total-1>0xffffffffULL?0xffffffffu:(u32)(total-1));sec[510]=0x55;sec[511]=0xaa;
 if(!d->write(d,0,1,sec))return false;
 u8 h[512];
 gpt_header(d,h,1,total-1,2,disk_guid,ecrc);
 if(!d->write(d,1,1,h))return false;
 for(u32 s=0;s<32;s++)if(!d->write(d,2+s,1,gpt_entries+s*512))return false;
 gpt_header(d,h,total-1,1,total-33,disk_guid,ecrc);
 if(!d->write(d,total-1,1,h))return false;
 for(u32 s=0;s<32;s++)if(!d->write(d,total-33+s,1,gpt_entries+s*512))return false;
 return d->flush?d->flush(d->ctx):true;
}
