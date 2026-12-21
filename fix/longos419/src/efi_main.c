#include "types.h"
typedef u64 EFI_STATUS;typedef void*EFI_HANDLE;typedef struct{u32 V,W,H,F,pi[4],Pitch;} GMODE;typedef struct{u32 M,m;GMODE*Info;u64 Size,FB,FBS;} GMODEL;typedef struct{u64 x[47];} BS;typedef struct{u8 p[96];BS*bs;u64 n;u64 ct;} ST;typedef EFI_STATUS(*LOC)(void*,void*,void**);typedef EFI_STATUS(*GET)(u64*,void*,u64*,u64*,u32*);typedef EFI_STATUS(*EXIT)(EFI_HANDLE,u64);typedef EFI_STATUS(*POOL)(u64,u64,void**);typedef struct{u8 g[16];void*t;} CFG;
extern void kernel_main(u64,u64,u64,u64,void*,u64,u64,void*);
extern void console_set_fb_swap(bool);static bool eq(const u8*a,const u8*b){for(int i=0;i<16;i++)if(a[i]!=b[i])return false;return true;}
/* ---- self-image capture for the installer (see selfimg.h) ---- */
#include "selfimg.h"
u8 g_selfimg[SELFIMG_CAP];
u64 g_selfimg_size;
u8 g_cabnd[262144];
u64 g_cabnd_size;
extern void serial_init(void); extern void serial_text(const char*); extern void serial_hex64(u64);
typedef EFI_STATUS(*HP)(EFI_HANDLE,const u8*,void**);
typedef EFI_STATUS(*FOPEN)(void*,void**,const u16*,u64,u64);
typedef EFI_STATUS(*FRW)(void*,u64*,void*);
typedef EFI_STATUS(*FCLOSE)(void*);
typedef EFI_STATUS(*OVOL)(void*,void**);
typedef EFI_STATUS(*LHBUF)(u32,const u8*,void*,u64*,EFI_HANDLE**);
static const u16 self_path[]={'\\','E','F','I','\\','B','O','O','T','\\','B','O','O','T','X','6','4','.','E','F','I',0};
static const u16 ka_path[]={'\\','E','F','I','\\','A','L','E','X','\\','K','A','.','E','F','I',0};
static const u16 kb_path[]={'\\','E','F','I','\\','A','L','E','X','\\','K','B','.','E','F','I',0};
static const u16 cabnd_path[]={'\\','E','F','I','\\','A','L','E','X','\\','C','A','B','N','D','.','B','I','N',0};
extern char g_boot_slot;   /* update.c */
static bool try_capture(void*sfs,const u16*path){
 OVOL ov=(OVOL)(uptr)*(u64*)((u8*)sfs+8);
 void*root=0; if(ov(sfs,&root)||!root)return false;
 FOPEN fo=(FOPEN)(uptr)*(u64*)((u8*)root+8);
 void*file=0; EFI_STATUS st=fo(root,&file,path,1,0);
 if(st||!file)return false;
 FRW fr=(FRW)(uptr)*(u64*)((u8*)file+32);
 u64 n=SELFIMG_CAP; st=fr(file,&n,g_selfimg);
 FCLOSE fc=(FCLOSE)(uptr)*(u64*)((u8*)file+16); fc(file);
 if(st||!n)return false;
 g_selfimg_size=n;
 serial_text("[SELFIMG] captured size="); serial_hex64(n); serial_text("\r\n");
 return true;
}
typedef EFI_STATUS(*FSEEK)(void*,u64);
typedef EFI_STATUS(*FGETINFO)(void*,const u8*,u64*,void*);
static const u8 fsg_guid[16]={0x09,0x76,0x57,0x1e,0x3b,0x4a,0x59,0x53,0x8d,0xb6,0xe9,0xd0,0x84,0x39,0x2f,0x2a};
/* Diagnostic mirror of the CA bundle appended to the self image
   (P10, see selfimg.h): capture = copy the appended span out of
   g_selfimg once the self image itself has been captured. */
/* o177: the self image may carry the new 24-byte seed directory
   (magic ALEXSEED + BE64(ca_len) + BE64(font_len)); the CA bundle
   then sits before the font bytes, not directly before the last
   8 bytes. Old images keep the old trailer; parse both. */
