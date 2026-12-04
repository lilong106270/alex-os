#include "types.h"
#include "block.h"
#include "gpt.h"
#include "fat32.h"
#include "exfat.h"
#include "ext2.h"
#include "wal.h"
#include "fs.h"
#include "selfimg.h"
#include "slotlayout.h"
#include "slotboot_elf.h"
#include "serial.h"
#include "cabnd.h"
#include "ed25519.h"
#include "sha512.h"
#include "ttf.h"    /* TTF_CJK_PATH / TTF_CJK_CAP, shared with font_seed */

/* Alex OS installer: turns a blank (or sacrificial) block device into a
   bootable Alex OS disk - GPT with a 128 MiB ESP (the self-image
   captured at boot) plus a data partition (exFAT + /ALEXWAL journal,
   since O53) that the boot mount logic picks as the system volume.
   The mounted system disk is always refused as a target. */

#define ESP_START   2048u
#define ESP_SECTORS 262144u                 /* 128 MiB */
#define DATA_MIN    196608u                 /* 96 MiB */
#define TAIL_GAP    2048u

static const u8 ESP_GUID[16]  = {0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b};
static const u8 DATA_GUID[16] = {0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7};

static void put32(u8*p,u32 o,u32 v){p[o]=(u8)v;p[o+1]=(u8)(v>>8);p[o+2]=(u8)(v>>16);p[o+3]=(u8)(v>>24);}
static void put16(u8*p,u32 o,u16 v){p[o]=(u8)v;p[o+1]=(u8)(v>>8);}
static void cpy(u8*d,const u8*s,u32 n){for(u32 i=0;i<n;i++)d[i]=s[i];}
static void zero(u8*p,u32 n){for(u32 i=0;i<n;i++)p[i]=0;}

static block_device_t* find_disk(u32 id){
 for(u32 i=0;i<block_count();i++){ block_device_t*d=(block_device_t*)block_get(i); if(d&&d->id==id)return d; }
 return 0;
}

u32 install_disk_count(void){ return block_count(); }
bool install_disk_info(u32 idx, u32*id, u64*sectors, bool*is_system){
 block_device_t*d=(block_device_t*)block_get(idx);
 if(!d)return false;
 if(id)*id=d->id; if(sectors)*sectors=d->block_count;
 if(is_system)*is_system=(d->id==fs_mounted_disk_id());
 return true;
}
u64 install_selfimg_size(void){ return g_selfimg_size; }

static u8 verify_buf[SELFIMG_CAP];   /* sized to the capture cap, NOT the current EFI: a fixed 320000 here silently broke install the day the EFI outgrew it (O6). Also reused by font_seed() for the font read-back below. */

/* ---- P10: /CA.BND seeding -----------------------------------------
   install_run() calls cabnd_seed() on the freshly formatted data
   volume between the seed-file verification and the ESP reopen
   verification. The bundle is located ONLY as an offset into
   g_selfimg (producer layout: bundle || BE64(bundle_len) appended
   after the PE image; detached Ed25519 signature of the bundle in
   the dedicated slot, src/cabnd_res.c) - never read back from a
   volume file: the boot ESP is not the running system's volume on
   dual-disk machines, and post-boot this kernel has no driver for
   the boot device at all (o166). Gating, in order:
     1. span sanity - trailer inside the capture, bundle no larger
        than the runtime store cap (tls.c STORE_CAP), first framed
        entry length inside the bundle;
     2. detached signature verifies under cabnd_pubkey (the LongOS
        release key, tools/release_key.pem host-side; produced by
        tools/cabnd.py). A bundle whose signature fails aborts the
        whole install - shipping a system whose trust store cannot
        be authenticated is worse than not shipping;
     3. after ext2_create_file, the file is read back, compared byte
        for byte against the bundle, and its SHA-512 is logged - the
        load_store anchor (install-time bytes == runtime bytes).
   A self image WITHOUT an appended bundle (any pre-P10 image)
   installs exactly as before and logs "no embedded bundle": /CA.BND
   simply stays absent and TLS fails closed at runtime, as o166
   documented. */
