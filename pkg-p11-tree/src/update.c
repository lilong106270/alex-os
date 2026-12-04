#include "types.h"
#include "block.h"
#include "gpt.h"
#include "fat32.h"
#include "fs.h"
#include "net.h"
#include "serial.h"
#include "sha256.h"
#include "slotlayout.h"
#include "update.h"

/* o99: dual-slot online updater (kernel side).
   - efi_main learns the booted slot from slotboot's LoadOptions.
   - update_boot_commit() runs once after the system volume mounts:
     if STATE says the booted slot is the pending one, it becomes
     current and pend clears. A kernel that never gets here (crash,
     hang, or a NOCOMMIT test build) leaves pend set, and slotboot
     rolls back after 2 attempts.
   - update_stage(url): fetch <url>/UPDATE.TXT (size/sha256/ver),
     fetch <url>/KERNEL.EFI, verify, write the standby slot's data
     clusters on the system ESP, patch its ALEX dir size, set pend.
     FAT chains were pre-laid at full length by the formatters. */

char g_boot_slot = 0;

static bool streq_n(const char* a, const char* b, u32 n){ for(u32 i = 0; i < n; i++) if(a[i] != b[i]) return false; return true; }
static void cpy(char* d, const char* s, u32 n){ for(u32 i = 0; i < n; i++) d[i] = s[i]; }

/* ---------- ESP access on the running system disk ---------- */
static block_device_t esp_pd; static u32 esp_data_lba; static bool esp_ready;
static bool esp_try_disk(block_device_t* d){
 gpt_partition_t p; if(!gpt_find_nth(d, 0, &p)) return false;
 block_device_t pd; if(!gpt_make_partition_device(d, &p, &pd)) return false;
 fat32_info_t fi; if(!fat32_mount(&pd, &fi)) return false;
 /* prove it is a slot ESP: STATE must carry our magic */
 u8 probe[512]; u64 lba = (u64)fi.data_lba + (CL_STATE - 2);
 if(!pd.read(&pd, lba, 1, probe)) return false;
 if(!streq_n((const char*)probe, "ALEXOS-SLOT", 11)) return false;
 esp_pd = pd; esp_data_lba = fi.data_lba; return true;
}
static bool esp_open(void){
 if(esp_ready) return true;
 /* installed layout first: ESP is partition 0 of the system disk.
    Split test layout (separate boot/data disks) scans the rest. */
 u32 sysid = fs_mounted_disk_id();
 for(u32 pass = 0; pass < 2 && !esp_ready; pass++)
  for(u32 i = 0; i < block_count(); i++){
   block_device_t* d = (block_device_t*)block_get(i);
   if(!d) continue;
   if((pass == 0) != (d->id == sysid)) continue;
   if(esp_try_disk(d)){ esp_ready = true; break; }
  }
 return esp_ready;
}
static u64 clus_lba(u32 clus){ return (u64)esp_data_lba + (clus - 2); }
static u8 sec_buf[512];
static bool state_read_raw(char* out128){
 if(!esp_open()) return false;
 if(!esp_pd.read(&esp_pd, clus_lba(CL_STATE), 1, sec_buf)) return false;
 cpy(out128, (const char*)sec_buf, SLOT_STATE_LEN); return true;
}
static void state_parse(const char* b, char* cur, char* pend, u32* tries){
 *cur = 'A'; *pend = '-'; *tries = 0;
 for(u32 i = 0; i + 5 < SLOT_STATE_LEN; i++){
  if(streq_n(b + i, "cur=", 4)) *cur = b[i + 4];
  if(streq_n(b + i, "pend=", 5)) *pend = b[i + 5];
  if(streq_n(b + i, "tries=", 6)){ u32 v = 0, j = i + 6; while(j < SLOT_STATE_LEN && b[j] >= '0' && b[j] <= '9'){ v = v * 10 + (u32)(b[j] - '0'); j++; } *tries = v; }
 }
 if(*cur != 'A' && *cur != 'B') *cur = 'A';
 if(*pend != 'A' && *pend != 'B') *pend = '-';
 if(*pend == *cur) *pend = '-';
}
bool update_read_state(char* cur, char* pend, u32* tries){
 static char buf[SLOT_STATE_LEN];
 if(!state_read_raw(buf)) return false;
 state_parse(buf, cur, pend, tries); return true;
}
static bool state_write(char cur, char pend, u32 tries, char boot){
 if(!esp_open()) return false;
 for(u32 i = 0; i < 512; i++) sec_buf[i] = 0;
 char* o = (char*)sec_buf; u32 k = 0;
 const char* hdr = "ALEXOS-SLOT v1\n"; while(hdr[k]){ o[k] = hdr[k]; k++; }
 const char* l1 = "cur="; for(u32 i = 0; l1[i]; i++) o[k++] = l1[i]; o[k++] = cur; o[k++] = '\n';
 const char* l2 = "pend="; for(u32 i = 0; l2[i]; i++) o[k++] = l2[i]; o[k++] = pend; o[k++] = '\n';
 const char* l3 = "tries="; for(u32 i = 0; l3[i]; i++) o[k++] = l3[i];
 { char tmp[12]; int tn = 0; u32 v = tries; if(!v) tmp[tn++] = '0'; while(v){ tmp[tn++] = (char)('0' + v % 10); v /= 10; } while(tn) o[k++] = tmp[--tn]; }
 o[k++] = '\n';
 const char* l4 = "boot="; for(u32 i = 0; l4[i]; i++) o[k++] = l4[i]; o[k++] = boot; o[k++] = '\n';
 while(k < SLOT_STATE_LEN) o[k++] = ' ';
 if(!esp_pd.write(&esp_pd, clus_lba(CL_STATE), 1, sec_buf)) return false;
 if(esp_pd.flush) esp_pd.flush(esp_pd.ctx);
 return true;
}