static bool try_capture_cabnd(void){
 if(g_cabnd_size||!g_selfimg_size)return g_cabnd_size!=0;
 u64 bl=0; const u8* src=0;
 if(g_selfimg_size>=24){
  const u8*dir=g_selfimg+g_selfimg_size-24;
  if(dir[0]=='A'&&dir[1]=='L'&&dir[2]=='E'&&dir[3]=='X'&&dir[4]=='S'&&dir[5]=='E'&&dir[6]=='E'&&dir[7]=='D'){
   u64 fl=0; for(int i=0;i<8;i++) bl=(bl<<8)|dir[8+i];
   for(int i=0;i<8;i++) fl=(fl<<8)|dir[16+i];
   if(bl&&bl+fl+24<=g_selfimg_size) src=g_selfimg+g_selfimg_size-24-fl-bl;
  }
 }
 if(!src){
  const u8*hdr=g_selfimg+g_selfimg_size-8;
  bl=0; for(int i=0;i<8;i++) bl=(bl<<8)|hdr[i];
  if(bl&&bl+8<=g_selfimg_size) src=g_selfimg+g_selfimg_size-8-bl;
 }
 if(!src||!bl||bl>sizeof(g_cabnd))return false;
 for(u64 i=0;i<bl;i++) g_cabnd[i]=src[i];
 g_cabnd_size=bl;
 serial_text("[CABND] captured size="); serial_hex64(bl); serial_text("\r\n");
 return true;
}
/* Optional cross-check ONLY: a release-signed bundle also staged as
   a loose file \EFI\ALEX\CABND.BIN on the boot volume. Reads the
   file size via FileInfo, seeks to (size - bundle_len - 8), reads
   the bundle span and compares it against the in-image copy. Any
   failure is a note, never fatal - the in-image bundle is the
   source of truth, and its signature is verified in install.c. */
