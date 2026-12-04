/* pkg.c - o100: Alex OS native package manager (v1, deliberately simple).
 *
 * A repo is a plain HTTP directory:
 *   <base>/INDEX.TXT   lines:  pkg <name> <ver> <file> <size> <sha256>
 *   <base>/<file>      an .apkg:
 *                        APKG1\n
 *                        file <abspath> <size> <sha256>\n   (1..n)
 *                        DATA\n
 *                        <raw file blobs concatenated, header order>
 * Install verifies the whole-package sha256, then each file's sha256,
 * writes files with fs_write_file (parents mkdir'ed), and records the
 * file list in /var/lib/pkg/<name>.list so remove can undo it exactly.
 * No dependency solving (v1 scope, per the 2026-10-31 decision);
 * Linux-program packages stay with the guest dpkg/apt (P3).
 */
#include "types.h"
#include "fs.h"
#include "serial.h"
#include "sha256.h"
#include "update.h"
#include "pkg.h"

#define PKG_DIR "/var/lib/pkg"
#define PKG_DL_CAP (4u * 1024u * 1024u)
#define PKG_IDX_CAP 65536u
#define PKG_MAX_FILES 32

static u8   pkg_dl[PKG_DL_CAP];
static char pkg_idx[PKG_IDX_CAP];
static char pkg_small[8192];