void update_boot_commit(void){
#ifdef ALEXOS_NOCOMMIT
 serial_text("[UPDATE] commit disabled (test build)\r\n"); return;
#else
 if(!g_boot_slot) return;
 char cur, pend; u32 tries;
 if(!update_read_state(&cur, &pend, &tries)) { serial_text("[UPDATE] no slot state\r\n"); return; }
 if(pend == g_boot_slot){
  if(state_write(g_boot_slot, '-', 0, g_boot_slot)){ serial_text("[UPDATE] committed slot="); char b[2] = {g_boot_slot, 0}; serial_text(b); serial_text("\r\n"); }
  else serial_text("[UPDATE] commit write failed\r\n");
 } else if(pend != '-'){
  serial_text("[UPDATE] booted slot differs from pend; leaving state\r\n");
 }
#endif
}

bool update_cancel(void){
 char cur, pend; u32 tries;
 if(!update_read_state(&cur, &pend, &tries)) return false;
 if(pend == '-') return true;
 return state_write(cur, '-', 0, g_boot_slot ? g_boot_slot : cur);
}

/* ---------- plain HTTP GET (host may be a name or an IP literal) ---------- */
/* non-static since o100: pkg.c shares this fetcher. */
bool http_get(const char* url, u8* buf, u64 cap, u64* out_len){
 if(!streq_n(url, "http://", 7)) return false;
 const char* p = url + 7;
 char host[64]; u32 hi = 0; while(*p && *p != '/' && *p != ':' && hi < 63) host[hi++] = *p++; host[hi] = 0;
 u32 port = 80; if(*p == ':'){ p++; port = 0; while(*p >= '0' && *p <= '9'){ port = port * 10 + (u32)(*p - '0'); p++; } }
 if(*p != '/') return false;
 u32 ip = 0; if(!net_parse_ip(host, &ip) && !net_dns_resolve(host, &ip)) return false;
 int slot = net_tcp_slot_alloc(); if(slot < 0) return false;
 if(!net_tcp_conn_connect(slot, ip, (u16)port)){ net_tcp_slot_free(slot); return false; }
 char req[256]; u32 ro = 0;
 const char* r1 = "GET "; while(*r1) req[ro++] = *r1++;
 while(*p && ro < 200) req[ro++] = *p++;
 const char* r2 = " HTTP/1.0\r\nHost: x\r\n\r\n"; while(*r2) req[ro++] = *r2++; req[ro] = 0;
 net_tcp_conn_send(slot, (const u8*)req, ro);
 u64 got = 0; int stall = 0; u64 next_mark = 1048576;
 while(got < cap && stall < 40){
  int n = net_tcp_conn_read(slot, buf + got, (u32)(cap - got), 100);
  if(n <= 0){ stall++; continue; }
  got += (u64)n; stall = 0;
  if(got >= next_mark){ serial_text("[UPDATE] rx bytes="); serial_hex64(got); serial_text("\r\n"); next_mark += 1048576; }
  /* stop early once the header says the body is complete */
  if(got > 4){ for(u64 i = 0; i + 3 < got; i++) if(buf[i] == '\r' && buf[i+1] == '\n' && buf[i+2] == '\r' && buf[i+3] == '\n'){
   u64 cl = (u64)-1;
   for(u64 j = 0; j + 15 < i; j++) if(streq_n((const char*)buf + j, "Content-Length:", 15) || streq_n((const char*)buf + j, "content-length:", 15)){ u64 v = 0, k2 = j + 15; while(k2 < got && buf[k2] == ' ') k2++; while(k2 < got && buf[k2] >= '0' && buf[k2] <= '9'){ v = v * 10 + (u64)(buf[k2] - '0'); k2++; } cl = v; break; }
   if(cl != (u64)-1 && got >= i + 4 + cl){ got = i + 4 + cl; stall = 99; }
   break; } }
 }
 net_tcp_conn_close(slot); net_tcp_slot_free(slot);
 if(!got) return false;
 /* status must be 200 */
 if(got < 12 || buf[9] != '2') return false;
 for(u64 i = 0; i + 3 < got; i++) if(buf[i] == '\r' && buf[i+1] == '\n' && buf[i+2] == '\r' && buf[i+3] == '\n'){
  u64 body = i + 4, blen = got - body;
  for(u64 j = 0; j < blen; j++) buf[j] = buf[body + j];
  *out_len = blen; return true;
 }
 return false;
}

