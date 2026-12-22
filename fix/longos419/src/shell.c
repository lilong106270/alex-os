#include "shell.h"
#include "svc.h"
#include "hda.h"
#include "audio.h"
#include "wifi.h"
#include "firmware.h" /* s98: fwtest command */
#include "tls.h"
#include "hsts.h"   /* o213: `hsts` command */
#include "rng.h"
#include "version.h"
#include "keycode.h"
#include "vfs.h"
#include "pci.h"
#include "device.h"
#include "nvme.h"
#include "fs.h"
#include "memory.h"
#include "sched.h"
#include "process.h"
#include "appreg.h"   /* N8: apps / appreg commands */
#include "hwinfo.h"   /* hw inventory: hwinfo command */
#include "touchpad.h"  /* tpinfo: touchpad locate/i2c/mxt report */
#include "desktop.h"
#include "rtc.h"
#include "net.h"
#include "realhw.h" /* s109: watchdog/bootnext */
#include "usb_audio.h" /* s110: usbaudio */
#include "print.h"
#include "hpet.h"
#include "virtio_gpu.h"
static volatile u32 spawn_mask;
static void spawn_worker(void *a){ __sync_fetch_and_or(&spawn_mask, 1u << (u32)(uptr)a); thread_exit(); }
#include "install.h"
#include "power.h"
#include "acpi.h"
#include "hello_elf.h"
#include "lxhello_elf.h"
#include "lxsock_elf.h"
#include "lxudp_elf.h"
#include "lxudpsrv_elf.h"
#include "lxsrv_elf.h"
#include "lxepoll_elf.h"
#include "lxmisc_elf.h"
#include "lxclone_elf.h"
#include "lxmusl_elf.h"
#include "lxmusl2_elf.h"
#include "busybox_elf.h"
#include "sh_elf.h"
#include "bad_elf.h"
#include "spin_elf.h"
#include "cat_elf.h"
#include "big_elf.h"
#include "upper_elf.h"
#include "gui_elf.h"
#include "envtest_elf.h"
#include "apiq_elf.h"
#include "guiq_elf.h"
#include "calc_elf.h"
#include "clock2_elf.h"
#include "imgview_elf.h"
#include "authenticator_elf.h"
#include "powerstat_elf.h"
#include "diskusage_elf.h"
#include "passkeys_elf.h"
#include "logs_elf.h"
#include "charmap_elf.h"
#include "fontview_elf.h"
#include "paint_elf.h"
#include "textedit_elf.h"
#include "startup_elf.h"
#include "software_elf.h"
#include "keyboard_elf.h"
#include "drivers_elf.h"
#include "firmware_elf.h"
#include "language_elf.h"
#include "network_elf.h"
#include "pdfview_elf.h"
#include "mmapq_elf.h"
#include "sockq_elf.h"
#include "thrq_elf.h"
#include "nulli_elf.h"
#include "dynmain_elf.h"
#include "ldalexos_elf.h"
#include "libfoo_so.h"
#include "libbar_so.h"
#include "libbaz_so.h"
#include "dynplain_elf.h"
#include "hellodyn_elf.h"
#include "dynmiss_elf.h"
#include "dynbad_elf.h"
#include "dyndl_elf.h"
#include "dynrun_elf.h"
#include "input_dev.h"
#include "ime_service.h"   /* D2: system IME in kernel line editor */
extern void kbd_set_user_focus(bool);
#include "nvme.h"
#include "block.h"
#include "serial.h"
extern void js_smoke(void);
extern void console_clear(u32); extern void console_text(u64,u64,const char*,u32);
#define MAXL 96
static char line[MAXL]; static u32 len; static u32 prompt_y=170; static bool dirty;
static int bg_tids[8]; static u32 bg_n;
static int ush_tid=-1;
static int spawn_ush(void){
 if(ush_tid>=0){kbd_set_user_focus(true);return ush_tid;}
 int tid=process_spawn(sh_elf,sh_elf_len,"sh","/SH.ELF");
 if(tid>=0){ush_tid=tid;kbd_set_user_focus(true);}
 return tid;
}
bool shell_start_user_shell(void){return spawn_ush()>=0;}
bool shell_user_shell_running(void){return ush_tid>=0;}
static void cp(char*d,const char*s){u32 i=0;while(s[i]&&i<MAXL-1){d[i]=s[i];i++;}d[i]=0;}
static bool eq(const char*a,const char*b){u32 i=0;while(a[i]&&b[i]){char x=a[i],y=b[i];if(x>='a'&&x<='z')x-=32;if(y>='a'&&y<='z')y-=32;if(x!=y)return false;i++;}return a[i]==b[i];}
/* The console primitive is intentionally tiny; keep shell output within a 720p dev frame. */
static void put(u64 y,const char*s){console_text(24,y,s,0xffffff);}
static void help(void){put(prompt_y,"help version clear ls cat open read write close pwd cd sync stat pci dev nvme disk mem ps fs df");prompt_y+=16;put(prompt_y,"mkdir <path>  rm <path>  mv <old> <new>  touch <path>\nwrite <path> <text>  cat <path>  storage tests");prompt_y+=16;put(prompt_y,"echo <text>  reboot  mkbin  run <elf-path>  apps  appreg scan|remove <name>  gui close <app>");prompt_y+=16;}
static int g_woff;static bool write_all(int fd,const u8*p,u32 n){u32 off=0;while(off<n){u32 c=n-off;if(c>2048)c=2048;long w=vfs_write(fd,p+off,c);if(w!=(long)c){g_woff=(int)off;return false;}off+=c;}return true;}
static u32 u64dec(char*d,u64 v){char t[20];u32 n=0;do{t[n++]=(char)('0'+(v%10));v/=10;}while(v);for(u32 i=0;i<n;i++)d[i]=t[n-1-i];return n;}
/* L1: registry lookup for the `run` launcher - the entry whose name
 * or entry path matches arg (eq/appreg_find are case-insensitive). */