static u32 s_len(const char* s){ u32 n = 0; while(s[n]) n++; return n; }
static bool s_eq(const char* a, const char* b){ u32 i = 0; while(a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static bool s_eqn(const char* a, const char* b, u32 n){ for(u32 i = 0; i < n; i++) if(a[i] != b[i]) return false; return true; }
static u32 s_dec(char* b, u64 v){ char t[20]; u32 n = 0; if(!v) t[n++] = '0'; while(v){ t[n++] = (char)('0' + v % 10); v /= 10; } u32 o = 0; while(n) b[o++] = t[--n]; b[o] = 0; return o; }
static void ser_num(const char* tag, u64 v){ char b[24]; s_dec(b, v); serial_text(tag); serial_text(b); }

static bool sha_hex_of(const u8* buf, u64 len, char out[65]){
 sha256_ctx c; sha256_init(&c); sha256_update(&c, buf, len); u8 dig[32]; sha256_final(&c, dig);
 sha256_hex(dig, out); return true;
}
static bool sha_matches(const u8* buf, u64 len, const char* want65){
 char got[65]; sha_hex_of(buf, len, got);
 for(int i = 0; i < 64; i++) if(got[i] != want65[i]) return false; return true;
}

static void pkg_mkdirs(void){ fs_mkdir("/var"); fs_mkdir("/var/lib"); fs_mkdir(PKG_DIR); }
static void mkdir_parents(const char* path){
 char tmp[160]; u32 n = s_len(path); if(n >= sizeof(tmp)) return;
 for(u32 i = 0; i < n; i++) tmp[i] = path[i]; tmp[n] = 0;
 for(u32 i = 1; i < n; i++) if(tmp[i] == '/'){ tmp[i] = 0; fs_mkdir(tmp); tmp[i] = '/'; }
}

/* join base + "/" + leaf into out (cap), stripping base's trailing '/' */
static bool join_url(char* out, u32 cap, const char* base, const char* leaf){
 u32 o = 0; while(base[o] && o + 1 < cap){ out[o] = base[o]; o++; }
 while(o > 0 && out[o - 1] == '/') o--;
 if(o + 1 >= cap) return false; out[o++] = '/';
 u32 i = 0; while(leaf[i] && o + 1 < cap) out[o++] = leaf[i++];
 out[o] = 0; return o > 0;
}

/* ---- index line parsing: fields split by single spaces ---- */
/* returns pointer just past field idx (0-based) within line, or 0 */
static const char* field_ptr(const char* p, u32 idx){
 for(u32 f = 0; f < idx; f++){ while(*p && *p != ' ' && *p != '\n' && *p != '\r') p++; if(*p != ' ') return 0; p++; }
 return p;
}
static u32 field_len(const char* p){ u32 n = 0; while(p[n] && p[n] != ' ' && p[n] != '\n' && p[n] != '\r') n++; return n; }
static bool field_copy(char* out, u32 cap, const char* p, u32 idx){
 const char* f = field_ptr(p, idx); if(!f) return false; u32 n = field_len(f);
 if(n + 1 > cap) return false; for(u32 i = 0; i < n; i++) out[i] = f[i]; out[n] = 0; return true;
}
static bool field_u64(const char* p, u32 idx, u64* out){
 const char* f = field_ptr(p, idx); if(!f) return false; u32 n = field_len(f); if(!n) return false;
 u64 v = 0; for(u32 i = 0; i < n; i++){ if(f[i] < '0' || f[i] > '9') return false; v = v * 10 + (u64)(f[i] - '0'); }
 *out = v; return true;
}
/* find a "pkg <name> ..." line in the index text; returns line ptr or 0 */
static const char* idx_find(const char* idx, const char* name){
 u32 nl = s_len(name); const char* p = idx;
 while(*p){
  const char* eol = p; while(*eol && *eol != '\n') eol++;
  if(s_eqn(p, "pkg ", 4)){
   const char* f = field_ptr(p, 1);
   if(f && field_len(f) == nl && s_eqn(f, name, nl)) return p;
  }
  p = (*eol == '\n') ? eol + 1 : eol;
 }
 return 0;
}
static u32 idx_count(const char* idx){
 u32 n = 0; const char* p = idx;
 while(*p){ const char* eol = p; while(*eol && *eol != '\n') eol++; if(s_eqn(p, "pkg ", 4)) n++; p = (*eol == '\n') ? eol + 1 : eol; }
 return n;
}
static bool name_ok(const char* s){
 u32 n = s_len(s); if(!n || n > 31) return false;
 for(u32 i = 0; i < n; i++){ char c = s[i]; if(!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false; }
 return true;
}
static bool load_index(void){
 u64 n = 0; if(!fs_read_file(PKG_DIR "/INDEX", pkg_idx, PKG_IDX_CAP - 1, &n)) return false; pkg_idx[n] = 0; return true;
}
static bool load_repo(char* out, u32 cap){
 u64 n = 0; if(!fs_read_file(PKG_DIR "/REPO", pkg_small, sizeof(pkg_small) - 1, &n)) return false;
 if(n >= cap) return false; for(u64 i = 0; i < n; i++) out[i] = pkg_small[i]; out[n] = 0;
 while(n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) out[--n] = 0;
 return n > 0;
}

const char* pkg_update(const char* base_url){
 pkg_mkdirs();
 char url[192]; if(!join_url(url, sizeof(url), base_url, "INDEX.TXT")) return "bad base url";
 u64 len = 0;
 if(!http_get(url, pkg_dl, PKG_IDX_CAP - 1, &len)) return "index fetch failed";
 pkg_dl[len] = 0;
 if(!fs_write_file(PKG_DIR "/INDEX", pkg_dl, len)) return "index write failed";
 if(!fs_write_file(PKG_DIR "/REPO", base_url, s_len(base_url))) return "repo write failed";
 u32 n = idx_count((const char*)pkg_dl);
 serial_text("[PKG] update ok count="); { char b[16]; s_dec(b, n); serial_text(b); } serial_text("\r\n");
 return 0;
}

const char* pkg_list(void){
 if(!load_index()) return "no index (run 'pkg update <base-url>' first)";
 u32 n = 0; const char* p = pkg_idx;
 while(*p){
  const char* eol = p; while(*eol && *eol != '\n') eol++;
  if(s_eqn(p, "pkg ", 4)){
   char name[32], ver[32]; u64 size = 0;
   if(field_copy(name, sizeof(name), p, 1) && field_copy(ver, sizeof(ver), p, 2) && field_u64(p, 4, &size)){
    serial_text("[PKG] pkg "); serial_text(name); serial_text(" "); serial_text(ver); ser_num(" size=", size); serial_text("\r\n"); n++;
   }
  }
  p = (*eol == '\n') ? eol + 1 : eol;
 }
 serial_text("[PKG] list done count="); { char b[16]; s_dec(b, n); serial_text(b); } serial_text("\r\n");
 return 0;
}

const char* pkg_install(const char* name){
 if(!name_ok(name)) return "bad package name";
 if(!load_index()) return "no index (run 'pkg update <base-url>' first)";
 const char* line = idx_find(pkg_idx, name);
 if(!line) return "package not in index";
 char file[64], want_sha[65]; u64 want_size = 0;
 if(!field_copy(file, sizeof(file), line, 3) || !field_u64(line, 4, &want_size) || !field_copy(want_sha, sizeof(want_sha), line, 5)) return "index line malformed";
 if(!want_size || want_size > PKG_DL_CAP) return "package too large";
 char base[128]; if(!load_repo(base, sizeof(base))) return "no repo (run 'pkg update' first)";
 char url[224]; if(!join_url(url, sizeof(url), base, file)) return "url too long";
 u64 len = 0;
 if(!http_get(url, pkg_dl, PKG_DL_CAP, &len)) return "package fetch failed";
 if(len != want_size) return "size mismatch - package refused";
 if(!sha_matches(pkg_dl, len, want_sha)) return "sha256 mismatch - package refused";
 /* parse header */
 if(len < 6 || !s_eqn((const char*)pkg_dl, "APKG1\n", 6)) return "bad package magic";
 u64 pos = 6; u32 nf = 0;
 static char paths[PKG_MAX_FILES][160]; static u64 sizes[PKG_MAX_FILES]; static char shas[PKG_MAX_FILES][65];
 while(pos < len){
  u64 eol = pos; while(eol < len && pkg_dl[eol] != '\n') eol++;
  u64 ll = eol - pos;
  if(ll == 4 && s_eqn((const char*)pkg_dl + pos, "DATA", 4)){ pos = eol + 1; break; }
  if(ll < 6 || !s_eqn((const char*)pkg_dl + pos, "file ", 5)) return "bad package header";
  if(nf >= PKG_MAX_FILES) return "too many files";
  /* line text into a scratch copy for field parsing */
  static char lb[256]; if(ll >= sizeof(lb)) return "header line too long";
  for(u64 i = 0; i < ll; i++) lb[i] = (char)pkg_dl[pos + i]; lb[ll] = 0;
  if(!field_copy(paths[nf], 160, lb, 1) || !field_u64(lb, 2, &sizes[nf]) || !field_copy(shas[nf], 65, lb, 3)) return "bad file entry";
  if(paths[nf][0] != '/') return "file path not absolute";
  nf++; pos = eol + 1;
  if(eol >= len) return "package truncated (no DATA)";
 }
 if(!nf) return "empty package";
 /* verify + write files */
 u64 off = pos; static char listbuf[PKG_MAX_FILES * 164]; u32 lo = 0;
 for(u32 i = 0; i < nf; i++){
  if(off + sizes[i] > len) return "package truncated";
  if(!sha_matches(pkg_dl + off, sizes[i], shas[i])) return "file sha256 mismatch - package refused";
  off += sizes[i];
 }
 off = pos;
 for(u32 i = 0; i < nf; i++){
  mkdir_parents(paths[i]);
  if(!fs_write_file(paths[i], pkg_dl + off, sizes[i])) return "file write failed";
  off += sizes[i];
  u32 pl = s_len(paths[i]); for(u32 k = 0; k < pl; k++) listbuf[lo++] = paths[i][k]; listbuf[lo++] = '\n';
 }
 char lp[192]; { u32 o = 0; const char* pre = PKG_DIR "/"; while(pre[o]){ lp[o] = pre[o]; o++; } u32 i = 0; while(name[i]) lp[o++] = name[i++]; const char* suf = ".list"; i = 0; while(suf[i]) lp[o++] = suf[i++]; lp[o] = 0; }
 if(!fs_write_file(lp, listbuf, lo)) return "record write failed";
 serial_text("[PKG] installed "); serial_text(name); ser_num(" files=", nf); serial_text("\r\n");
 return 0;
}

const char* pkg_remove(const char* name){
 if(!name_ok(name)) return "bad package name";
 char lp[192]; { u32 o = 0; const char* pre = PKG_DIR "/"; while(pre[o]){ lp[o] = pre[o]; o++; } u32 i = 0; while(name[i]) lp[o++] = name[i++]; const char* suf = ".list"; i = 0; while(suf[i]) lp[o++] = suf[i++]; lp[o] = 0; }
 u64 n = 0; if(!fs_read_file(lp, pkg_small, sizeof(pkg_small) - 1, &n)) return "not installed";
 pkg_small[n] = 0;
 u32 cnt = 0; u64 i = 0;
 while(i < n){
  u64 j = i; while(j < n && pkg_small[j] != '\n') j++;
  if(j > i){ pkg_small[j] = 0; if(fs_unlink(pkg_small + i)) cnt++; }
  i = j + 1;
 }
 fs_unlink(lp);
 serial_text("[PKG] removed "); serial_text(name); ser_num(" files=", cnt); serial_text("\r\n");
 (void)s_eq;
 return 0;
}