static void cabnd_xcheck(void*sfs){
 if(!g_cabnd_size)return;
 OVOL ov=(OVOL)(uptr)*(u64*)((u8*)sfs+8);
 void*root=0; if(ov(sfs,&root)||!root)return;
 FOPEN fo=(FOPEN)(uptr)*(u64*)((u8*)root+8);
 void*file=0; if(fo(root,&file,cabnd_path,1,0)||!file)return;
 FCLOSE fc=(FCLOSE)(uptr)*(u64*)((u8*)file+16);
 FGETINFO gi=(FGETINFO)(uptr)*(u64*)((u8*)file+56);
 u8 fibuf[128]; u64 fbsz=sizeof(fibuf);
 if(gi(file,fsg_guid,&fbsz,fibuf)){fc(file);return;}
 u64 fsz=*(u64*)(fibuf+8);
 if(fsz<g_cabnd_size+8){fc(file);return;}
 FSEEK sk=(FSEEK)(uptr)*(u64*)((u8*)file+40);
 if(sk(file,fsz-g_cabnd_size-8)){fc(file);return;}
 static u8 xbuf[131072];
 FRW fr=(FRW)(uptr)*(u64*)((u8*)file+32);
 u64 n=g_cabnd_size; EFI_STATUS st=fr(file,&n,xbuf);
 fc(file);
 if(st||n!=g_cabnd_size)return;
 for(u64 i=0;i<n;i++) if(xbuf[i]!=g_cabnd[i]){ serial_text("[CABND] xcheck MISMATCH (loose file differs; in-image bundle kept)\r\n"); return; }
 serial_text("[CABND] xcheck ok (loose CABND.BIN matches in-image bundle)\r\n");
}
static void selfimg_capture(EFI_HANDLE h,ST*s){
 const u8 lig[16]={0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b};
 const u8 sfg[16]={0x22,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b};
 HP hp=(HP)(uptr)s->bs->x[19];
 void*li=0; if(hp(h,lig,&li)||!li){serial_text("[SELFIMG] no loaded-image\r\n");return;}
 /* o99: slotboot tells us the slot via LoadOptions ("SLOT=X"). An image
    loaded from a pool buffer may have no DeviceHandle, so fall back to
    scanning every SimpleFileSystem handle for the slot file. */
 const u16*want=self_path;
 if(li){ u32 losz=*(u32*)((u8*)li+48); const u16*lo=*(const u16**)((u8*)li+56);
  if(lo&&losz>=12&&lo[0]=='S'&&lo[1]=='L'&&lo[2]=='O'&&lo[3]=='T'&&lo[4]=='='){ char sl=(char)lo[5]; if(sl=='A'||sl=='B'){ g_boot_slot=sl; want=(sl=='A')?ka_path:kb_path; } } }
 void*dev=*(void**)((u8*)li+24);
 void*sfs=0; if(dev&&!hp(dev,sfg,&sfs)&&sfs&&try_capture(sfs,want)){ if(try_capture_cabnd())cabnd_xcheck(sfs); return; }
 if(dev&&!hp(dev,sfg,&sfs)&&sfs&&want!=self_path&&try_capture(sfs,self_path)){ try_capture_cabnd(); return; }
 LHBUF lhb=(LHBUF)(uptr)s->bs->x[39];
 u64 cnt=0; EFI_HANDLE*hs=0;
 if(!lhb(2,sfg,0,&cnt,&hs)&&hs){ for(u64 i=0;i<cnt;i++){ void*f2=0; if(!hp(hs[i],sfg,&f2)&&f2){ if(try_capture(f2,want)){ try_capture_cabnd(); return; } if(want!=self_path&&try_capture(f2,self_path)){ try_capture_cabnd(); return; } } } }
 serial_text("[SELFIMG] capture failed\r\n");
}
void*g_efi_rt; /* s109: RuntimeServices for BootNext/ResetSystem (realhw.c) */
EFI_STATUS efi_main(EFI_HANDLE h,ST*s){
 serial_init();
 g_efi_rt=*(void**)((u8*)s+88);
 selfimg_capture(h,s);
 const u8 ag[16]={0x71,0xe8,0x68,0x88,0xf1,0xe4,0xd3,0x11,0xbc,0x22,0,0x80,0xc7,0x3c,0x88,0x81};const u8 gg[16]={0xde,0xa9,0x42,0x90,0xdc,0x23,0x38,0x4a,0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a};
 void*proto=0;LOC loc=(LOC)(uptr)s->bs->x[40];if(loc(gg,0,&proto))return 1;GMODEL*mode=*(GMODEL**)((u8*)proto+24);
 /* O4: resolution adaptation - enumerate GOP modes and switch to the best
    one instead of accepting whatever the firmware happened to pick.
    Kernel rendering assumes BGR 32-bit pixels, so only PixelFormat==1
    modes qualify; prefer the largest mode within 1920x1080, at least
    1024x600. QueryMode info buffers are firmware-allocated and simply
    leaked (a few hundred bytes; the memory map is fetched afterwards). */
 {typedef EFI_STATUS(*QMODE)(void*,u32,u64*,GMODE**);typedef EFI_STATUS(*SMODE)(void*,u32);
  QMODE qm=(QMODE)(uptr)*(u64*)((u8*)proto+0);SMODE sm=(SMODE)(uptr)*(u64*)((u8*)proto+8);
  /* Policy: firmware normally starts in the panel's native mode - keep it
     when it is usable (BGR, >=1024x600). Only rescue a poor default
     (BltOnly/RGB, or a tiny mode) by switching to the largest qualifying
     BGR mode up to 1920x1080. */
  GMODE*cur=mode->Info;
  bool sane=cur->F==1&&cur->W>=1024&&cur->H>=600;
  u32 best=mode->m;u64 bestpx=0;
  if(!sane)for(u32 i=0;i<mode->M;i++){u64 sz=0;GMODE*inf=0;if(qm(proto,i,&sz,&inf)||!inf)continue;
   if(inf->F!=1||inf->W<1024||inf->H<600||inf->W>1920||inf->H>1080)continue;
   u64 px=(u64)inf->W*inf->H;if(px>bestpx){bestpx=px;best=i;}}
  if(best!=mode->m&&!sm(proto,best))mode=*(GMODEL**)((u8*)proto+24);
  serial_text("[FB] GOP mode=");serial_hex64(mode->m);serial_text(" ");serial_hex64(mode->Info->W);serial_text("x");serial_hex64(mode->Info->H);serial_text("\r\n");}
 /* RGB-only firmware (format 0) with no qualifying BGR mode: keep
    the mode and have the console swap R/B on every pixel write. */
 console_set_fb_swap(mode->Info->F==0);
 GMODE*m=mode->Info;GET get=(GET)(uptr)s->bs->x[7];u64 z=0,key=0,ds=0;u32 v=0;if(get(&z,0,&key,&ds,&v)!=0x8000000000000005ULL)return 2;z+=2*ds+1024;void*map=0;POOL al=(POOL)(uptr)s->bs->x[8];if(al(4,z,&map))return 3;if(get(&z,map,&key,&ds,&v))return 4;void*rsdp=0;for(u64 i=0;i<s->n;i++){CFG*c=(CFG*)((u8*)s->ct+i*24);if(eq(c->g,ag)){rsdp=c->t;break;}}if(!rsdp)return 6;EXIT ex=(EXIT)(uptr)s->bs->x[29];if(ex(h,key)){if(get(&z,map,&key,&ds,&v))return 5;if(ex(h,key))return 5;}kernel_main(mode->FB,(u64)m->Pitch*4,m->W,m->H,map,z,ds,rsdp);return 0;
}
