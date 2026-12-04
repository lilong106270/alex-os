#include "types.h"
#include "slotlayout.h"
/* o99: dual-slot boot chooser. The firmware loads this image as
   \EFI\BOOT\BOOTX64.EFI; it reads \EFI\ALEX\STATE, picks the kernel
   slot (\EFI\ALEX\KA.EFI / KB.EFI), loads it from a pool buffer and
   StartImages it, telling it the slot via LoadOptions "SLOT=X".
   Rollback rule: a pending slot gets at most 2 boot attempts; the
   kernel commits it (see update.c) once it is up, which clears pend.
   If the pending image cannot even load, fall back to cur at once.
   Standalone EFI app: no kernel code, serial via raw port IO. */
typedef u64 EFI_STATUS; typedef void* EFI_HANDLE;
typedef struct { u64 x[47]; } BS;
typedef struct { u8 p[96]; BS* bs; u64 n; u64 ct; } ST;
typedef EFI_STATUS (*HPFN)(EFI_HANDLE, const u8*, void**);
typedef EFI_STATUS (*POOLFN)(u64, u64, void**);
typedef EFI_STATUS (*LOADFN)(u64, EFI_HANDLE, void*, void*, u64, EFI_HANDLE*);
typedef EFI_STATUS (*STARTFN)(EFI_HANDLE, u64*, u16**);
typedef EFI_STATUS (*OVOLFN)(void*, void**);
typedef EFI_STATUS (*FOPENFN)(void*, void**, const u16*, u64, u64);
typedef EFI_STATUS (*FRWFN)(void*, u64*, void*);
typedef EFI_STATUS (*FSETFN)(void*, u64);
typedef EFI_STATUS (*FCLOSEFN)(void*);

static void outb(u16 port, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(port)); }
static u8 inb(u16 port){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(port)); return v; }
static void sputc(char c){ while(!(inb(0x3FD) & 0x20)){} outb(0x3F8, (u8)c); }
static void stext(const char* s){ while(*s) sputc(*s++); }
static void snum(u64 v){ char b[20]; int n = 0; if(!v){ sputc('0'); return; } while(v){ b[n++] = (char)('0' + v % 10); v /= 10; } while(n) sputc(b[--n]); }

static const u8 LIG[16] = {0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b};
static const u8 SFG[16] = {0x22,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b};
static const u16 PATH_STATE[] = {'\\','E','F','I','\\','A','L','E','X','\\','S','T','A','T','E',0};
static const u16 PATH_KA[] = {'\\','E','F','I','\\','A','L','E','X','\\','K','A','.','E','F','I',0};
static const u16 PATH_KB[] = {'\\','E','F','I','\\','A','L','E','X','\\','K','B','.','E','F','I',0};

static void* g_root;
static void* file_open(const u16* path, u64 mode){
 if(!g_root) return 0;
 FOPENFN fo = (FOPENFN)(uptr)*(u64*)((u8*)g_root + 8);
 void* f = 0; EFI_STATUS s = fo(g_root, &f, path, mode, 0);
 return (s || !f) ? 0 : f;
}
static void file_close(void* f){ if(f){ FCLOSEFN fc = (FCLOSEFN)(uptr)*(u64*)((u8*)f + 16); fc(f); } }
static bool file_read(void* f, u64* n, void* buf){ FRWFN fr = (FRWFN)(uptr)*(u64*)((u8*)f + 32); return fr(f, n, buf) == 0; }
static bool file_write0(void* f, u64 n, void* buf){
 FSETFN fs = (FSETFN)(uptr)*(u64*)((u8*)f + 56); if(fs(f, 0)) return false;
 FRWFN fw = (FRWFN)(uptr)*(u64*)((u8*)f + 40); u64 w = n; return fw(f, &w, buf) == 0 && w == n;
}

static char st_cur, st_pend; static u32 st_tries;
static void state_parse(const char* b, u32 n){
 st_cur = 'A'; st_pend = '-'; st_tries = 0;
 for(u32 i = 0; i + 5 < n; i++){
  if(b[i] == 'c' && b[i+1] == 'u' && b[i+2] == 'r' && b[i+3] == '=') st_cur = b[i+4];
  if(b[i] == 'p' && b[i+1] == 'e' && b[i+2] == 'n' && b[i+3] == 'd' && b[i+4] == '=') st_pend = b[i+5];
  if(b[i] == 't' && b[i+1] == 'r' && b[i+2] == 'i' && b[i+3] == 'e' && b[i+4] == 's' && b[i+5] == '='){
   u32 v = 0; u32 j = i + 6; while(j < n && b[j] >= '0' && b[j] <= '9'){ v = v * 10 + (u32)(b[j] - '0'); j++; } st_tries = v;
  }
 }
 if(st_cur != 'A' && st_cur != 'B') st_cur = 'A';
 if(st_pend != 'A' && st_pend != 'B') st_pend = '-';
 if(st_pend == st_cur) st_pend = '-';
}
static void state_compose(char* out, char boot){   /* exactly SLOT_STATE_LEN bytes */
 const char* hdr = "ALEXOS-SLOT v1\n";
 u32 k = 0; while(hdr[k]){ out[k] = hdr[k]; k++; }
 const char* l1 = "cur="; for(u32 i = 0; l1[i]; i++) out[k++] = l1[i]; out[k++] = st_cur; out[k++] = '\n';
 const char* l2 = "pend="; for(u32 i = 0; l2[i]; i++) out[k++] = l2[i]; out[k++] = st_pend; out[k++] = '\n';
 const char* l3 = "tries="; for(u32 i = 0; l3[i]; i++) out[k++] = l3[i];
 { char tmp[12]; int tn = 0; u32 v = st_tries; if(!v) tmp[tn++] = '0'; while(v){ tmp[tn++] = (char)('0' + v % 10); v /= 10; } while(tn) out[k++] = tmp[--tn]; }
 out[k++] = '\n';
 const char* l4 = "boot="; for(u32 i = 0; l4[i]; i++) out[k++] = l4[i]; out[k++] = boot; out[k++] = '\n';
 while(k < SLOT_STATE_LEN) out[k++] = ' ';
}

