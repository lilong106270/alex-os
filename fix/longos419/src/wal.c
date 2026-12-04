#include "wal.h"
#define WAL_MAGIC 0x314c4157u /* WAL1 */
#define WAL_TX_MAGIC 0x31585457u /* WTX1 */
#define WAL_VERSION 1u
#define WAL_STATE_COMMITTED 0xc04d17edu
static void zmem(void*p,u32 n){u8*b=p;for(u32 i=0;i<n;i++)b[i]=0;}
static u32 get32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static u64 get64(const u8*p){return (u64)get32(p)|((u64)get32(p+4)<<32);}
static void put32(u8*p,u32 v){p[0]=(u8)v;p[1]=(u8)(v>>8);p[2]=(u8)(v>>16);p[3]=(u8)(v>>24);}
static void put64(u8*p,u64 v){put32(p,(u32)v);put32(p+4,(u32)(v>>32));}
static u32 crc32(const void*data,u32 n){const u8*p=data;u32 c=0xffffffffu;for(u32 i=0;i<n;i++){c^=p[i];for(u32 j=0;j<8;j++)c=(c>>1)^((0u-(c&1u))&0xedb88320u);}return ~c;}
static bool rd(wal_t*w,u64 l,void*b){return w&&w->dev&&w->dev->read&&l<w->dev->block_count&&w->dev->read(w->dev,l,1,b);}
static bool wr(wal_t*w,u64 l,const void*b){return w&&w->dev&&w->dev->write&&l<w->dev->block_count&&w->dev->write(w->dev,l,1,b);}
static bool syncdev(wal_t*w){return w&&w->dev&&w->dev->flush&&w->dev->flush(w->dev->ctx);}
static bool in_region(wal_t*w,u64 l){return l>=w->start_lba&&l-w->start_lba<w->region_sectors;}
static void make_empty(u8*b){zmem(b,512);}
static bool region_args(block_device_t*d,u64 start,u32 sectors){return d&&d->block_size==512&&d->read&&d->write&&d->flush&&sectors==WAL_REGION_SECTORS&&start<d->block_count&&sectors<=d->block_count-start;}
static void make_super(u8*b,u64 start,u32 sectors){make_empty(b);put32(b,WAL_MAGIC);put32(b+4,WAL_VERSION);put64(b+8,start);put32(b+16,sectors);put32(b+508,crc32(b,508));}
static bool valid_super(const u8*b,u64 start,u32 sectors){return get32(b)==WAL_MAGIC&&get32(b+4)==WAL_VERSION&&get64(b+8)==start&&get32(b+16)==sectors&&get32(b+508)==crc32(b,508);}
static bool read_header(wal_t*w,u8*h){return rd(w,w->start_lba+1,h);}
static bool clear_header(wal_t*w){u8 h[512];make_empty(h);return wr(w,w->start_lba+1,h)&&syncdev(w);}
static bool valid_header(wal_t*w,const u8*h){u32 n=get32(h+8);if(get32(h)!=WAL_TX_MAGIC||get32(h+4)!=WAL_VERSION||get32(h+12)!=WAL_STATE_COMMITTED||n==0||n>WAL_MAX_SECTORS||get32(h+508)!=crc32(h,508))return false;for(u32 i=0;i<n;i++){u64 t=get64(h+24+i*8);if(t>=w->dev->block_count||in_region(w,t))return false;}return true;}
static bool replay(wal_t*w,const u8*h){u32 n=get32(h+8);u8 image[512];/* Validate every redo image before touching any target sector. */for(u32 i=0;i<n;i++){if(!rd(w,w->start_lba+2+i,image)||get32(h+88+i*4)!=crc32(image,512))return false;}for(u32 i=0;i<n;i++){if(!rd(w,w->start_lba+2+i,image)||!wr(w,get64(h+24+i*8),image))return false;}if(!syncdev(w))return false;return clear_header(w);}
bool wal_format(wal_t*w,block_device_t*d,u64 start,u32 sectors){if(!w||!region_args(d,start,sectors))return false;w->dev=d;w->start_lba=start;w->region_sectors=sectors;w->sequence=0;w->mounted=false;u8 b[512];make_super(b,start,sectors);if(!d->write(d,start,1,b)||!d->flush(d->ctx))return false;make_empty(b);if(!d->write(d,start+1,1,b)||!d->flush(d->ctx))return false;for(u32 i=2;i<sectors;i++){make_empty(b);if(!d->write(d,start+i,1,b))return false;}if(!d->flush(d->ctx))return false;w->mounted=true;return true;}
bool wal_mount(wal_t*w,block_device_t*d,u64 start,u32 sectors){if(!w||!region_args(d,start,sectors))return false;w->dev=d;w->start_lba=start;w->region_sectors=sectors;w->sequence=0;w->mounted=false;u8 b[512];if(!rd(w,start,b)||!valid_super(b,start,sectors))return false;w->mounted=true;return wal_recover(w);}
bool wal_recover(wal_t*w){if(!w||!w->mounted)return false;u8 h[512];if(!read_header(w,h))return false;if(get32(h)==0)return true;if(!valid_header(w,h))return false;w->sequence=get64(h+16);return replay(w,h);}
bool wal_commit(wal_t*w,const u64*targets,const void*images,u32 count){if(!w||!w->mounted||!targets||!images||count==0||count>WAL_MAX_SECTORS)return false;for(u32 i=0;i<count;i++){if(targets[i]>=w->dev->block_count||in_region(w,targets[i]))return false;for(u32 j=0;j<i;j++)if(targets[j]==targets[i])return false;}
 /* A stale committed header must never be mistaken for this transaction. */if(!clear_header(w))return false;const u8*src=images;for(u32 i=0;i<count;i++)if(!wr(w,w->start_lba+2+i,src+i*512))return false;if(!syncdev(w))return false;
 u8 h[512];make_empty(h);put32(h,WAL_TX_MAGIC);put32(h+4,WAL_VERSION);put32(h+8,count);put32(h+12,WAL_STATE_COMMITTED);put64(h+16,++w->sequence);for(u32 i=0;i<count;i++){put64(h+24+i*8,targets[i]);put32(h+88+i*4,crc32(src+i*512,512));}put32(h+508,crc32(h,508));if(!wr(w,w->start_lba+1,h)||!syncdev(w))return false;return replay(w,h);}