#define CABND_STREAM_CAP (512u * 1024u)   /* == tls.c STORE_CAP */
/* CABND_SIG_OFF (file offset of the slot) comes from cabnd.h */
#define CABND_BUNDLE_CAP 200000u
static const u8 cabnd_pubkey[32] = {
 0x79,0x83,0xa8,0x18,0x51,0xd6,0x59,0x19,0xda,0x37,0x2b,0x99,0x26,0x7c,0xf4,0x45,
 0x4f,0x1d,0xd6,0xb0,0xee,0xfd,0x13,0x22,0x1f,0x63,0x1f,0x91,0xf9,0xfe,0x73,0x0e };
static u8 cabnd_bundle[CABND_BUNDLE_CAP];
static u8 cabnd_rb[CABND_BUNDLE_CAP];
/* ---- seed directory (P10 CA + o177 font) -------------------------
   Producer layout (tools/cabnd.py): [PE][CA bundle][font bytes]
   [24-byte directory: "ALEXSEED" + BE64(ca_len) + BE64(font_len)].
   Pre-o177 images carry the old trailer instead: the last 8 bytes
   are BE64(ca_len) and the bundle sits directly before them.
   seed_parse() fills *d; returns 1 on a parseable trailer (either
   format), 0 when the image carries no bundle at all. A new-format
   directory whose lengths run past the image is corruption: -1 with
   *err naming it (fatal, same as a bad CA signature - a lying
   directory must abort the install). */
typedef struct { const u8* ca; u64 ca_len; const u8* font; u64 font_len; bool is_new; } seed_dir_t;
static int seed_parse(seed_dir_t* d, const char** err){
 d->ca=0; d->ca_len=0; d->font=0; d->font_len=0; d->is_new=false;
 if(g_selfimg_size<8 || g_selfimg_size>SELFIMG_CAP) return 0;
 if(g_selfimg_size>=24){
  const u8* dir=g_selfimg+g_selfimg_size-24;
  if(dir[0]=='A'&&dir[1]=='L'&&dir[2]=='E'&&dir[3]=='X'&&dir[4]=='S'&&dir[5]=='E'&&dir[6]=='E'&&dir[7]=='D'){
   u64 cl=0, fl=0; for(int i=0;i<8;i++) cl=(cl<<8)|dir[8+i];
   for(int i=0;i<8;i++) fl=(fl<<8)|dir[16+i];
   if(cl>g_selfimg_size||fl>g_selfimg_size||cl+fl+24>g_selfimg_size){ *err="seed: trailer lengths exceed image"; return -1; }
   d->is_new=true; d->ca_len=cl; d->font_len=fl;
   d->font=g_selfimg+g_selfimg_size-24-fl;
   d->ca=g_selfimg+g_selfimg_size-24-fl-cl;
   return 1;
  }
 }
 { const u8*hdr=g_selfimg+g_selfimg_size-8;
   u64 n=0; for(int i=0;i<8;i++) n=(n<<8)|hdr[i];
   if(n && n+8<=g_selfimg_size){ d->ca_len=n; d->ca=g_selfimg+g_selfimg_size-8-n; return 1; }
 }
 return 0;
}
static const char* cabnd_seed(block_device_t*part){
 seed_dir_t sd; const char* perr=0;
 int pr=seed_parse(&sd,&perr);
 if(pr<0) return perr;
 if(pr==0 || !sd.ca || !sd.ca_len){ serial_text("[INSTALL] cabnd: no embedded bundle\r\n"); return 0; }
 u64 bl=sd.ca_len; const u8*b=sd.ca;
 if(bl>CABND_STREAM_CAP||bl>sizeof(cabnd_bundle))
  return "cabnd: bundle oversized";
 { u32 el=((u32)b[0]<<16)|((u32)b[1]<<8)|b[2];
   if(el+3>bl) return "cabnd: bundle malformed"; }
 if(!ed25519_verify(cabnd_pubkey, g_selfimg + CABND_SIG_OFF, b, bl))
  return "cabnd: bundle signature invalid";
 serial_text("[INSTALL] cabnd sig ok len="); serial_hex32((u32)bl); serial_text("\r\n");
 for(u64 i=0;i<bl;i++) cabnd_bundle[i]=b[i];
 ext2_info_t ei;
 if(!ext2_mount(part,&ei))return "cabnd: data mount failed";
 if(!ext2_create_file(part,&ei,"/CA.BND",cabnd_bundle,bl))return "cabnd: seed write failed";
 u64 got=0;
 if(!ext2_read_file(part,&ei,"/CA.BND",cabnd_rb,sizeof(cabnd_rb),&got)||got!=bl)
  return "cabnd: verify size mismatch";
 for(u64 i=0;i<bl;i++) if(cabnd_rb[i]!=cabnd_bundle[i]) return "cabnd: verify content mismatch";
 { sha512_ctx h; u8 dig[64]; sha512_init(&h); sha512_update(&h,cabnd_rb,(size_t)bl); sha512_final(&h,dig);
   { char line[208]; int o=0; const char*pfx="[INSTALL] seeded /CA.BND sha512=";
     while(pfx[o]){line[o]=pfx[o];o++;}
     for(int i=0;i<64;i++){ line[o++]="0123456789abcdef"[dig[i]>>4]; line[o++]="0123456789abcdef"[dig[i]&15]; }
     line[o++]='\r'; line[o++]='\n'; line[o]=0;
     serial_text(line); } }
 return 0;
}