EFI_STATUS efi_main(EFI_HANDLE h, ST* s){
 BS* bs = s->bs;
 HPFN hp = (HPFN)(uptr)bs->x[19];
 POOLFN al = (POOLFN)(uptr)bs->x[8];
 LOADFN load = (LOADFN)(uptr)bs->x[25];
 STARTFN start = (STARTFN)(uptr)bs->x[26];
 stext("[SLOTBOOT] start\r\n");
 void* li = 0; if(hp(h, LIG, &li) || !li){ stext("[SLOTBOOT] no loaded-image\r\n"); return 1; }
 void* dev = *(void**)((u8*)li + 24);
 void* sfs = 0; if(!dev || hp(dev, SFG, &sfs) || !sfs){ stext("[SLOTBOOT] no simple-fs\r\n"); return 1; }
 OVOLFN ov = (OVOLFN)(uptr)*(u64*)((u8*)sfs + 8);
 if(ov(sfs, &g_root) || !g_root){ stext("[SLOTBOOT] open-volume fail\r\n"); return 1; }
 /* read STATE (missing -> defaults) */
 static char sbuf[512];
 { void* f = file_open(PATH_STATE, 1); if(f){ u64 n = sizeof(sbuf); file_read(f, &n, sbuf); file_close(f); } }
 state_parse(sbuf, SLOT_STATE_LEN);
 /* choose */
 char chosen = st_cur; bool rolled = false;
 if(st_pend != '-'){
  if(st_tries >= 2){ st_pend = '-'; st_tries = 0; chosen = st_cur; rolled = true; }
  else { st_tries++; chosen = st_pend; }
 }
 { static char wbuf[SLOT_STATE_LEN]; state_compose(wbuf, chosen);
   void* f = file_open(PATH_STATE, 3); if(!f) f = file_open(PATH_STATE, 3 | (u64)0x8000000000000000ULL);
   if(f){ file_write0(f, SLOT_STATE_LEN, wbuf); file_close(f); } }
 stext("[SLOTBOOT] chosen="); sputc(chosen);
 stext(" cur="); sputc(st_cur); stext(" pend="); sputc(st_pend);
 stext(" tries="); snum(st_tries); if(rolled) stext(" ROLLEDBACK"); stext("\r\n");
 /* load + start the kernel image, with one fallback to cur */
 for(int attempt = 0; attempt < 2; attempt++){
  char slot = attempt == 0 ? chosen : st_cur;
  if(attempt == 1 && slot == chosen) break;
  void* f = file_open(slot == 'A' ? PATH_KA : PATH_KB, 1);
  if(!f){ stext("[SLOTBOOT] kernel file missing\r\n"); continue; }
  void* img = 0; if(al(2, SELFIMG_CAP, &img) || !img){ file_close(f); stext("[SLOTBOOT] pool fail\r\n"); return 1; }
  u64 n = SELFIMG_CAP; bool ok = file_read(f, &n, img); file_close(f);
  if(!ok || !n){ stext("[SLOTBOOT] kernel read fail\r\n"); continue; }
  EFI_HANDLE child = 0;
  if(load(0, h, 0, img, n, &child) || !child){ stext("[SLOTBOOT] LoadImage fail\r\n");
   if(attempt == 0 && chosen != st_cur){   /* a pending image that cannot even load will never heal: drop pend now */
    st_pend = '-'; st_tries = 0;
    static char wbuf2[SLOT_STATE_LEN]; state_compose(wbuf2, st_cur);
    void* f2 = file_open(PATH_STATE, 3); if(f2){ file_write0(f2, SLOT_STATE_LEN, wbuf2); file_close(f2); }
    stext("[SLOTBOOT] pend dropped (unloadable)\r\n"); }
   continue; }
  void* cli = 0;
  if(!hp(child, LIG, &cli) && cli){   /* tell the kernel its slot: LoadOptions = u16 "SLOT=X" */
   static u16 lo[8]; lo[0] = 'S'; lo[1] = 'L'; lo[2] = 'O'; lo[3] = 'T'; lo[4] = '='; lo[5] = (u16)slot; lo[6] = 0;
   *(u32*)((u8*)cli + 48) = 14; *(void**)((u8*)cli + 56) = lo;
  }
  stext("[SLOTBOOT] starting slot "); sputc(slot); stext("\r\n");
  start(child, 0, 0);
  stext("[SLOTBOOT] image returned\r\n");
 }
 stext("[SLOTBOOT] no bootable slot - halted\r\n");
 for(;;) __asm__ volatile("hlt");
}