/* ---------- staging ---------- */
static u8 dl_buf[SELFIMG_CAP + 65536];
static char small_buf[1024];
static bool parse_kv_u64(const char* b, u64 n, const char* key, u64* out){
 u32 kl = 0; while(key[kl]) kl++;
 for(u64 i = 0; i + kl < n; i++) if(streq_n(b + i, key, kl) && b[i + kl] == '='){
  u64 v = 0, j = i + kl + 1; bool any = false;
  while(j < n && b[j] >= '0' && b[j] <= '9'){ v = v * 10 + (u64)(b[j] - '0'); j++; any = true; }
  if(any){ *out = v; return true; } return false;
 }
 return false;
}
static bool parse_kv_str(const char* b, u64 n, const char* key, char* out, u32 cap){
 u32 kl = 0; while(key[kl]) kl++;
 for(u64 i = 0; i + kl < n; i++) if(streq_n(b + i, key, kl) && b[i + kl] == '='){
  u64 j = i + kl + 1; u32 o = 0;
  while(j < n && b[j] != '\n' && b[j] != '\r' && o + 1 < cap) out[o++] = b[j++];
  out[o] = 0; return o > 0;
 }
 return false;
}

const char* update_stage(const char* base_url){
 if(!g_boot_slot) return "not booted via slotboot (no slots)";
 char cur, pend; u32 tries;
 if(!update_read_state(&cur, &pend, &tries)) return "slot state unreadable";
 if(pend != '-') return "an update is already staged (reboot or 'update cancel')";
 char url[160]; u32 uo = 0; while(base_url[uo] && uo < 140){ url[uo] = base_url[uo]; uo++; } url[uo] = 0;
 /* strip trailing slash */
 while(uo > 0 && url[uo - 1] == '/') url[--uo] = 0;
 const char* mf = "/UPDATE.TXT"; for(u32 i = 0; mf[i]; i++) url[uo++] = mf[i]; url[uo] = 0;
 u64 mlen = 0;
 if(!http_get(url, (u8*)small_buf, sizeof(small_buf) - 1, &mlen)) return "manifest fetch failed";
 small_buf[mlen] = 0;
 u64 want_size = 0; char want_sha[65]; char ver[32];
 if(!parse_kv_u64(small_buf, mlen, "size", &want_size) || !want_size || want_size > SELFIMG_CAP) return "manifest: bad size";
 if(!parse_kv_str(small_buf, mlen, "sha256", want_sha, sizeof(want_sha))) return "manifest: no sha256";
 if(!parse_kv_str(small_buf, mlen, "ver", ver, sizeof(ver))) ver[0] = 0;
 url[uo - 11] = 0;   /* back to base */
 const char* kf = "/KERNEL.EFI"; u32 uo2 = uo - 11; for(u32 i = 0; kf[i]; i++) url[uo2++] = kf[i]; url[uo2] = 0;
 u64 klen = 0;
 if(!http_get(url, dl_buf, sizeof(dl_buf), &klen)) return "kernel fetch failed";
 if(klen != want_size){ serial_text("[UPDATE] got="); serial_hex64(klen); serial_text(" want="); serial_hex64(want_size); serial_text("\r\n"); return "size mismatch"; }
 sha256_ctx c; sha256_init(&c); sha256_update(&c, dl_buf, klen); u8 dig[32]; sha256_final(&c, dig);
 char hex[65]; sha256_hex(dig, hex);
 for(int i = 0; i < 64; i++) if(hex[i] != want_sha[i]) return "sha256 mismatch - image refused";
 /* write the standby slot */
 if(!esp_open()) return "ESP open failed";
 char standby = (cur == 'A') ? 'B' : 'A';
 u32 first = (standby == 'A') ? CL_KA : CL_KB;
 u64 start = clus_lba(first);
 u64 done = 0;
 while(done < klen){
  u64 left = klen - done; u32 chunk = left > 65536 ? 65536 : (u32)left; u32 secs = (chunk + 511) / 512;
  if(!esp_pd.write(&esp_pd, start + done / 512, secs, dl_buf + done)) return "slot write failed";
  done += (u64)secs * 512;
 }
 /* patch the ALEX dir size field for that slot */
 if(!esp_pd.read(&esp_pd, clus_lba(CL_ALEX), 1, sec_buf)) return "dir read failed";
 /* entries: 0="." 1=".." 2=KA 3=KB 4=STATE, 32 bytes each */
 u32 eoff = (standby == 'A' ? 2 : 3) * 32 + 28;
 sec_buf[eoff] = (u8)klen; sec_buf[eoff + 1] = (u8)(klen >> 8); sec_buf[eoff + 2] = (u8)(klen >> 16); sec_buf[eoff + 3] = (u8)(klen >> 24);
 if(!esp_pd.write(&esp_pd, clus_lba(CL_ALEX), 1, sec_buf)) return "dir write failed";
 if(esp_pd.flush) esp_pd.flush(esp_pd.ctx);
 if(!state_write(cur, standby, 0, g_boot_slot)) return "state write failed";
 serial_text("[UPDATE] staged slot="); { char b[2] = {standby, 0}; serial_text(b); }
 serial_text(" ver="); serial_text(ver[0] ? ver : "?"); serial_text(" sha256 ok\r\n");
 return 0;
}