/* ---- o177: /FONT/NotoSansCJKsc-subset.ttf seeding --------------
   Same producer image, same release key, second signature slot
   (font_sig_slot, 0x5A marker, FONT_SIG_OFF in cabnd.h). The font
   is NOT a trust anchor: a bad signature, an oversize file, or any
   mkdir/write/verify failure only skips the font (loudly) and the
   install continues - the runtime falls back to the bitmap CJK face.
   Only a corrupt seed directory aborts, and that is caught by
   cabnd_seed() first (it runs before this function). */
static void font_seed(block_device_t*part){
 seed_dir_t sd; const char* perr=0;
 int pr=seed_parse(&sd,&perr);
 if(pr<0){ serial_text("[INSTALL] font: seed directory corrupt (cabnd_seed already aborted)\r\n"); return; }
 if(pr==0 || !sd.is_new || !sd.font || !sd.font_len){ serial_text("[INSTALL] font: no embedded font\r\n"); return; }
 u64 fl=sd.font_len; const u8*f=sd.font;
 if(fl>TTF_CJK_CAP){ serial_text("[INSTALL] font: embedded font oversize, skipping\r\n"); return; }
 if(!ed25519_verify(cabnd_pubkey, g_selfimg + FONT_SIG_OFF, f, fl)){
  serial_text("[INSTALL] font: signature INVALID, skipping font seed\r\n"); return; }
 serial_text("[INSTALL] font sig ok len="); serial_hex32((u32)fl); serial_text("\r\n");
 ext2_info_t ei;
 if(!ext2_mount(part,&ei)){ serial_text("[INSTALL] font: data mount failed, skipping\r\n"); return; }
 if(!ext2_mkdir(part,&ei,"/FONT")){ serial_text("[INSTALL] font: mkdir /FONT failed, skipping\r\n"); return; }
 if(!ext2_create_file(part,&ei,TTF_CJK_PATH,f,fl)){ serial_text("[INSTALL] font: seed write failed, skipping\r\n"); return; }
 u64 got=0;
 if(!ext2_read_file(part,&ei,TTF_CJK_PATH,verify_buf,sizeof(verify_buf),&got)||got!=fl){
  serial_text("[INSTALL] font: verify size mismatch, skipping\r\n"); return; }
 for(u64 i=0;i<fl;i++) if(verify_buf[i]!=f[i]){ serial_text("[INSTALL] font: verify content mismatch, skipping\r\n"); return; }
 { sha512_ctx h; u8 dig[64]; sha512_init(&h); sha512_update(&h,verify_buf,(size_t)fl); sha512_final(&h,dig);
   { char line[208]; int o=0; const char*pfx="[INSTALL] seeded /FONT/NotoSansCJKsc-subset.ttf sha512=";
     while(pfx[o]){line[o]=pfx[o];o++;}
     for(int i=0;i<64;i++){ line[o++]="0123456789abcdef"[dig[i]>>4]; line[o++]="0123456789abcdef"[dig[i]&15]; }
     line[o++]='\r'; line[o++]='\n'; line[o]=0;
     serial_text(line); } }
}

