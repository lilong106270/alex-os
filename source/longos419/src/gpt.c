#include "gpt.h"
static u16 le16(const u8*p){return (u16)p[0]|((u16)p[1]<<8);}
static u32 le32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static u64 le64(const u8*p){return (u64)le32(p)|((u64)le32(p+4)<<32);}
static void copy(u8*d,const u8*s,u32 n){for(u32 i=0;i<n;i++)d[i]=s[i];}
static bool allzero(const u8*p,u32 n){for(u32 i=0;i<n;i++)if(p[i])return false;return true;}
static u32 crc32_update(u32 crc,const u8*p,u32 n){crc=~crc;for(u32 i=0;i<n;i++){crc^=p[i];for(u32 b=0;b<8;b++)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);}return ~crc;}
static u32 crc_region(block_device_t*d,u64 lba,u64 bytes){static u8 buf[4096] __attribute__((aligned(4096)));u32 crc=0;while(bytes){u32 n=bytes>sizeof(buf)?sizeof(buf):(u32)bytes;u32 sec=(n+511)/512;if(!d->read(lba,sec,buf))return 0xffffffffu;crc=crc32_update(crc,buf,n);lba+=sec;bytes-=n;}return crc;}
static bool header_ok(block_device_t*d,u8*h){if(!d||!h)return false;const char sig[8]={'E','F','I',' ','P','A','R','T'};for(u32 i=0;i<8;i++)if(h[i]!=(u8)sig[i])return false;u32 hs=le32(h+12);if(hs<92||hs>512)return false;u32 saved=le32(h+16);h[16]=h[17]=h[18]=h[19]=0;u32 got=crc32_update(0,h,hs);h[16]=(u8)saved;h[17]=(u8)(saved>>8);h[18]=(u8)(saved>>16);h[19]=(u8)(saved>>24);return got==saved;}
static block_device_t *parent_disk; static u64 partition_base;
static bool pread(u64 l,u32 n,void*b){return parent_disk&&parent_disk->read&&l<=parent_disk->block_count&&n<=parent_disk->block_count-l&&l+n<=parent_disk->block_count&&parent_disk->read(partition_base+l,n,b);}
static bool pwrite(u64 l,u32 n,const void*b){return parent_disk&&parent_disk->write&&l<=parent_disk->block_count&&n<=parent_disk->block_count-l&&l+n<=parent_disk->block_count&&parent_disk->write(partition_base+l,n,b);}
static bool pflush(void*ctx){(void)ctx;return parent_disk&&parent_disk->flush&&parent_disk->flush(parent_disk->ctx);}
bool gpt_find_first(block_device_t*d,gpt_partition_t*out){
 if(!d||!out||!d->read||d->block_size<512||d->block_count<34)return false;u8 h[512];if(!d->read(1,1,h)||!header_ok(d,h))return false;
 u64 my=le64(h+24),backup=le64(h+32),first_usable=le64(h+40),last_usable=le64(h+48),ent_lba=le64(h+72);u32 ent_n=le32(h+80),ent_sz=le32(h+84),ent_crc=le32(h+88);
 if(my!=1||backup>=d->block_count||first_usable>last_usable||last_usable>=d->block_count||ent_n==0||ent_sz<128||ent_sz>512)return false;
 u64 ent_bytes=(u64)ent_n*ent_sz,ent_secs=(ent_bytes+511)/512;if(ent_lba+ent_secs>d->block_count)return false;if(crc_region(d,ent_lba,ent_bytes)!=ent_crc)return false;
 static u8 sec[4096] __attribute__((aligned(4096)));u64 idx=0;u32 per=sizeof(sec)/512;
 while(idx<ent_n){u64 lba=ent_lba+(idx*ent_sz)/512;u32 n=per;if(lba+n>d->block_count)n=(u32)(d->block_count-lba);if(!d->read(lba,n,sec))return false;u64 off=(idx*ent_sz)%512;u8*e=sec+off;u64 batch=(u64)n*512-off;u32 cnt=(u32)(batch/ent_sz);if(cnt==0)cnt=1;if(cnt>ent_n-idx)cnt=ent_n-idx;
  for(u32 j=0;j<cnt;j++){e=sec+off+(u64)j*ent_sz;if(!allzero(e,16)){u64 first=le64(e+32),last=le64(e+40);if(first>=first_usable&&last>=first&&last<=last_usable&&last<d->block_count){copy(out->type_guid,e,16);copy(out->unique_guid,e+16,16);out->first_lba=first;out->last_lba=last;out->sectors=last-first+1;u32 k=0;for(u32 q=0;q<36&&k<39;q++){u16 c=le16(e+56+q*2);if(!c)break;out->name[k++]=(c<128&&c>=32)?(char)c:'?';}out->name[k]=0;return true;}}}
  idx+=cnt;
 }
 return false;
}
bool gpt_make_partition_device(block_device_t*disk,const gpt_partition_t*p,block_device_t*out){if(!disk||!p||!out||p->sectors==0)return false;out->id=0;out->block_size=disk->block_size;out->block_count=p->sectors;parent_disk=disk;partition_base=p->first_lba;out->read=pread;out->write=pwrite;out->ctx=0;out->flush=disk->flush?pflush:0;return true;}