static const appreg_entry_t *run_lookup(const char *arg){
 const appreg_entry_t *e = appreg_find(arg);
 if(e) return e;
 int n = appreg_count();
 for(int i=0;i<n;i++){ const appreg_entry_t *c = appreg_get(i); if(c && eq(arg, c->entry)) return c; }
 return 0;
}
static void exec_cmd(void){
 line[len]=0; if(!len)return;
 if(eq(line,"help")){help();return;} if(eq(line,"version")){put(prompt_y,LONGOS_NAME " " LONGOS_VERSION);prompt_y+=16;return;} if(eq(line,"beep")){audio_beep(880,500);put(prompt_y,"beep");prompt_y+=16;return;} if(eq(line,"gpuinfo")){u32 found=0;for(u32 i=0;i<pci_count();i++){const pci_device_t*dv=pci_device(i);if(!dv||dv->class_code!=3)continue;found++;serial_text("[GPU] display vendor=");serial_hex32(dv->vendor);serial_text(" device=");serial_hex32(dv->device);serial_text(" subclass=");serial_hex32(dv->subclass);serial_text(" bar0=");serial_hex64(dv->bars[0]);serial_text("\r\n");}serial_text("[GPU] GOP framebuffer fixed at boot; native modeset (pipe/plane+EDID) not implemented, evaluated s110\r\n");put(prompt_y,found?"gpuinfo: see serial [GPU]":"gpuinfo: no display device");prompt_y+=16;return;}
 if(eq(line,"pcmtest")){static u8 pb[48000];for(u32 i=0;i<12000;i++){u32 ph=i%109;int v=ph<55?(int)(ph*24000/55)-12000:12000-(int)((ph-55)*24000/54);pb[i*4]=(u8)v;pb[i*4+1]=(u8)(v>>8);pb[i*4+2]=(u8)v;pb[i*4+3]=(u8)(v>>8);}int brc=audio_stream_begin(48000,2,16);int wrc=brc==0?audio_stream_write(pb,sizeof pb):-9;u32 pl=audio_stream_played();audio_stream_stop();serial_text("[AUDIO] pcmtest begin=");serial_hex32((u32)brc);serial_text(" write=");serial_hex32((u32)wrc);serial_text(" played=");serial_hex32(pl);serial_text("\r\n");put(prompt_y,(brc==0&&wrc==0&&pl>=sizeof pb)?"pcmtest: PASS (see serial)":"pcmtest: FAIL (see serial)");prompt_y+=16;return;}
 if(eq(line,"usbaudio")){if(!usb_audio_present()){put(prompt_y,"usbaudio: no USB audio device");}else{u32 done=usb_audio_tone(440,500);put(prompt_y,done?"usbaudio: tone sent (see serial)":"usbaudio: tone FAIL");}prompt_y+=16;return;}
 if(eq(line,"fwtest")){u32 p=firmware_selftest();put(prompt_y,p==4?"fwtest: PASS 4/4":"fwtest: FAIL (see serial [FW])");prompt_y+=16;return;} if(eq(line,"wifi")){char wb[64];wifi_summary(wb,sizeof wb);put(prompt_y,wb);prompt_y+=16;return;}
 if(eq(line,"printtest")){long n=print_lpt_job(print_test_page());put(prompt_y,n>=0?"printtest: sent":"printtest: FAIL");prompt_y+=16;return;}
 if(line[0]=='p'&&line[1]=='r'&&line[2]=='i'&&line[3]=='n'&&line[4]=='t'&&line[5]==' '){long n=print_lpt_job(line+6);put(prompt_y,n>=0?"print: sent":"print: FAIL");prompt_y+=16;return;}
 if(eq(line,"printusb")){long n=print_usb_job(print_test_page());put(prompt_y,n>=0?"printusb: sent":"printusb: no printer");prompt_y+=16;return;}
 if(line[0]=='p'&&line[1]=='r'&&line[2]=='i'&&line[3]=='n'&&line[4]=='t'&&line[5]=='i'&&line[6]=='p'&&line[7]=='p'&&line[8]==' '){const char*p=line+9;static char ipb[32];static char pp[64];u32 in=0;while(*p&&*p!=' '&&in<31)ipb[in++]=*p++;ipb[in]=0;while(*p==' ')p++;u32 pn=0;if(*p){while(*p&&pn<63)pp[pn++]=*p++;}else{const char*d="/ipp/print";while(*d)pp[pn++]=*d++;}pp[pn]=0;u32 ip;u32 port=631;char*colon=ipb;while(*colon&&*colon!=':')colon++;if(*colon==':'){*colon=0;port=0;const char*q=colon+1;while(*q>='0'&&*q<='9'){port=port*10+(u32)(*q-'0');q++;}}int rc=-1;if(print_parse_ip(ipb,&ip))rc=print_ipp_job(ip,(u16)port,pp,print_test_page());put(prompt_y,rc==0?"printipp: sent":"printipp: FAIL");prompt_y+=16;return;}
 if(line[0]=='p'&&line[1]=='r'&&line[2]=='i'&&line[3]=='n'&&line[4]=='t'&&line[5]=='9'&&line[6]=='1'&&line[7]=='0'&&line[8]=='0'&&line[9]==' '){u32 ip;long n=-1;if(print_parse_ip(line+10,&ip))n=print_9100_job(ip,print_test_page());put(prompt_y,n>=0?"print9100: sent":"print9100: FAIL");prompt_y+=16;return;}
 if(line[0]=='f'&&line[1]=='e'&&line[2]=='t'&&line[3]=='c'&&line[4]=='h'&&line[5]==' '){const char*u=line+6;const char*sp=u;while(*sp&&*sp!=' ')sp++;static char url[136];static char path[56];u32 un=(u32)(sp-u);if(un>120)un=120;u32 uo=0;if(!(un>=4&&u[0]=='h'&&u[1]=='t'&&u[2]=='t'&&u[3]=='p')){const char*pre="http://";while(*pre)url[uo++]=*pre++;}for(u32 i=0;i<un;i++)url[uo++]=u[i];url[uo]=0;const char*nm=(*sp==' ')?sp+1:"";path[0]='/';u32 pn=1;while(nm[pn-1]&&pn<48){path[pn]=nm[pn-1];pn++;}path[pn]=0;static u8 fb[12288];long n=(pn>1)?net_http_get(url,(char*)fb,sizeof fb):-1;bool ok=false;if(n>=0){int fd=vfs_open(path,VFS_O_CREAT|VFS_O_WRONLY|VFS_O_TRUNC,0644);if(fd>=0){ok=vfs_write(fd,fb,(u64)n)==n;vfs_close(fd);}}if(ok){serial_text("[FETCH] ok ");serial_text(path);serial_text(" n=");serial_hex32((u32)n);serial_text("\r\n");put(prompt_y,"fetch: saved");}else{serial_text("[FETCH] FAIL\r\n");put(prompt_y,"fetch: FAIL");}prompt_y+=16;return;}
 if(eq(line,"tls0rtt on")){tls_set_early_data_enabled(true);serial_text("[TLS] 0rtt enabled\r\n");put(prompt_y,"tls0rtt: on");prompt_y+=16;return;}
 if(eq(line,"tls0rtt off")){tls_set_early_data_enabled(false);serial_text("[TLS] 0rtt disabled\r\n");put(prompt_y,"tls0rtt: off");prompt_y+=16;return;}
 if(eq(line,"tls tickets")){tls_tickets_dump();put(prompt_y,"tls tickets: listed");prompt_y+=16;return;}
 if(eq(line,"hsts")){hsts_dump();put(prompt_y,"hsts: listed");prompt_y+=16;return;}
 if(eq(line,"tls clear")){tls_tickets_clear();put(prompt_y,"tls clear: done");prompt_y+=16;return;}
 if(line[0]=='t'&&line[1]=='l'&&line[2]=='s'&&line[3]=='g'&&line[4]=='e'&&line[5]=='t'&&line[6]==' '){const char*p=line+7;static char host[64];static char rpath[64];u32 hn=0;while(*p&&*p!=' '&&hn<63)host[hn++]=*p++;host[hn]=0;while(*p==' ')p++;u32 port=0;while(*p>='0'&&*p<='9'){port=port*10+(u32)(*p-'0');p++;}while(*p==' ')p++;u32 rn=0;if(*p){while(*p&&rn<63)rpath[rn++]=*p++;}else rpath[rn++]='/';rpath[rn]=0;static char req[256];u32 q=0;const char*g="GET ";while(*g)req[q++]=*g++;for(u32 i=0;i<rn;i++)req[q++]=rpath[i];const char*h1=" HTTP/1.0\r\nHost: ";while(*h1)req[q++]=*h1++;for(u32 i=0;i<hn;i++)req[q++]=host[i];const char*h2="\r\nConnection: close\r\n\r\n";while(*h2)req[q++]=*h2++;req[q]=0;if(tls_early_data_enabled())tls_set_early_data((const u8*)req,q);const char*err=tls_connect(host,(u16)(port?port:443));if(err){serial_text("[TLSGET] fail ");serial_text(err);serial_text("\r\n");put(prompt_y,"tlsget: FAIL");prompt_y+=16;return;}static u8 rb[8192];u32 tot=0;bool wr_ok=true;if(!(tls_legacy_early_sent()&&tls_legacy_early_accepted())){if(tls_legacy_early_sent())serial_text("[TLS] 0rtt accepted=0 (replay as 1-RTT)\r\n");wr_ok=tls_write((const u8*)req,q)>=0;}else serial_text("[TLS] 0rtt accepted=1\r\n");if(wr_ok){int r;while(tot<sizeof(rb)-1&&(r=tls_read(rb+tot,sizeof(rb)-1-tot,300))>0)tot+=(u32)r;}tls_close();rb[tot]=0;serial_text("[TLSGET] ok bytes=");serial_hex32(tot);serial_text("\r\n");if(tot){serial_text("----- response -----\r\n");serial_text((const char*)rb);serial_text("\r\n--------------------\r\n");}put(prompt_y,tot?"tlsget: OK":"tlsget: empty");prompt_y+=16;return;}
 if(eq(line,"lxsetup")){int fd=vfs_open("/MUSL2.ELF",VFS_O_CREAT|VFS_O_WRONLY|VFS_O_TRUNC,0644);bool ok=false;if(fd>=0){u32 off=0;ok=true;while(off<lxmusl2_elf_len){u32 chunk=lxmusl2_elf_len-off;if(chunk>4096)chunk=4096;if(vfs_write(fd,lxmusl2_elf+off,chunk)!=(long)chunk){ok=false;break;}off+=chunk;}vfs_close(fd);}serial_text("[LX] setup MUSL2.ELF ");serial_text(ok?"ok":"FAIL");serial_text("\r\n");put(prompt_y,ok?"lxsetup: ok":"lxsetup: FAIL");prompt_y+=16;
 {int fd2=vfs_open("/BUSYBOX",VFS_O_CREAT|VFS_O_WRONLY|VFS_O_TRUNC,0644);bool ok2=false;if(fd2>=0){u32 off2=0;ok2=true;while(off2<busybox_elf_len){u32 chunk=busybox_elf_len-off2;if(chunk>4096)chunk=4096;if(vfs_write(fd2,busybox_elf+off2,chunk)!=(long)chunk){ok2=false;break;}off2+=chunk;}vfs_close(fd2);}serial_text("[LX] setup BUSYBOX ");serial_text(ok2?"ok":"FAIL");serial_text("\r\n");put(prompt_y,ok2?"lxsetup bb: ok":"lxsetup bb: FAIL");prompt_y+=16;}
 return;}
 if(line[0]=='l'&&line[1]=='x'&&line[2]=='r'&&line[3]=='u'&&line[4]=='n'&&line[5]==' '){const char*rest=line+6;static char full[192];u32 fn=0;while(rest[fn]&&fn<190){full[fn]=rest[fn];fn++;}full[fn]=0;char*sp2=full;while(*sp2&&*sp2!=' ')sp2++;static char apath[128];u32 an=0;if(full[0]!='/')apath[an++]='/';const char*q=full;while(*q&&*q!=' '&&an<120){apath[an++]=*q++;}apath[an]=0;int code=-1;int rc=process_run_linux_path(apath,full,&code);serial_text("[LX] runpath rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxrun: exit 0":"lxrun: failed");prompt_y+=16;return;}
 if(line[0]=='s'&&line[1]=='v'&&line[2]=='c'&&(line[3]==0||line[3]==' ')){static char sb[1024];const char*rest=line+3;while(*rest==' ')rest++;if(!*rest){svc_status_text(sb,sizeof sb);char*lp=sb;while(*lp){char*nl=lp;while(*nl&&*nl!='\n')nl++;char sv2=*nl;*nl=0;put(prompt_y,lp);prompt_y+=16;if(!sv2)break;*nl='\n';lp=nl+1;}}else{char verb[12];int vi=0;while(*rest&&*rest!=' '&&vi<11)verb[vi++]=*rest++;verb[vi]=0;while(*rest==' ')rest++;int rc2=svc_control(verb,rest);put(prompt_y,rc2==0?"svc: ok":(rc2==-1?"svc: no such service":"svc: bad verb"));prompt_y+=16;}return;}
 if(eq(line,"lxmusl")){int code=-1;int rc=process_run_linux(lxmusl_elf,lxmusl_elf_len,&code);serial_text("[LX] run rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxmusl: exit 0":"lxmusl: failed");prompt_y+=16;return;}
 if(eq(line,"lxhello")){int code=-1;int rc=process_run_linux(lxhello_elf,lxhello_elf_len,&code);serial_text("[LX] run rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxhello: exit 0":"lxhello: failed");prompt_y+=16;return;}
 if(eq(line,"lxsock")){int code=-1;int rc=process_run_linux(lxsock_elf,lxsock_elf_len,&code);serial_text("[LX] run rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxsock: exit 0":"lxsock: failed");prompt_y+=16;return;}
 if(eq(line,"lxclone")){int code=-1;int rc=process_run_linux(lxclone_elf,lxclone_elf_len,&code);serial_text("[LX] run rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxclone: exit 0":"lxclone: failed");prompt_y+=16;return;}
 if(eq(line,"lxmisc")){int code=-1;int rc=process_run_linux(lxmisc_elf,lxmisc_elf_len,&code);serial_text("[LX] run rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxmisc: exit 0":"lxmisc: failed");prompt_y+=16;return;}
 if(eq(line,"lxepoll")){int code=-1;int rc=process_run_linux(lxepoll_elf,lxepoll_elf_len,&code);serial_text("[LX] run rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxepoll: exit 0":"lxepoll: failed");prompt_y+=16;return;}
 if(eq(line,"lxsrv")){int code=-1;int rc=process_run_linux(lxsrv_elf,lxsrv_elf_len,&code);serial_text("[LX] run rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxsrv: exit 0":"lxsrv: failed");prompt_y+=16;return;}
 if(eq(line,"lxudpsrv")){int tid=process_spawn_linux(lxudpsrv_elf,lxudpsrv_elf_len,"lxudpsrv","lxudpsrv");serial_text("[LX] udpsrv tid=");serial_hex32((u32)tid);serial_text("\r\n");put(prompt_y,tid>=0?"lxudpsrv: spawned":"lxudpsrv: spawn failed");prompt_y+=16;return;}
 if(eq(line,"lxudp")||(line[0]=='l'&&line[1]=='x'&&line[2]=='u'&&line[3]=='d'&&line[4]=='p'&&line[5]==' ')){static char abuf[64];u32 an=0;const char*base="lxudp";while(*base&&an<60)abuf[an++]=*base++;if(line[5]==' '){const char*rest=line+6;abuf[an++]=' ';while(*rest&&an<62)abuf[an++]=*rest++;}abuf[an]=0;int code=-1;int rc=process_run_linux_args(lxudp_elf,lxudp_elf_len,abuf,&code);serial_text("[LX] run rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"lxudp: exit 0":"lxudp: failed");prompt_y+=16;return;}
 if(eq(line,"spawntest")){spawn_mask=0;u32 made=0;for(u32 i=0;i<20;i++){if(thread_create("spawn",spawn_worker,(void*)(uptr)i))made++;}for(u32 t=0;t<5000000u;t++){u32 c=0;for(u32 k=0;k<20;k++)if(spawn_mask&(1u<<k))c++;if(c>=made)break;__asm__ volatile("pause");}u32 done=0;for(u32 k=0;k<20;k++)if(spawn_mask&(1u<<k))done++;bool ok=(made==20&&done==made);serial_text("[SPAWNTEST] ");serial_text(ok?"PASS":"FAIL");serial_text(" made=");serial_hex32(made);serial_text(" done=");serial_hex32(done);serial_text(" threads=");serial_hex32(sched_thread_count());serial_text("\r\n");put(prompt_y,ok?"spawntest: PASS":"spawntest: FAIL");prompt_y+=16;return;}
 if(eq(line,"irqstat")){serial_text("[IRQSTAT] clock=");serial_text(hpet_clocksource_active()?"hpet":"apic");serial_text(" ticks=");serial_hex64(sched_ticks_count());serial_text(" hpet_irq=");serial_hex32(hpet_irq_count());serial_text(" nvme_irq=");serial_hex32(nvme_irq_count());serial_text(" gpu_irq=");serial_hex32(virtio_gpu_irq_count());serial_text("\r\n");put(prompt_y,"irqstat: see serial");prompt_y+=16;return;}
 if(eq(line,"jstest")){js_smoke();put(prompt_y,"jstest: see serial");prompt_y+=16;return;} if(eq(line,"rand")){u8 rb2[16];rng_bytes(rb2,16);serial_text("[RAND] ");for(int i=0;i<16;i++){char hb[3];hb[0]="0123456789ABCDEF"[rb2[i]>>4];hb[1]="0123456789ABCDEF"[rb2[i]&15];hb[2]=0;serial_text(hb);}serial_text("\r\n");put(prompt_y,"rand: see serial");prompt_y+=16;return;}
 if(eq(line,"clear")){console_clear(0x00101820);desktop_draw();prompt_y=30;put(prompt_y,LONGOS_NAME " " LONGOS_VERSION " Shell");prompt_y+=20;return;}
 if(eq(line,"ls")){for(u32 i=0;i<vfs_count();i++){const vfs_file_t*f=vfs_get(i);put(prompt_y,f->name);prompt_y+=16;}return;}
 if(eq(line,"pci")){char b[48];u32 n=pci_count();for(u32 i=0;i<n&&i<16;i++){const pci_device_t*d=pci_device(i);b[0]='P';b[1]='C';b[2]='I';b[3]=' ';b[4]='0';b[5]='x';b[6]='0'+(d->bus>>4);b[7]='0'+(d->bus&15);b[8]=':';b[9]='0'+d->dev;b[10]='.';b[11]='0'+d->func;b[12]=0;put(prompt_y,b);prompt_y+=12;}return;}
 if(eq(line,"dev")){u32 n=device_count();char b[32]="devices: ";u32 x=9;b[x++]='0'+(n/10);b[x++]='0'+(n%10);b[x]=0;put(prompt_y,b);prompt_y+=16;return;}
 if(eq(line,"nvme")){put(prompt_y,nvme_status());prompt_y+=16;return;} if(eq(line,"disk")){put(prompt_y,fs_is_disk()?"/ mounted from GPT/FAT32 disk":"/ is RAMFS");prompt_y+=16;return;} if(eq(line,"mem")){char b[96];u32 n=0;const char*s1="RAM total ";while(s1[n]){b[n]=s1[n];n++;}n+=u64dec(b+n,pmm_total_pages()>>8);const char*s2=" MB, free ";u32 i=0;while(s2[i])b[n++]=s2[i++];n+=u64dec(b+n,pmm_free_pages()>>8);const char*s3=" MB";i=0;while(s3[i])b[n++]=s3[i++];b[n]=0;put(prompt_y,b);prompt_y+=16;return;} if(eq(line,"fs")){put(prompt_y,fs_is_mounted()?fs_type():"none");prompt_y+=16;return;} if(eq(line,"df")){const fs_info_t*i=fs_info();put(prompt_y,i?"filesystem mounted":"no filesystem");prompt_y+=16;return;}
 if(eq(line,"storagetest")){static const char payload[]=LONGOS_NAME " " LONGOS_VERSION " NVMe WAL persistence\n";static char check[96];u64 got=0;int fd=vfs_open("/QEMU.TXT",VFS_O_CREAT|VFS_O_RDWR,0644);bool ok=fd>=0;if(ok){long n=vfs_write(fd,payload,sizeof(payload)-1);ok=n==(long)(sizeof(payload)-1);if(vfs_close(fd)!=0)ok=false;}if(ok){got=0;ok=fs_read_file("/QEMU.TXT",check,sizeof(check)-1,&got)&&got==sizeof(payload)-1;}if(ok){for(u32 i=0;i<sizeof(payload)-1;i++)if(check[i]!=payload[i])ok=false;}if(ok){put(prompt_y,"NVMe storage test: PASS");serial_text("[NVMe STORAGE TEST] PASS create/write/readback\r\n");}else{put(prompt_y,"NVMe storage test: FAIL");serial_text("[NVMe STORAGE TEST] FAIL create/write/readback\r\n");}prompt_y+=16;return;}
 if(eq(line,"sdtest")){static u8 b0[512];static u8 b1[512];static u8 b2[512];bool ok=false;u32 n=block_count();for(u32 i=0;i<n&&!ok;i++){block_device_t*d=(block_device_t*)block_get(i);if(!d||d->block_size!=512||!d->read)continue;if(!d->read(d,0,1,b0))continue;bool magic=b0[0]=='A'&&b0[1]=='L'&&b0[2]=='E'&&b0[3]=='X'&&b0[4]=='S'&&b0[5]=='D'&&b0[6]=='4'&&b0[7]=='2';if(!magic)continue;ok=d->read(d,100,1,b1);if(ok){for(u32 k=0;k<512;k++)if(b1[k]!=(u8)(k*7+3)){ok=false;break;}}if(ok&&d->write){for(u32 k=0;k<512;k++)b2[k]=(u8)(0xa5u^k);ok=d->write(d,200,1,b2)&&d->read(d,200,1,b1);if(ok){for(u32 k=0;k<512;k++)if(b1[k]!=(u8)(0xa5u^k)){ok=false;break;}}}}serial_text(ok?"[SDHCI TEST] PASS read/write/readback\r\n":"[SDHCI TEST] FAIL\r\n");put(prompt_y,ok?"SD card test: PASS":"SD card test: FAIL");prompt_y+=16;return;}
 if(eq(line,"exfattest")){bool ok=fs_is_exfat();serial_text("[EXFAT TEST] start\r\n");
  if(ok){static char b[64];u64 got=0;const char*exp="Hello, exFAT world!\n";ok=fs_read_file("/HELLO.TXT",b,63,&got)&&got==20;if(ok)for(u32 i=0;i<20;i++)if(b[i]!=exp[i])ok=false;serial_text(ok?"[EXFAT TEST] hello ok\r\n":"[EXFAT TEST] hello FAIL\r\n");}
  if(ok){static char b[64];u64 got=0;const char*exp="nested file inside DIR1\n";ok=fs_read_file("/DIR1/NESTED.TXT",b,63,&got)&&got==24;if(ok)for(u32 i=0;i<24;i++)if(b[i]!=exp[i])ok=false;serial_text(ok?"[EXFAT TEST] subdir ok\r\n":"[EXFAT TEST] subdir FAIL\r\n");}
  if(ok){static char b[64];u64 got=0;const char*exp="Chinese name file OK\n";ok=fs_read_file("/\xe4\xb8\xad\xe6\x96\x87\xe6\x96\x87\xe4\xbb\xb6.TXT",b,63,&got)&&got==21;if(ok)for(u32 i=0;i<21;i++)if(b[i]!=exp[i])ok=false;serial_text(ok?"[EXFAT TEST] utf8name ok\r\n":"[EXFAT TEST] utf8name FAIL\r\n");}
  if(ok){bool isd=true;u64 sz=0;ok=fs_path_info64("/BIG.BIN",&isd,&sz)&&!isd&&sz==(4294967296ULL+1048576ULL+123ULL);serial_text(ok?"[EXFAT TEST] bigsize ok\r\n":"[EXFAT TEST] bigsize FAIL\r\n");}
  if(ok){static const struct{ u64 off;const char*s;u32 n;} marks[]={{0,"ALEX-EXFAT-BIG-HEAD",19},{0x80000000ULL,"MID-2GIB-POINT",14},{4294967296ULL-16,"BOUNDARY>>4GiB<<",16},{4294967296ULL,"PAST4GIB",8},{4296015995ULL-20,"TAIL-END-OF-BIG-FILE",20}};static char b[64];for(u32 m=0;m<5&&ok;m++){u64 got=0;if(!fs_read_range("/BIG.BIN",marks[m].off,b,marks[m].n,&got)||got!=marks[m].n)ok=false;else for(u32 i=0;i<marks[m].n;i++)if(b[i]!=marks[m].s[i])ok=false;}serial_text(ok?"[EXFAT TEST] bigread ok\r\n":"[EXFAT TEST] bigread FAIL\r\n");}
  if(ok){bool isd=true;u64 sz=0;static char b[16];u64 got=0;ok=fs_path_info64("/BIG2.BIN",&isd,&sz)&&!isd&&sz==(1073741824ULL+7ULL);if(ok)ok=fs_read_range("/BIG2.BIN",0,b,9,&got)&&got==9;if(ok){const char*e="BIG2-HEAD";for(u32 i=0;i<9;i++)if(b[i]!=e[i])ok=false;}if(ok)ok=fs_read_range("/BIG2.BIN",1073741824ULL+7ULL-9,b,9,&got)&&got==9;if(ok){const char*e="BIG2-TAIL";for(u32 i=0;i<9;i++)if(b[i]!=e[i])ok=false;}serial_text(ok?"[EXFAT TEST] chainread ok\r\n":"[EXFAT TEST] chainread FAIL\r\n");}
  serial_text(ok?"[EXFAT TEST] PASS\r\n":"[EXFAT TEST] FAIL\r\n");put(prompt_y,ok?"exfat test: PASS":"exfat test: FAIL");prompt_y+=16;return;}
 if(eq(line,"exfatwalinit")){bool ok=fs_is_exfat()&&fs_exfat_provision_wal();serial_text(ok?"[EXFAT WAL] provisioned; volume writable\r\n":"[EXFAT WAL] provision FAIL\r\n");put(prompt_y,ok?"exfat wal: provisioned":"exfat wal: FAIL");prompt_y+=16;return;}
 if(eq(line,"exfatwtest")){bool ok=fs_is_exfat()&&fs_is_disk_writable();serial_text("[EXFATW TEST] start\r\n");
  if(ok){const char*p="exFAT write one\n";ok=fs_create_file("/W1.TXT",p,16);static char b[64];u64 got=0;if(ok)ok=fs_read_file("/W1.TXT",b,63,&got)&&got==16;if(ok)for(u32 i=0;i<16;i++)if(b[i]!=p[i])ok=false;serial_text(ok?"[EXFATW TEST] create ok\r\n":"[EXFATW TEST] create FAIL\r\n");}
  if(ok){ok=fs_create_file("/BIGW.BIN",0,0);static const struct{ u64 off;const char*s;u32 n;} marks[]={{0,"WHEAD",5},{0x80000000ULL,"WMID2G",6},{4294967296ULL-8,"WCROSS4G",8},{4294967296ULL+1048576ULL,"WTAILP",6}};for(u32 m=0;m<4&&ok;m++)ok=fs_write_range("/BIGW.BIN",marks[m].off,marks[m].s,marks[m].n);serial_text(ok?"[EXFATW TEST] bigwrite ok\r\n":"[EXFATW TEST] bigwrite FAIL\r\n");}
  if(ok){bool isd=true;u64 sz=0;ok=fs_path_info64("/BIGW.BIN",&isd,&sz)&&!isd&&sz==4296015878ULL;static const struct{ u64 off;const char*s;u32 n;} marks[]={{0,"WHEAD",5},{0x80000000ULL,"WMID2G",6},{4294967296ULL-8,"WCROSS4G",8},{4294967296ULL+1048576ULL,"WTAILP",6}};static char b[64];for(u32 m=0;m<4&&ok;m++){u64 got=0;if(!fs_read_range("/BIGW.BIN",marks[m].off,b,marks[m].n,&got)||got!=marks[m].n)ok=false;else for(u32 i=0;i<marks[m].n;i++)if(b[i]!=marks[m].s[i])ok=false;}if(ok){u64 got=0;static char z[32];ok=fs_read_range("/BIGW.BIN",0x40000000ULL,z,32,&got)&&got==32;if(ok)for(u32 i=0;i<32;i++)if(z[i])ok=false;}serial_text(ok?"[EXFATW TEST] bigread ok\r\n":"[EXFATW TEST] bigread FAIL\r\n");}
  if(ok){ok=fs_mkdir("/WDIR");const char*p="nested-w\n";if(ok)ok=fs_create_file("/WDIR/N.TXT",p,9);static char b[64];u64 got=0;if(ok)ok=fs_read_file("/WDIR/N.TXT",b,63,&got)&&got==9;if(ok)ok=fs_rename("/W1.TXT","/W2.TXT");if(ok)ok=fs_read_file("/W2.TXT",b,63,&got)&&got==16;if(ok)ok=fs_unlink("/W2.TXT");if(ok)ok=fs_unlink("/WDIR/N.TXT");if(ok)ok=fs_unlink("/WDIR");if(ok){bool isd;u64 sz;ok=!fs_path_info64("/W2.TXT",&isd,&sz);}serial_text(ok?"[EXFATW TEST] ops ok\r\n":"[EXFATW TEST] ops FAIL\r\n");}
  serial_text(ok?"[EXFATW TEST] PASS\r\n":"[EXFATW TEST] FAIL\r\n");put(prompt_y,ok?"exfat write test: PASS":"exfat write test: FAIL");prompt_y+=16;return;}
 if(eq(line,"exfatwverify")){bool ok=fs_is_exfat();serial_text("[EXFATW VERIFY] start\r\n");
  if(ok){bool isd=true;u64 sz=0;ok=fs_path_info64("/BIGW.BIN",&isd,&sz)&&!isd&&sz==4296015878ULL;static const struct{ u64 off;const char*s;u32 n;} marks[]={{0,"WHEAD",5},{0x80000000ULL,"WMID2G",6},{4294967296ULL-8,"WCROSS4G",8},{4294967296ULL+1048576ULL,"WTAILP",6}};static char b[64];for(u32 m=0;m<4&&ok;m++){u64 got=0;if(!fs_read_range("/BIGW.BIN",marks[m].off,b,marks[m].n,&got)||got!=marks[m].n)ok=false;else for(u32 i=0;i<marks[m].n;i++)if(b[i]!=marks[m].s[i])ok=false;}}
  serial_text(ok?"[EXFATW VERIFY] PASS\r\n":"[EXFATW VERIFY] FAIL\r\n");put(prompt_y,ok?"exfat write verify: PASS":"exfat write verify: FAIL");prompt_y+=16;return;}
 if(eq(line,"storageverify")){static const char payload[]=LONGOS_NAME " " LONGOS_VERSION " NVMe WAL persistence\n";static char check[96];u64 got=0;bool ok=fs_read_file("/QEMU.TXT",check,sizeof(check)-1,&got)&&got==sizeof(payload)-1;if(ok)for(u32 i=0;i<sizeof(payload)-1;i++)if(check[i]!=payload[i])ok=false;if(ok){put(prompt_y,"NVMe persistence verify: PASS");serial_text("[NVMe PERSISTENCE] PASS reboot readback\r\n");}else{put(prompt_y,"NVMe persistence verify: FAIL");serial_text("[NVMe PERSISTENCE] FAIL reboot readback\r\n");}prompt_y+=16;return;}
 if(eq(line,"storageoptest")){static const char payload[]="transactional directory operations\n";static char check[96];u64 got=0;int fd=-1;bool ok=vfs_mkdir("/QMDIR",0755)==0;if(ok){fd=vfs_open("/QMDIR/CHILD.TXT",VFS_O_CREAT|VFS_O_RDWR,0644);ok=fd>=0;}if(ok){ok=vfs_write(fd,payload,sizeof(payload)-1)==(long)(sizeof(payload)-1);if(vfs_close(fd)!=0)ok=false;}if(ok)ok=fs_read_file("/QMDIR/CHILD.TXT",check,sizeof(check)-1,&got)&&got==sizeof(payload)-1;if(ok)for(u32 i=0;i<sizeof(payload)-1;i++)if(check[i]!=payload[i])ok=false;if(ok)ok=vfs_unlink("/QMDIR/CHILD.TXT")==0;if(ok)ok=vfs_unlink("/QMDIR")==0;if(ok){put(prompt_y,"NVMe directory transaction test: PASS");serial_text("[NVMe DIRECTORY TEST] PASS mkdir/create/unlink/rmdir\r\n");}else{put(prompt_y,"NVMe directory transaction test: FAIL");serial_text("[NVMe DIRECTORY TEST] FAIL mkdir/create/unlink/rmdir\r\n");}prompt_y+=16;return;}
 if(line[0]=='n'&&line[1]=='o'&&line[2]=='t'&&line[3]=='i'&&line[4]=='f'&&line[5]=='y'&&line[6]==' '){extern void wm_notify(const char*);wm_notify(line+7);put(prompt_y,"notify: ok");prompt_y+=16;return;}
 if(line[0]=='v'&&line[1]=='o'&&line[2]=='l'&&(line[3]==' '||line[3]==0)){int v=audio_volume();if(line[3]==' '){v=0;for(const char*p=line+4;*p>='0'&&*p<='9';p++)v=v*10+(*p-'0');audio_set_volume(v);}char vb[24];int vn=0;const char*vs="volume: ";while(*vs)vb[vn++]=*vs++;int x=audio_volume();char tmp[8];int tn=0;if(!x)tmp[tn++]='0';while(x){tmp[tn++]='0'+x%10;x/=10;}while(tn)vb[vn++]=tmp[--tn];vb[vn]=0;put(prompt_y,vb);prompt_y+=16;return;}
 if(line[0]=='m'&&line[1]=='k'&&line[2]=='d'&&line[3]=='i'&&line[4]=='r'&&line[5]==' '){int r=vfs_mkdir(line+6,0755);put(prompt_y,r==0?"mkdir: OK":"mkdir: failed (WAL/name/space limit)");prompt_y+=16;return;}
 if(line[0]=='r'&&line[1]=='m'&&line[2]==' '){int r=vfs_unlink(line+3);put(prompt_y,r==0?"rm: OK":"rm: failed (must be empty if directory)");prompt_y+=16;return;}
 if(line[0]=='m'&&line[1]=='v'&&line[2]==' '){char*oldp=line+3;u32 k=0;while(oldp[k]&&oldp[k]!=' ')k++;if(!oldp[k]){put(prompt_y,"usage: mv <old-path> <new-path>");prompt_y+=16;return;}oldp[k]=0;int r=vfs_rename(oldp,oldp+k+1);put(prompt_y,r==0?"mv: OK (8.3, same directory)":"mv: failed (8.3, same directory, WAL)");prompt_y+=16;return;}
 if(line[0]=='t'&&line[1]=='o'&&line[2]=='u'&&line[3]=='c'&&line[4]=='h'&&line[5]==' '){int fd=vfs_open(line+6,VFS_O_CREAT|VFS_O_RDWR,0644);if(fd>=0)vfs_close(fd);put(prompt_y,fd>=0?"touch: OK":"touch: failed (8.3 name/WAL limit)");prompt_y+=16;return;}
 if(line[0]=='w'&&line[1]=='r'&&line[2]=='i'&&line[3]=='t'&&line[4]=='e'&&line[5]==' '){char *path=line+6;u32 k=0;while(path[k]&&path[k]!=' ')k++;if(!path[k]){put(prompt_y,"usage: write <path> <text>");prompt_y+=16;return;}path[k]=0;char *text=path+k+1;int fd=vfs_open(path,VFS_O_CREAT|VFS_O_TRUNC|VFS_O_WRONLY,0644);bool ok=fd>=0;if(ok){u32 n=0;while(text[n])n++;ok=vfs_write(fd,text,n)==(long)n;if(vfs_close(fd)!=0)ok=false;}put(prompt_y,ok?"write: OK":"write: failed (WAL/size/name limit)");prompt_y+=16;return;}
 if(eq(line,"reboot")){put(prompt_y,"rebooting...");prompt_y+=16;serial_text("[POWER] reboot\r\n");system_reboot();return;}
 if(eq(line,"poweroff")){put(prompt_y,"powering off...");prompt_y+=16;serial_text("[POWER] poweroff via ACPI S5\r\n");if(acpi_poweroff()){serial_text("[POWER] poweroff write accepted\r\n");}else{serial_text("[POWER] FAIL no ACPI S5 path\r\n");put(prompt_y,"poweroff: no ACPI S5 on this machine");prompt_y+=16;}for(;;)__asm__ volatile("hlt");}
 if(line[0]=='p'&&line[1]=='w'&&line[2]=='d'&&line[3]==0){put(prompt_y,vfs_getcwd());prompt_y+=16;return;}
 if(line[0]=='c'&&line[1]=='d'&&line[2]==' '){int r=vfs_chdir(line+3);put(prompt_y,r==0?vfs_getcwd():"cd: failed");prompt_y+=16;return;}
 if(line[0]=='s'&&line[1]=='y'&&line[2]=='n'&&line[3]=='c'&&line[4]==0){put(prompt_y,vfs_sync()==0?"sync: OK":"sync: failed");prompt_y+=16;return;}
 if(line[0]=='s'&&line[1]=='t'&&line[2]=='a'&&line[3]=='t'&&line[4]==' '){vfs_stat_t st;if(vfs_stat(line+5,&st)==0){put(prompt_y,st.is_dir?"directory":"regular file");prompt_y+=16;}else{put(prompt_y,"stat: not found");prompt_y+=16;}return;}
 if(line[0]=='o'&&line[1]=='p'&&line[2]=='e'&&line[3]=='n'&&line[4]==' '){int fd=vfs_open(line+5,VFS_O_RDONLY,0);static char b[32];b[0]='f';b[1]='d';b[2]='=';b[3]=fd>=0?'0'+(char)fd:'-';b[4]=0;put(prompt_y,b);prompt_y+=16;return;}
 if(line[0]=='c'&&line[1]=='l'&&line[2]=='o'&&line[3]=='s'&&line[4]=='e'&&line[5]==' '){int fd=line[6]-'0';put(prompt_y,vfs_close(fd)==0?"close: OK":"close: failed");prompt_y+=16;return;}
 if(line[0]=='e'&&line[1]=='c'&&line[2]=='h'&&line[3]=='o'&&line[4]==' '){put(prompt_y,line+5);prompt_y+=16;return;}
 if(line[0]=='c'&&line[1]=='a'&&line[2]=='t'&&line[3]==' '){static char buf[16384];u64 n=0;if(fs_read_file(line+4,buf,sizeof(buf)-1,&n)){buf[n]=0;put(prompt_y,buf);prompt_y+=32;}else{put(prompt_y,"cat: file not found or too large");prompt_y+=16;}return;}
 if(eq(line,"ps")){u32 cnt=sched_thread_count();for(u32 i=0;i<cnt;i++){char nm[12];u32 st=0;u64 sw=0;if(!sched_thread_info(i,nm,&st,&sw))continue;char b[64];u32 x=0;b[x++]=(char)('0'+i);b[x++]=' ';u32 k=0;while(nm[k]&&x<44)b[x++]=nm[k++];b[x++]=' ';b[x++]=st==1?'R':(st==2?'Z':'-');b[x++]=' ';x+=u64dec(b+x,sw);b[x]=0;put(prompt_y,b);prompt_y+=16;}put(prompt_y,"total switches:");prompt_y+=16;{char b[32];u32 x=u64dec(b,sched_switches());b[x]=0;put(prompt_y,b);prompt_y+=16;}return;}
 if(eq(line,"mkhello")||eq(line,"mkbin")){bool ok=true;{vfs_unlink("/HELLO.ELF");int fd=vfs_open("/HELLO.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,hello_elf,hello_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/BAD.ELF");int fd=vfs_open("/BAD.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,bad_elf,bad_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/SPIN.ELF");int fd=vfs_open("/SPIN.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,spin_elf,spin_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/CAT.ELF");int fd=vfs_open("/CAT.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,cat_elf,cat_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/BIG.ELF");int fd=vfs_open("/BIG.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,big_elf,big_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/UPPER.ELF");int fd=vfs_open("/UPPER.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,upper_elf,upper_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/GUI.ELF");int fd=vfs_open("/GUI.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,gui_elf,gui_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/ENVTEST.ELF");int fd=vfs_open("/ENVTEST.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,envtest_elf,envtest_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/SH.ELF");int fd=vfs_open("/SH.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,sh_elf,sh_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/APIQ.ELF");int fd=vfs_open("/APIQ.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,apiq_elf,apiq_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/MMAPQ.ELF");int fd=vfs_open("/MMAPQ.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,mmapq_elf,mmapq_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/SOCKQ.ELF");int fd=vfs_open("/SOCKQ.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,sockq_elf,sockq_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/GUIQ.ELF");int fd=vfs_open("/GUIQ.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,guiq_elf,guiq_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/THRQ.ELF");int fd=vfs_open("/THRQ.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,thrq_elf,thrq_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/NULLI.ELF");int fd=vfs_open("/NULLI.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,nulli_elf,nulli_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/DYNMAIN.ELF");int fd=vfs_open("/DYNMAIN.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,dynmain_elf,dynmain_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/LDALEXOS.ELF");int fd=vfs_open("/LDALEXOS.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,ldalexos_elf,ldalexos_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/LIBFOO.SO");int fd=vfs_open("/LIBFOO.SO",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,libfoo_so,libfoo_so_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/LIBBAR.SO");int fd=vfs_open("/LIBBAR.SO",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,libbar_so,libbar_so_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/LIBBAZ.SO");int fd=vfs_open("/LIBBAZ.SO",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,libbaz_so,libbaz_so_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/DYNPLAIN.ELF");int fd=vfs_open("/DYNPLAIN.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,dynplain_elf,dynplain_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/HELLODYN.ELF");int fd=vfs_open("/HELLODYN.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,hellodyn_elf,hellodyn_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/DYNMISS.ELF");int fd=vfs_open("/DYNMISS.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,dynmiss_elf,dynmiss_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/DYNBAD.ELF");int fd=vfs_open("/DYNBAD.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,dynbad_elf,dynbad_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/DYNDL.ELF");int fd=vfs_open("/DYNDL.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,dyndl_elf,dyndl_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/DYNRUN.ELF");int fd=vfs_open("/DYNRUN.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,dynrun_elf,dynrun_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();{vfs_unlink("/CALC.ELF");int fd=vfs_open("/CALC.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,calc_elf,calc_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/CLOCK2.ELF");int fd=vfs_open("/CLOCK2.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,clock2_elf,clock2_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/IMGVIEW.ELF");int fd=vfs_open("/IMGVIEW.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,imgview_elf,imgview_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/AUTHENTICATOR.ELF");int fd=vfs_open("/AUTHENTICATOR.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,authenticator_elf,authenticator_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/POWERSTAT.ELF");int fd=vfs_open("/POWERSTAT.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,powerstat_elf,powerstat_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/DISKUSAGE.ELF");int fd=vfs_open("/DISKUSAGE.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,diskusage_elf,diskusage_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/PASSKEYS.ELF");int fd=vfs_open("/PASSKEYS.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,passkeys_elf,passkeys_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/LOGS.ELF");int fd=vfs_open("/LOGS.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,logs_elf,logs_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/CHARMAP.ELF");int fd=vfs_open("/CHARMAP.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,charmap_elf,charmap_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/FONTVIEW.ELF");int fd=vfs_open("/FONTVIEW.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,fontview_elf,fontview_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/PAINT.ELF");int fd=vfs_open("/PAINT.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,paint_elf,paint_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/TEXTEDIT.ELF");int fd=vfs_open("/TEXTEDIT.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,textedit_elf,textedit_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}{vfs_unlink("/STARTUP.ELF");int fd=vfs_open("/STARTUP.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,startup_elf,startup_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/SOFTWARE.ELF");int fd=vfs_open("/SOFTWARE.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,software_elf,software_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/KEYBOARD.ELF");int fd=vfs_open("/KEYBOARD.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,keyboard_elf,keyboard_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/DRIVERS.ELF");int fd=vfs_open("/DRIVERS.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,drivers_elf,drivers_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/FIRMWARE.ELF");int fd=vfs_open("/FIRMWARE.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,firmware_elf,firmware_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/LANGUAGE.ELF");int fd=vfs_open("/LANGUAGE.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,language_elf,language_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/NETWORK.ELF");int fd=vfs_open("/NETWORK.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,network_elf,network_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}{vfs_unlink("/PDFVIEW.ELF");int fd=vfs_open("/PDFVIEW.ELF",VFS_O_CREAT|VFS_O_WRONLY,0644);if(fd<0)ok=false;else{if(!write_all(fd,pdfview_elf,pdfview_elf_len))ok=false;if(vfs_close(fd)!=0)ok=false;}vfs_sync();}}}put(prompt_y,ok?"mkbin: HELLO/BAD/SPIN/CAT/BIG/UPPER/GUI/ENVTEST/SH/APIQ/MMAPQ/SOCKQ/GUIQ/THRQ/CALC/CLOCK2/IMGVIEW/AUTHENTICATOR/POWERSTAT/DISKUSAGE/PASSKEYS/LOGS/CHARMAP/FONTVIEW/PAINT/TEXTEDIT/STARTUP/SOFTWARE/KEYBOARD/DRIVERS/FIRMWARE/LANGUAGE/NETWORK/PDFVIEW/NULLI/DYNMAIN/LDALEXOS .ELF + LIBFOO/LIBBAR/LIBBAZ .SO + DYNPLAIN/HELLODYN/DYNMISS/DYNBAD/DYNDL/DYNRUN written":"mkbin: failed (WAL/size limit)");prompt_y+=16;return;}
 if(line[0]=='r'&&line[1]=='u'&&line[2]=='n'&&line[3]==' '){static u8 rbuf[262144];u64 rn=0;char rp[64];{u32 i=0;while(line[4+i]&&line[4+i]!=' '&&i<63){rp[i]=line[4+i];i++;}rp[i]=0;}{const appreg_entry_t *re=run_lookup(rp);if(re&&eq(re->loader,"lx")){int code=-1;int rc=process_run_linux_path(re->entry,line+4,&code);serial_text("[APPREG] run-lx ");serial_text(re->name);serial_text(" rc=");serial_hex32((u32)rc);serial_text(" code=");serial_hex32((u32)code);serial_text("\r\n");put(prompt_y,(rc==0&&code==0)?"run: lx exit 0":"run: lx failed");prompt_y+=16;return;}}bool rok=fs_read_file(rp,(char*)rbuf,sizeof(rbuf),&rn);if(!rok){put(prompt_y,"run: file not found");prompt_y+=16;return;}int code=0;int rr=process_run_ex(rbuf,rn,line+4,&code);if(rr){char b[40];u32 x=0;const char*s="run: load error ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)(-(long)rr));b[x]=0;put(prompt_y,b);}else{char b[40];u32 x=0;const char*s="process exited, code ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)code);b[x]=0;put(prompt_y,b);}prompt_y+=16;return;}
 if(line[0]=='s'&&line[1]=='p'&&line[2]=='a'&&line[3]=='w'&&line[4]=='n'&&line[5]==' '){static u8 sbuf[262144];u64 sn=0;char spp[64];{u32 i=0;while(line[6+i]&&line[6+i]!=' '&&i<63){spp[i]=line[6+i];i++;}spp[i]=0;}if(!fs_read_file(spp,(char*)sbuf,sizeof(sbuf),&sn)){put(prompt_y,"spawn: file not found");prompt_y+=16;return;}int tid=process_spawn(sbuf,sn,line+6,line+6);if(tid<0){char b[40];u32 x=0;const char*s="spawn: load error ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)(-(long)tid));b[x]=0;put(prompt_y,b);}else{if(bg_n<8)bg_tids[bg_n++]=tid;char b[40];u32 x=0;const char*s="spawned tid ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)tid);b[x]=0;put(prompt_y,b);}prompt_y+=16;return;}
 if(eq(line,"ush")){if(ush_tid>=0){put(prompt_y,"ush: already running");prompt_y+=16;return;}if(spawn_ush()<0){put(prompt_y,"ush: spawn failed");prompt_y+=16;return;}wm_redraw();put(prompt_y,"user shell started - keyboard is theirs now ('exit' there returns)");prompt_y+=16;return;}
 if(eq(line,"install")){
  { char b[96];u32 x=0;const char*s="install image: ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,install_selfimg_size());const char*s2=" bytes in memory";u32 k=0;while(s2[k])b[x++]=s2[k++];b[x]=0;put(prompt_y,b);prompt_y+=16; }
  for(u32 i=0;i<install_disk_count();i++){ u32 id=0;u64 secs=0;bool sys=false; if(!install_disk_info(i,&id,&secs,&sys))continue;
   char b[96];u32 x=0;const char*s="disk ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,id);b[x++]=':';b[x++]=' ';x+=u64dec(b+x,secs/2048);const char*s2=" MiB";u32 k=0;while(s2[k])b[x++]=s2[k++];if(sys){const char*s3=" [system - cannot install]";k=0;while(s3[k])b[x++]=s3[k++];}b[x]=0;put(prompt_y,b);prompt_y+=16;
   serial_text("[INSTALL] disk id=");serial_hex32(id);serial_text(" sectors=");serial_hex64(secs);serial_text(sys?" system=1\r\n":" system=0\r\n"); }
  put(prompt_y,"usage: install <disk-id>  then  install <disk-id> confirm");prompt_y+=16;return;
 }
 if(line[0]=='i'&&line[1]=='n'&&line[2]=='s'&&line[3]=='t'&&line[4]=='a'&&line[5]=='l'&&line[6]=='l'&&line[7]==' '){
  u32 id=0,i=8;bool any=false;while(line[i]>='0'&&line[i]<='9'){id=id*10+(u32)(line[i]-'0');i++;any=true;}
  if(!any){put(prompt_y,"install: bad disk id");prompt_y+=16;return;}
  bool confirm=line[i]==' '&&line[i+1]=='c'&&line[i+2]=='o'&&line[i+3]=='n'&&line[i+4]=='f'&&line[i+5]=='i'&&line[i+6]=='r'&&line[i+7]=='m'&&!line[i+8];
  if(!confirm){
   if(id==fs_mounted_disk_id()){put(prompt_y,"install: that is the running system disk - refused");prompt_y+=16;return;}
   char b[110];u32 x=0;const char*s="install: ALL DATA ON DISK ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,id);const char*s2=" WILL BE ERASED. Confirm: install ";u32 k=0;while(s2[k])b[x++]=s2[k++];x+=u64dec(b+x,id);const char*s3=" confirm";k=0;while(s3[k])b[x++]=s3[k++];b[x]=0;put(prompt_y,b);prompt_y+=16;return;
  }
  put(prompt_y,"installing...");prompt_y+=16;
  u32 esp=0,data=0;const char*err=install_run(id,&esp,&data);
  if(err){ char b[128];u32 x=0;const char*s="install: FAIL - ";while(s[x]){b[x]=s[x];x++;}u32 k=0;while(err[k]&&x<120)b[x++]=err[k++];b[x]=0;put(prompt_y,b);prompt_y+=16;serial_text("[INSTALL] FAIL ");serial_text(err);serial_text("\r\n"); }
  else { char b[96];u32 x=0;const char*s="install: DONE - reboot from disk ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,id);b[x]=0;put(prompt_y,b);prompt_y+=16;serial_text("[INSTALL] PASS id=");serial_hex32(id);serial_text(" esp_sectors=");serial_hex32(esp);serial_text(" data_sectors=");serial_hex32(data);serial_text("\r\n"); }
  return;
 }
 if(eq(line,"update")){extern bool update_read_state(char*,char*,u32*);char cur='?',pend='?';u32 tr=0;
  if(update_read_state(&cur,&pend,&tr)){char b[64];u32 x=0;const char*s="update: cur=";while(s[x]){b[x]=s[x];x++;}b[x++]=cur;const char*s2=" pend=";u32 k=0;while(s2[k])b[x++]=s2[k++];b[x++]=pend;const char*s3=" tries=";k=0;while(s3[k])b[x++]=s3[k++];x+=u64dec(b+x,tr);b[x]=0;put(prompt_y,b);prompt_y+=16;serial_text("[UPDATE] status cur=");{char sb[2]={cur,0};serial_text(sb);}serial_text(" pend=");{char sb[2]={pend,0};serial_text(sb);}serial_text("\r\n");}
  else{put(prompt_y,"update: no slot state (not a slot install)");prompt_y+=16;serial_text("[UPDATE] status none\r\n");}
  put(prompt_y,"usage: update <base-url> | update cancel");prompt_y+=16;return;}
 if(line[0]=='u'&&line[1]=='p'&&line[2]=='d'&&line[3]=='a'&&line[4]=='t'&&line[5]=='e'&&line[6]==' '){
  extern const char* update_stage(const char*);extern bool update_cancel(void);
  const char* arg=line+7;
  if(eq(arg,"cancel")){bool ok=update_cancel();put(prompt_y,ok?"update: staged update cancelled":"update: cancel failed");prompt_y+=16;serial_text(ok?"[UPDATE] cancelled\r\n":"[UPDATE] cancel failed\r\n");return;}
  put(prompt_y,"update: fetching...");prompt_y+=16;
  const char* err=update_stage(arg);
  if(err){char b[128];u32 x=0;const char*s="update: FAIL - ";while(s[x]){b[x]=s[x];x++;}u32 k=0;while(err[k]&&x<120)b[x++]=err[k++];b[x]=0;put(prompt_y,b);prompt_y+=16;serial_text("[UPDATE] FAIL ");serial_text(err);serial_text("\r\n");}
  else{put(prompt_y,"update: staged - reboot to apply");prompt_y+=16;serial_text("[UPDATE] staged ok\r\n");}
  return;}
 if(eq(line,"pkg")){put(prompt_y,"usage: pkg update <base-url> | pkg list | pkg install <name> | pkg remove <name>");prompt_y+=16;serial_text("[PKG] usage\r\n");return;}
 if(line[0]=='p'&&line[1]=='k'&&line[2]=='g'&&line[3]==' '){
  extern const char* pkg_update(const char*);extern const char* pkg_list(void);extern const char* pkg_install(const char*);extern const char* pkg_remove(const char*);
  const char* arg=line+4;const char* err=0;bool done=true;
  if(line[4]=='u'&&line[5]=='p'&&line[6]=='d'&&line[7]=='a'&&line[8]=='t'&&line[9]=='e'&&line[10]==' '){put(prompt_y,"pkg: fetching index...");prompt_y+=16;err=pkg_update(arg+7);}
  else if(eq(arg,"list")){err=pkg_list();if(!err){put(prompt_y,"pkg: list on serial");prompt_y+=16;}}
  else if(line[4]=='i'&&line[5]=='n'&&line[6]=='s'&&line[7]=='t'&&line[8]=='a'&&line[9]=='l'&&line[10]=='l'&&line[11]==' '){put(prompt_y,"pkg: installing...");prompt_y+=16;err=pkg_install(arg+8);}
  else if(line[4]=='r'&&line[5]=='e'&&line[6]=='m'&&line[7]=='o'&&line[8]=='v'&&line[9]=='e'&&line[10]==' '){err=pkg_remove(arg+7);}
  else done=false;
  if(!done){put(prompt_y,"pkg: unknown subcommand");prompt_y+=16;serial_text("[PKG] FAIL unknown subcommand\r\n");return;}
  if(err){char b[128];u32 x=0;const char*s="pkg: FAIL - ";while(s[x]){b[x]=s[x];x++;}u32 k=0;while(err[k]&&x<120)b[x++]=err[k++];b[x]=0;put(prompt_y,b);prompt_y+=16;serial_text("[PKG] FAIL ");serial_text(err);serial_text("\r\n");}
  else{put(prompt_y,"pkg: OK");prompt_y+=16;}
  return;}
 if(eq(line,"smp")){extern u32 smp_cpu_count(void);extern u32 smp_online_count(void);extern volatile u64* smp_heart_slot(int);extern u32 smp_lapic_of(int);extern void sched_stats(u64*,u64*);extern u64 smp_ipi_sent(void);serial_text("[SMP] online=");serial_hex32(smp_online_count());serial_text(" of ");serial_hex32(smp_cpu_count());serial_text("\r\n");for(u32 i=0;i<smp_cpu_count();i++){char b[64];u32 x=0;const char*s="cpu ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,i);const char*s2=" lapic ";while(*s2)b[x++]=*s2++;x+=u64dec(b+x,smp_lapic_of((int)i));const char*s3=" heart ";while(*s3)b[x++]=*s3++;volatile u64* hs=smp_heart_slot((int)i);x+=u64dec(b+x,hs?*hs:0);b[x]=0;put(prompt_y,b);prompt_y+=16;serial_text("[SMP] cpu ");serial_hex32(i);serial_text(" heart=");serial_hex64(hs?*hs:0);serial_text("\r\n");}{u64 mg=0,sw=0;sched_stats(&mg,&sw);serial_text("[SMP] mig=");serial_hex64(mg);serial_text(" ipi=");serial_hex64(smp_ipi_sent());serial_text(" switches=");serial_hex64(sw);serial_text("\r\n");}return;}
 if(eq(line,"date")){int y,mo,d,h,mi,se;rtc_read(&y,&mo,&d,&h,&mi,&se);char b[40];u32 x=0;x+=u64dec(b+x,(u64)y);b[x++]='-';if(mo<10)b[x++]='0';x+=u64dec(b+x,(u64)mo);b[x++]='-';if(d<10)b[x++]='0';x+=u64dec(b+x,(u64)d);b[x++]=' ';if(h<10)b[x++]='0';x+=u64dec(b+x,(u64)h);b[x++]=':';if(mi<10)b[x++]='0';x+=u64dec(b+x,(u64)mi);b[x++]=':';if(se<10)b[x++]='0';x+=u64dec(b+x,(u64)se);b[x]=0;put(prompt_y,b);prompt_y+=16;return;}
 if(eq(line,"dns")){char b[64];char ips[16];net_format_ip(net_dns_server(),ips);u32 x=0;const char* s1="dns server: ";while(s1[x]){b[x]=s1[x];x++;}u32 k=0;while(ips[k])b[x++]=ips[k++];b[x]=0;put(prompt_y,b);prompt_y+=16;return;}
 if(line[0]=='d'&&line[1]=='n'&&line[2]=='s'&&line[3]==' '){u32 nv=0;if(net_parse_ip(line+4,&nv)){net_set_dns(nv);char b[64];char ips[16];net_format_ip(nv,ips);u32 x=0;const char* s1="dns server set: ";while(s1[x]){b[x]=s1[x];x++;}u32 k=0;while(ips[k])b[x++]=ips[k++];b[x]=0;put(prompt_y,b);}else put(prompt_y,"dns: bad address");prompt_y+=16;return;}
 if(eq(line,"net")){if(net_present()){char b[96];char ips[16];u32 x=0;const char* s1="net: up, ip ";while(s1[x]){b[x]=s1[x];x++;}net_format_ip(net_my_ip(),ips);u32 k=0;while(ips[k])b[x++]=ips[k++];const char* s2=" mask ";k=0;while(s2[k])b[x++]=s2[k++];net_format_ip(net_netmask(),ips);k=0;while(ips[k])b[x++]=ips[k++];b[x]=0;put(prompt_y,b);prompt_y+=16;x=0;const char* s3="gw ";while(s3[x]){b[x]=s3[x];x++;}net_format_ip(net_gateway(),ips);k=0;while(ips[k])b[x++]=ips[k++];const char* s4=" dns ";k=0;while(s4[k])b[x++]=s4[k++];net_format_ip(net_dns_server(),ips);k=0;while(ips[k])b[x++]=ips[k++];const char* s5=net_is_manual()?" (manual, /NET.CFG)":" (dhcp/auto)";k=0;while(s5[k])b[x++]=s5[k++];b[x]=0;put(prompt_y,b);}else put(prompt_y,"net: no NIC found");prompt_y+=16;return;}
 if(line[0]=='n'&&line[1]=='e'&&line[2]=='t'&&line[3]==' '&&line[4]=='s'&&line[5]=='e'&&line[6]=='t'&&line[7]==' '){u32 vals[4]={0,0,0,0};int nv=0;const char* p=line+8;while(*p&&nv<4){while(*p==' ')p++;if(!*p)break;char tok[20];u32 tn=0;while(*p&&*p!=' '&&tn<19)tok[tn++]=*p++;tok[tn]=0;if(!net_parse_ip(tok,&vals[nv])){nv=-1;break;}nv++;}if(nv>=3){net_set_ip(vals[0]);net_set_mask(vals[1]);net_set_gw(vals[2]);if(nv>=4)net_set_dns(vals[3]);if(net_cfg_save(vals[0],vals[1],vals[2],nv>=4?vals[3]:0))put(prompt_y,"net: manual config set + saved to /NET.CFG");else put(prompt_y,"net: set (save to /NET.CFG FAILED)");}else put(prompt_y,"net set: want: net set <ip> <mask> <gw> [dns]");prompt_y+=16;return;}
 /* s109 P7: per-interface IP + real-hw switching commands */
 if(line[0]=='n'&&line[1]=='e'&&line[2]=='t'&&line[3]=='d'&&line[4]=='e'&&line[5]=='v'&&line[6]==' '&&line[7]=='i'&&line[8]=='p'&&line[9]==' '){u32 idx=(u32)(line[10]-'0');u32 ip=0;if(line[10]>='0'&&line[10]<='9'&&line[11]==' '&&net_parse_ip(line+12,&ip)&&netdev_set_ip(idx,ip,NET_IP(255,255,255,0))){put(prompt_y,"netdev: interface ip set");}else put(prompt_y,"netdev ip: want: netdev ip <i> <ip>");prompt_y+=16;return;}
 if(eq(line,"watchdog off")){realhw_watchdog_arm(0);put(prompt_y,"watchdog off");prompt_y+=16;return;}
 if(line[0]=='w'&&line[1]=='a'&&line[2]=='t'&&line[3]=='c'&&line[4]=='h'&&line[5]=='d'&&line[6]=='o'&&line[7]=='g'&&line[8]==' '){u32 sec=0;const char*q=line+9;while(*q>='0'&&*q<='9'){sec=sec*10+(u32)(*q-'0');q++;}realhw_watchdog_arm(sec);put(prompt_y,"watchdog armed (reset to Ubuntu on expiry)");prompt_y+=16;return;}
 if(line[0]=='b'&&line[1]=='o'&&line[2]=='o'&&line[3]=='t'&&line[4]=='n'&&line[5]=='e'&&line[6]=='x'&&line[7]=='t'&&line[8]==' '){u32 n=0;const char*q=line+9;while(*q>='0'&&*q<='9'){n=n*10+(u32)(*q-'0');q++;}put(prompt_y,realhw_set_bootnext((u16)n)?"bootnext set":"bootnext FAIL");prompt_y+=16;return;}
 if(eq(line,"reboot-ubuntu")){put(prompt_y,"resetting (firmware fallback)");prompt_y+=16;realhw_reset();return;}
 if(line[0]=='n'&&line[1]=='e'&&line[2]=='t'&&line[3]=='d'&&line[4]=='e'&&line[5]=='v'&&line[6]==' '&&line[7]=='a'&&line[8]=='r'&&line[9]=='p'&&line[10]==' '){u32 idx=(u32)(line[11]-'0');u32 ip=0;if(line[11]>='0'&&line[11]<='9'&&line[12]==' '&&net_parse_ip(line+13,&ip)&&netdev_arp_probe(idx,ip)){put(prompt_y,"netdev: arp probe sent (see netdev)");}else put(prompt_y,"netdev arp: want: netdev arp <i> <ip>");prompt_y+=16;return;}
 if(eq(line,"prt")){u32 np=acpi_prt_count();if(!np){put(prompt_y,"prt: no _PRT entries");prompt_y+=16;return;}for(u32 i=0;i<np&&i<24;i++){const acpi_prt_entry_t*e=acpi_prt_entry(i);if(!e)continue;serial_text("[ACPI-PRT] dev=");serial_hex32(e->address>>16);serial_text(" func=");serial_hex32(e->address&0xFFFF);serial_text(" pin=");serial_hex32(e->pin);if(e->gsi_valid){serial_text(" gsi=");serial_hex32(e->gsi);}else{serial_text(" src=");serial_text(e->source);serial_text(" idx=");serial_hex32(e->source_index);}serial_text("\r\n");}char b[64];u32 x=0;const char*s1="prt entries: ";while(*s1)b[x++]=*s1++;x+=u64dec(b+x,np);b[x]=0;put(prompt_y,b);prompt_y+=16;return;}
 if(eq(line,"netdev")){u32 nd=netdev_count();if(!nd){put(prompt_y,"netdev: none registered");prompt_y+=16;return;}for(u32 i=0;i<nd;i++){const char*nm=0;u8 mc[6];bool pr=false;u64 txf=0,rxf=0;if(!netdev_info(i,&nm,mc,&pr,&txf,&rxf))continue;char b[128];u32 x=0;const char*s1="eth";while(*s1)b[x++]=*s1++;x+=u64dec(b+x,i);b[x++]=' ';const char*s2=nm?nm:"?";while(*s2&&x<100)b[x++]=*s2++;b[x++]=' ';const char*hx="0123456789abcdef";for(int k=0;k<6;k++){b[x++]=hx[mc[k]>>4];b[x++]=hx[mc[k]&15];if(k<5)b[x++]=':';}const char*s3=pr?" primary":"";while(*s3)b[x++]=*s3++;const char*s4=" tx=";while(*s4)b[x++]=*s4++;x+=u64dec(b+x,txf);const char*s5=" rx=";while(*s5)b[x++]=*s5++;x+=u64dec(b+x,rxf);b[x]=0;put(prompt_y,b);prompt_y+=16;serial_text("[NETDEV] eth");serial_hex32(i);serial_text(" ");serial_text(nm?nm:"?");serial_text(pr?" primary":"");serial_text(" tx=");serial_hex64(txf);serial_text(" rx=");serial_hex64(rxf);serial_text("\r\n");}return;}
 if(eq(line,"net dhcp")){net_cfg_clear();put(prompt_y,"net: back to DHCP (asking now...)");prompt_y+=16;net_dhcp_renew();put(prompt_y,"net: dhcp done (see net)");prompt_y+=16;return;}
 if(line[0]=='t'&&line[1]=='c'&&line[2]=='p'&&line[3]=='d'&&line[4]=='r'&&line[5]=='o'&&line[6]=='p'){
  /* o206: TCP fault injection (test-only): tcpdrop [rx|tx] <n> arms
     the drop counter, tcpdrop off clears both, bare tcpdrop prints
     the current counters (see serial [TCP] tcpdrop line). */
  if(eq(line,"tcpdrop off")){ net_tcp_drop_set(0,0); put(prompt_y,"tcpdrop: off"); prompt_y+=16; return; }
  if(eq(line,"tcpdrop")){ net_tcp_drop_set(-1,-1); put(prompt_y,"tcpdrop: see serial"); prompt_y+=16; return; }
  if(line[7]==' '){
   bool is_rx = line[8]=='r'&&line[9]=='x';
   bool is_tx = line[8]=='t'&&line[9]=='x';
   if((is_rx||is_tx) && line[10]==' '){
    int n=0; u32 i=11; while(line[i]>='0'&&line[i]<='9'){ n=n*10+(line[i]-'0'); i++; }
    if(i>11){ net_tcp_drop_set(is_rx?n:-1, is_tx?n:-1); put(prompt_y,"tcpdrop: armed (see serial)"); prompt_y+=16; return; }
   }
  }
  put(prompt_y,"tcpdrop: want: tcpdrop [rx|tx] <n> | off"); prompt_y+=16; return;
 }
 if(eq(line,"tcpcksum")){
  /* o222: RX TCP checksum drops so far (see serial [TCP] badcksum line).
   * o224: the IP-header and UDP counters report alongside. */
  net_tcp_badcksum_report(); net_ip_badcksum_report(); net_udp_badcksum_report(); put(prompt_y,"tcpcksum: see serial"); prompt_y+=16; return;
 }
 if(line[0]=='p'&&line[1]=='i'&&line[2]=='n'&&line[3]=='g'&&line[4]==' '){u32 dst=0;if(!net_present()){put(prompt_y,"ping: no NIC");prompt_y+=16;return;}if(!net_parse_ip(line+5,&dst)){put(prompt_y,"ping: bad address (want a.b.c.d)");prompt_y+=16;return;}put(prompt_y,"pinging... (see serial log)");prompt_y+=16;int n=net_ping(dst,4);char b[48];u32 x=0;const char* s1="ping: replies ";while(s1[x]){b[x]=s1[x];x++;}x+=u64dec(b+x,(u64)n);const char* s2="/4";u32 k=0;while(s2[k])b[x++]=s2[k++];b[x]=0;put(prompt_y,b);prompt_y+=16;return;}

 if(line[0]=='k'&&line[1]=='i'&&line[2]=='l'&&line[3]=='l'&&line[4]==' '){int tid=0;for(u32 i=5;line[i]>='0'&&line[i]<='9';i++)tid=tid*10+(line[i]-'0');put(prompt_y,sched_kill(tid,137)?"kill: signalled":"kill: no such thread");prompt_y+=16;return;}
 if(eq(line,"hwinfo")){hwinfo_dump_serial();char b[64];u32 x=0;const char*s="hwinfo: full inventory on serial, pci=";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)hwinfo_pci_count());b[x]=0;put(prompt_y,b);prompt_y+=16;return;}
 if(eq(line,"tpinfo")){touchpad_dump_serial();const char*t=touchpad_tpinfo_text();while(*t){char lb[192];u32 k=0;while(t[k]&&t[k]!='\n'&&k<190){lb[k]=t[k];k++;}lb[k]=0;put(prompt_y,lb);prompt_y+=16;t+=k+(t[k]=='\n'?1:0);}return;}
 if(eq(line,"hwprobe")){hwinfo_probe_dump_serial();const char*t=hwinfo_probe_text();while(*t){char lb[192];u32 k=0;while(t[k]&&t[k]!='\n'&&k<190){lb[k]=t[k];k++;}lb[k]=0;put(prompt_y,lb);prompt_y+=16;t+=k+(t[k]=='\n'?1:0);}return;}
 if(eq(line,"kbdstat")||eq(line,"kbdstat 0")){
#ifdef LONGOS_DIAG_INPUT
  extern volatile u32 diag_irq1,diag_ps2_bytes,diag_key_evts,diag_ps2_drop,diag_key_drop;
  if(line[8]=='0'){diag_irq1=0;diag_ps2_bytes=0;diag_key_evts=0;diag_ps2_drop=0;diag_key_drop=0;put(prompt_y,"kbdstat: counters cleared");prompt_y+=16;serial_text("[KBDSTAT] cleared\r\n");return;}
  {char b[160];u32 x=0;const char*s="kbd irq1=";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)diag_irq1);const char*s2=" ps2bytes=";u32 j=0;while(s2[j])b[x++]=s2[j++];x+=u64dec(b+x,(u64)diag_ps2_bytes);const char*s3=" keyev=";j=0;while(s3[j])b[x++]=s3[j++];x+=u64dec(b+x,(u64)diag_key_evts);const char*s4=" bdrop=";j=0;while(s4[j])b[x++]=s4[j++];x+=u64dec(b+x,(u64)diag_ps2_drop);const char*s5=" kdrop=";j=0;while(s5[j])b[x++]=s5[j++];x+=u64dec(b+x,(u64)diag_key_drop);b[x]=0;put(prompt_y,b);prompt_y+=16;serial_text("[KBDSTAT] irq1=");serial_hex32(diag_irq1);serial_text(" byt=");serial_hex32(diag_ps2_bytes);serial_text(" keyev=");serial_hex32(diag_key_evts);serial_text(" bdrop=");serial_hex32(diag_ps2_drop);serial_text(" kdrop=");serial_hex32(diag_key_drop);serial_text("\r\n");}
#else
  put(prompt_y,"kbdstat: counters unavailable (non-diag build)");prompt_y+=16;serial_text("[KBDSTAT] unavailable\r\n");
#endif
  return;}
 if(eq(line,"apps")){int n=appreg_count();for(int i=0;i<n;i++){const appreg_entry_t*e=appreg_get(i);char b[96];u32 x=0;const char*s=e->name;while(*s&&x<90)b[x++]=*s++;b[x++]=' ';b[x++]='-';b[x++]=' ';s=e->title;while(*s&&x<92)b[x++]=*s++;if(e->version[0]){b[x++]=' ';b[x++]='v';s=e->version;while(*s&&x<94)b[x++]=*s++;}b[x]=0;put(prompt_y,b);prompt_y+=16;}appreg_dump_serial();return;}
 if(line[0]=='a'&&line[1]=='p'&&line[2]=='p'&&line[3]=='r'&&line[4]=='e'&&line[5]=='g'&&line[6]==' '){const char*a=line+7;
  if(eq(a,"scan")){appreg_rescan();char b[48];u32 x=0;const char*s="appreg: scan done, apps=";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)appreg_count());b[x]=0;put(prompt_y,b);prompt_y+=16;return;}
  if(a[0]=='r'&&a[1]=='e'&&a[2]=='m'&&a[3]=='o'&&a[4]=='v'&&a[5]=='e'&&a[6]==' '){const char*err=appreg_remove(a+7);put(prompt_y,err?err:"appreg: removed");prompt_y+=16;serial_text("[APPREG] remove ");serial_text(a+7);serial_text(err?" -> FAIL ":" -> ok ");if(err)serial_text(err);serial_text("\r\n");return;}
  put(prompt_y,"usage: appreg scan | appreg remove <name>");prompt_y+=16;return;}
 if(line[0]=='g'&&line[1]=='u'&&line[2]=='i'&&line[3]==' '&&line[4]=='c'&&line[5]=='l'&&line[6]=='o'&&line[7]=='s'&&line[8]=='e'&&line[9]==' '){char msg[96];wm_close_app_by_name(line+10,msg,sizeof msg);put(prompt_y,msg);prompt_y+=16;serial_text("[WM] ");serial_text(msg);serial_text("\r\n");return;}
 if(eq(line,"gui")){wm_redraw();put(prompt_y,"gui: desktop redrawn");prompt_y+=16;return;}
 if(eq(line,"gui files")){wm_open_app(0);put(prompt_y,"gui: Files opened");prompt_y+=16;return;}
 if(eq(line,"gui system")){wm_open_app(1);put(prompt_y,"gui: System opened");prompt_y+=16;return;}
 if(eq(line,"gui help")){wm_open_app(2);put(prompt_y,"gui: Help opened");prompt_y+=16;return;}
 if(eq(line,"gui browser")||eq(line,"browser")){wm_open_app(3);put(prompt_y,"gui: Browser opened");prompt_y+=16;return;}
 if(eq(line,"gui store")||eq(line,"store")){wm_open_app(4);put(prompt_y,"gui: Store opened");prompt_y+=16;return;}
 if(eq(line,"gui term")){wm_open_app(7);put(prompt_y,"gui: Terminal opened");prompt_y+=16;return;}
 if(eq(line,"gui settings")){wm_open_app(6);put(prompt_y,"gui: Settings opened");prompt_y+=16;return;}
 if(eq(line,"gui ai")){wm_open_app(8);put(prompt_y,"gui: AI opened");prompt_y+=16;return;}
 if(eq(line,"edit")){wm_open_app(5);put(prompt_y,"gui: Editor opened");prompt_y+=16;return;}
 if(line[0]=='e'&&line[1]=='d'&&line[2]=='i'&&line[3]=='t'&&line[4]==' '){editor_set_path(line+5);wm_open_app(5);put(prompt_y,"gui: Editor opened file");prompt_y+=16;return;}
 if(eq(line,"cn")){static const char demo[]="Alex OS \xe4\xb8\xad\xe6\x96\x87\xe7\xa4\xba\xe4\xbe\x8b\n\xe6\xac\xa2\xe8\xbf\x8e\xe6\x9d\xa5\xe5\x88\xb0 Alex OS \xe5\x9b\xbe\xe5\xbd\xa2\xe6\xa1\x8c\xe9\x9d\xa2\xe3\x80\x82\n\xe5\xba\x8a\xe5\x89\x8d\xe6\x98\x8e\xe6\x9c\x88\xe5\x85\x89\xef\xbc\x8c\xe7\x96\x91\xe6\x98\xaf\xe5\x9c\xb0\xe4\xb8\x8a\xe9\x9c\x9c\xe3\x80\x82\n\xe4\xb8\xbe\xe5\xa4\xb4\xe6\x9c\x9b\xe6\x98\x8e\xe6\x9c\x88\xef\xbc\x8c\xe4\xbd\x8e\xe5\xa4\xb4\xe6\x80\x9d\xe6\x95\x85\xe4\xb9\xa1\xe3\x80\x82\n";bool dir;u32 sz;if(!fs_path_info("/CN.TXT",&dir,&sz))fs_create_file("/CN.TXT","",0);if(fs_write_file("/CN.TXT",demo,sizeof(demo)-1)){put(prompt_y,"cn: /CN.TXT written - try: edit /CN.TXT");serial_text("[CN] sample written\r\n");}else put(prompt_y,"cn: write failed");prompt_y+=16;return;}
 if(eq(line,"wait")){if(!bg_n){put(prompt_y,"wait: no background processes");prompt_y+=16;return;}for(u32 i=0;i<bg_n;i++){int code=0;if(process_wait(bg_tids[i],&code)==0){char b[48];u32 x=0;const char*s="tid ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)bg_tids[i]);const char*s2=" exited, code ";u32 y=0;while(s2[y]){b[x++]=s2[y];y++;}x+=u64dec(b+x,(u64)code);b[x]=0;put(prompt_y,b);prompt_y+=16;}}bg_n=0;return;}
 put(prompt_y,"command not found");prompt_y+=16;
}
static char asc(longos_keycode_t k,u8 m){bool sh=(m&0x22)!=0;char c=0;if(k>=KEY_A&&k<=KEY_Z){c='a'+(char)(k-KEY_A);if(sh)c-=32;}else if(k>=KEY_1&&k<=KEY_9){c=sh?"!@#$%^&*("[k-KEY_1]:'1'+(char)(k-KEY_1);}else if(k==KEY_0)c=sh?')':'0';else if(k==KEY_SPACE)c=' ';else if(k==KEY_MINUS)c=sh?'_':'-';else if(k==KEY_EQUAL)c=sh?'+':'=';else if(k==KEY_LBRACKET)c=sh?'{':'[';else if(k==KEY_RBRACKET)c=sh?'}':']';else if(k==KEY_BACKSLASH)c=sh?'|':'\\';else if(k==KEY_SEMICOLON)c=sh?':':';';else if(k==KEY_APOSTROPHE)c=sh?'\"':'\'';else if(k==KEY_GRAVE)c=sh?'~':'`';else if(k==KEY_COMMA)c=sh?'<':',';else if(k==KEY_DOT)c=sh?'>':'.';else if(k==KEY_SLASH)c=sh?'?':'/';return c;}
void shell_init(void){len=0;prompt_y=30;dirty=true;vfs_init();console_clear(0x00101820);desktop_draw();put(prompt_y,LONGOS_NAME " " LONGOS_VERSION " Shell");prompt_y+=20;put(prompt_y,"Type 'help' for commands.");prompt_y+=20;}
void shell_key(u8 code,u8 mods){longos_keycode_t k=(longos_keycode_t)code;{ime_svc_key_t ik;if(ime_svc_key(IME_CTX_TERM,code,mods,&ik)){for(int j=0;j<ik.nutf8&&len<MAXL-1;j++)line[len++]=ik.utf8[j];line[len]=0;dirty=true;return;}}if(k==KEY_BACKSPACE){if(len){u32 n=1;while(len-n>0&&n<3&&((u8)line[len-n]&0xC0)==0x80)n++;len-=n;line[len]=0;}dirty=true;return;}if(k==KEY_ENTER){put(prompt_y,"> ");console_text(40,prompt_y,line,0xffffff);prompt_y+=16;exec_cmd();len=0;line[0]=0;dirty=true;return;}char c=asc(k,mods);if(c&&len<MAXL-1){line[len++]=c;line[len]=0;dirty=true;}}
void shell_poll(void){
 {char pb2[16];int pn=ime_svc_take_pending(IME_CTX_TERM,pb2);   /* s93 click (kernel shell) */
  if(pn>0&&!shell_user_shell_running()){for(int j=0;j<pn&&len<MAXL-1;j++)line[len++]=pb2[j];line[len]=0;dirty=true;}}
 process_reap_detached();
 /* While the user shell owns the keyboard, watch for its exit: collect
    it, report, and take the console back. */
 if(ush_tid>=0&&sched_state_of(ush_tid)==2){
  int code=0; process_wait(ush_tid,&code);
  kbd_set_user_focus(false);
  wm_redraw();
  char b[48];u32 x=0;const char*s="ush exited, code ";while(s[x]){b[x]=s[x];x++;}x+=u64dec(b+x,(u64)code);b[x]=0;
  put(prompt_y,b);prompt_y+=16;
  ush_tid=-1; dirty=true;
 }
 if(!dirty)return; /* redraw command line in a fixed dev area */ put(prompt_y,"> ");console_text(40,prompt_y,line,0xffffff);console_text(40+len*8,prompt_y," ",0xffffff);dirty=false;}