static void make_guid(u8 out[16], u32 tag){
 /* Cosmetic uniqueness only (mount selection is by position + WAL,
    never by GUID): fixed Alex OS prefix + tag + image checksum. */
 static const u8 base[16]={0x10,0x00,0x00,0x41,0x00,0x00,0x00,0x40,0x80,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
 cpy(out,base,16);
 u32 crc=0; for(u64 i=0;i<g_selfimg_size;i+=97){crc=crc*33u+(u8)g_selfimg[i];}
 put32(out,10,tag); put32(out,12,crc^tag);
}

/* Write the ESP directory tree into a freshly formatted (spc=1) ESP
   volume, following tools/make_uefi_disk.py exactly. o99: dual-slot
   layout (see slotlayout.h) - BOOTX64.EFI is the slotboot chooser,
   the kernel image goes to BOTH slots, STATE starts cur=A.
   The FAT patch window must cover every chain up to CL_STATE; size
   it from the layout constants and fail loudly past it (the O9
   lesson: a window sized to the then-current image silently
   truncated the chain tail the day the EFI outgrew it). */
#define ESP_FAT_SECS (((CL_STATE + 1) * 4 + 511) / 512)
static u8 esp_fat[ESP_FAT_SECS * 512];
static u8 esp_sec[512];
static void short_entry(u8*e,const char*name11,u8 attr,u32 cluster,u32 size){
 zero(e,32); for(int i=0;i<11;i++)e[i]=(u8)name11[i]; e[11]=attr;
 put16(e,20,(u16)(cluster>>16)); put16(e,26,(u16)cluster); put32(e,28,size);
}
static bool esp_write_blob(block_device_t*part, u64 data_lba, u32 first_clus, const u8* src, u64 len){
 u64 done=0;
 while(done<len){
  u64 left=len-done; u32 n=left>65536?65536:(u32)left; u32 secs=(n+511)/512;
  if(!part->write(part,data_lba+(first_clus-2)+done/512,secs,src+done))return false;
  done+=(u64)secs*512;
 }
 return true;
}
static bool esp_write_files(block_device_t*part, u32 spf){
 u32 fat_lba=32; u64 data_lba=(u64)fat_lba+2ULL*spf;
 u32 sbfc=(slotboot_elf_len+511)/512;
 if(CL_STATE>=(u32)(part->block_count-data_lba))return false;
 u32 nsecs=(u32)(((CL_STATE+1)*4+511)/512);        /* FAT sectors the chains span */
 if(nsecs>ESP_FAT_SECS||!sbfc||sbfc>SLOTBOOT_CLUS)return false;
 for(u32 s=0;s<nsecs;s++) if(!part->read(part,(u64)fat_lba+s,1,esp_fat+s*512))return false;
 put32(esp_fat,2*4,0x0fffffff); put32(esp_fat,3*4,0x0fffffff); put32(esp_fat,4*4,0x0fffffff);
 for(u32 c=0;c<sbfc;c++) put32(esp_fat,(SLOTBOOT_FIRST+c)*4,(c+1<sbfc)?(SLOTBOOT_FIRST+c+1):0x0fffffffu);
 put32(esp_fat,CL_ALEX*4,0x0fffffff);
 for(u32 c=0;c<SLOT_CLUS;c++) put32(esp_fat,(CL_KA+c)*4,(c+1<SLOT_CLUS)?(CL_KA+c+1):0x0fffffffu);
 for(u32 c=0;c<SLOT_CLUS;c++) put32(esp_fat,(CL_KB+c)*4,(c+1<SLOT_CLUS)?(CL_KB+c+1):0x0fffffffu);
 put32(esp_fat,CL_STATE*4,0x0fffffff);
 for(u32 f=0;f<2;f++) for(u32 s=0;s<nsecs;s++)
  if(!part->write(part,(u64)fat_lba+(u64)f*spf+s,1,esp_fat+s*512))return false;
 /* root dir (cluster 2) */
 zero(esp_sec,512); short_entry(esp_sec,"EFI        ",0x10,3,0);
 if(!part->write(part,data_lba,1,esp_sec))return false;
 /* EFI dir (cluster 3): BOOT + ALEX */
 zero(esp_sec,512); short_entry(esp_sec,".          ",0x10,3,0); short_entry(esp_sec+32,"..         ",0x10,2,0); short_entry(esp_sec+64,"BOOT       ",0x10,4,0); short_entry(esp_sec+96,"ALEX       ",0x10,CL_ALEX,0);
 if(!part->write(part,data_lba+1,1,esp_sec))return false;
 /* BOOT dir (cluster 4): BOOTX64.EFI = slotboot */
 zero(esp_sec,512); short_entry(esp_sec,".          ",0x10,4,0); short_entry(esp_sec+32,"..         ",0x10,3,0); short_entry(esp_sec+64,"BOOTX64 EFI",0x20,SLOTBOOT_FIRST,slotboot_elf_len);
 if(!part->write(part,data_lba+2,1,esp_sec))return false;
 /* ALEX dir: KA, KB, STATE (entries 2,3,4 - update.c patches sizes by index) */
 zero(esp_sec,512); short_entry(esp_sec,".          ",0x10,CL_ALEX,0); short_entry(esp_sec+32,"..         ",0x10,3,0); short_entry(esp_sec+64,"KA      EFI",0x20,CL_KA,(u32)g_selfimg_size); short_entry(esp_sec+96,"KB      EFI",0x20,CL_KB,(u32)g_selfimg_size); short_entry(esp_sec+128,"STATE      ",0x20,CL_STATE,SLOT_STATE_LEN);
 if(!part->write(part,data_lba+(CL_ALEX-2),1,esp_sec))return false;
 /* payloads */
 if(!esp_write_blob(part,data_lba,SLOTBOOT_FIRST,slotboot_elf,slotboot_elf_len))return false;
 if(!esp_write_blob(part,data_lba,CL_KA,g_selfimg,g_selfimg_size))return false;
 if(!esp_write_blob(part,data_lba,CL_KB,g_selfimg,g_selfimg_size))return false;
 /* STATE */
 zero(esp_sec,512);
 { const char*t="ALEXOS-SLOT v1\ncur=A\npend=-\ntries=0\nboot=A\n"; u32 k=0; while(t[k]){esp_sec[k]=(u8)t[k];k++;} while(k<SLOT_STATE_LEN)esp_sec[k++]=' '; }
 if(!part->write(part,data_lba+(CL_STATE-2),1,esp_sec))return false;
 return part->flush?part->flush(part->ctx):true;
}

const char* install_run(u32 target_id, u32*out_esp, u32*out_data){
 block_device_t*t=find_disk(target_id);
 if(!t)return "no such disk";
 if(target_id==fs_mounted_disk_id())return "refused: that is the running system disk";
 if(!g_selfimg_size)return "no self image in memory (boot capture failed)";
 u64 total=t->block_count;
 if(total<ESP_START+ESP_SECTORS+DATA_MIN+TAIL_GAP)return "disk too small (need about 226 MiB)";
 u64 data_start=ESP_START+ESP_SECTORS, data_secs=total-data_start-TAIL_GAP;
 gpt_partition_t parts[2]; zero((u8*)parts,sizeof parts);
 u8 dguid[16]; make_guid(dguid,0xd15c0000u^target_id);
 cpy(parts[0].type_guid,ESP_GUID,16); make_guid(parts[0].unique_guid,0xe5000001u^target_id);
 parts[0].first_lba=ESP_START; parts[0].last_lba=ESP_START+ESP_SECTORS-1; parts[0].sectors=ESP_SECTORS;
 { const char*n="Alex OS ESP"; u32 k=0; while(n[k]){parts[0].name[k]=n[k];k++;} parts[0].name[k]=0; }
 cpy(parts[1].type_guid,DATA_GUID,16); make_guid(parts[1].unique_guid,0xda7a0002u^target_id);
 parts[1].first_lba=data_start; parts[1].last_lba=data_start+data_secs-1; parts[1].sectors=data_secs;
 { const char*n="Alex OS Data"; u32 k=0; while(n[k]){parts[1].name[k]=n[k];k++;} parts[1].name[k]=0; }
 if(!gpt_write_layout(t,parts,2,dguid))return "GPT write failed";
 /* ESP */
 gpt_partition_t p; block_device_t pd; u32 spf=0;
 if(!gpt_find_nth(t,0,&p)||!gpt_make_partition_device(t,&p,&pd))return "ESP partition device failed";
 if(!fat32_format(&pd,"ALEXOS ESP ",1,0x41000000u^target_id))return "ESP format failed";
 { fat32_info_t fi; if(!fat32_mount(&pd,&fi))return "ESP remount check failed"; spf=fi.sectors_per_fat; }
 if(!esp_write_files(&pd,spf))return "ESP file write failed";
 /* DATA: ext2 since o81 (P2 exit) - native POSIX volume, no journal
  * file needed; exFAT remains the format of removable/legacy media.
  * Verify end to end through the real driver: mount, write a seed
  * file, read it back byte for byte, remove it. */
 if(!gpt_find_nth(t,1,&p)||!gpt_make_partition_device(t,&p,&pd))return "data partition device failed";
 if(!ext2_format(&pd,0x41000001u^target_id))return "data format failed";
 { ext2_info_t ei;
   if(!ext2_mount(&pd,&ei))return "verify: data mount failed";
   static const char seed[]="Alex OS ext2 data volume\n";
   if(!ext2_create_file(&pd,&ei,"/ALEXOS.TXT",seed,sizeof(seed)-1))return "verify: seed write failed";
   char rb[32]; u64 got=0;
   if(!ext2_read_file(&pd,&ei,"/ALEXOS.TXT",rb,sizeof(rb),&got)||got!=sizeof(seed)-1)return "verify: seed read failed";
   for(u32 i=0;i<got;i++)if(rb[i]!=seed[i])return "verify: seed content mismatch";
   if(!ext2_unlink(&pd,&ei,"/ALEXOS.TXT"))return "verify: seed unlink failed"; }
 { const char* ce = cabnd_seed(&pd); if(ce) return ce; }
 font_seed(&pd);   /* o177: never fatal - skips loudly, runtime falls back to bitmap CJK */
 if(!gpt_find_nth(t,0,&p)||!gpt_make_partition_device(t,&p,&pd))return "verify: ESP reopen failed";
 { fat32_info_t fi; u64 got=0;
   if(!fat32_mount(&pd,&fi))return "verify: ESP mount failed";
   if(g_selfimg_size>sizeof(verify_buf))return "verify: image too large";
   if(!fat32_read_file(&pd,&fi,"/EFI/ALEX/KA.EFI",verify_buf,sizeof(verify_buf),&got))return "verify: KA.EFI read failed";
   if(got!=g_selfimg_size)return "verify: KA.EFI size mismatch";
   for(u64 i=0;i<got;i++)if(verify_buf[i]!=g_selfimg[i])return "verify: KA.EFI content mismatch";
   got=0;
   if(!fat32_read_file(&pd,&fi,"/EFI/BOOT/BOOTX64.EFI",verify_buf,sizeof(verify_buf),&got))return "verify: BOOTX64.EFI read failed";
   if(got!=slotboot_elf_len)return "verify: BOOTX64.EFI size mismatch";
   for(u64 i=0;i<got;i++)if(verify_buf[i]!=slotboot_elf[i])return "verify: BOOTX64.EFI content mismatch"; }
 if(out_esp)*out_esp=ESP_SECTORS;
 if(out_data)*out_data=(u32)data_secs;
 return 0;
}
