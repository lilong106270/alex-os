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
 * writes files with pkg_put (write-or-create, parents mkdir'ed), and records the
 * file list in /var/lib/pkg/<name>.list so remove can undo it exactly.
 * No dependency solving (v1 scope, per the 2026-10-31 decision);
 * Linux-program packages stay with the guest dpkg/apt (P3).
 */
#include "types.h"
#include "fs.h"
#include "vfs.h"
#include "serial.h"
#include "sha256.h"
#include "update.h"
#include "appreg.h"   /* N8: registry write point (rescan) */
#include "pkg.h"

/* N9-supplement: signature verification is unified with the store
 * channel. store.c owns the publisher-key resolution (STORE_PUBKEY,
 * overridable by /PUBKEY.HEX) and the Ed25519 verify primitive;
 * the signature *policy* is the desktop's (sigpol in /SYS.CFG):
 * a present signature must verify, an absent one is refused iff
 * sigpol=1 - the exact semantics store.c applies to bare ELFs,
 * and the N1-frozen default (unsigned allowed) otherwise. */
extern bool store_verify_bytes(const u8* data, u64 len, const u8 sig[64]);
extern bool wm_sig_required(void);

#define PKG_DIR "/var/lib/pkg"
/* N9 limit review (2026-11-22): the download cap was 4 MiB and the
 * file-count cap 32, both sized for o100-era toy packages. Native apps
 * now ship fonts/resources/.so sets, so both were re-derived from the
 * implementation, not from appetite:
 *  - PKG_DL_CAP 16 MiB: the whole package is staged in the static
 *    pkg_dl buffer, so the cap is a .bss budget question. 16 MiB is
 *    the same per-file sanity cap the store channel already enforces
 *    (store.c PKG_MAX, streaming) and the kernel already carries an
 *    8 MiB static (g_selfimg); +12 MiB of .bss is the entire cost.
 *    http_get itself is cap-agnostic (streams into the caller buffer).
 *  - PKG_MAX_FILES 128: every per-file structure scales off this
 *    macro (paths/sizes/shas header tables and the .list staging
 *    buffer, ~50 KiB of statics total at 128). pkg_remove got a
 *    dedicated list buffer sized by the same formula - the shared
 *    8 KiB pkg_small would have silently truncated the file list
 *    past ~50 entries and orphaned the rest on remove.
 * Per-file writes go through pkg_put (create-empty + phased
 * overwrite), so no single file hits the WAL whole-file staging cap
 * regardless of these limits. */
#define PKG_DL_CAP (16u * 1024u * 1024u)
#define PKG_IDX_CAP 65536u
#define PKG_MAX_FILES 128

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

/* Write a whole file whether or not it exists yet. fat32 contract:
 * fs_write_file only overwrites an existing file (phased, any size),
 * fs_create_file only creates a new one and stages the whole file in
 * a single WAL transaction (WAL_MAX_SECTORS), so large files must be
 * created empty and then filled — the store.c idiom. */
static bool pkg_put(const char* path, const void* buf, u64 len){
 if(fs_write_file(path, buf, len)) return true;
 if(!fs_create_file(path, "", 0)) return false;
 return fs_write_file(path, buf, len);
}

const char* pkg_update(const char* base_url){
 pkg_mkdirs();
 char url[192]; if(!join_url(url, sizeof(url), base_url, "INDEX.TXT")) return "bad base url";
 u64 len = 0;
 if(!http_get(url, pkg_dl, PKG_IDX_CAP - 1, &len)) return "index fetch failed";
 pkg_dl[len] = 0;
 if(!pkg_put(PKG_DIR "/INDEX", pkg_dl, len)) return "index write failed";
 if(!pkg_put(PKG_DIR "/REPO", base_url, s_len(base_url))) return "repo write failed";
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

/* ---- shared install core (N9-supplement refactor) ----
 * The header tables live in statics shared by every install path;
 * installs are serialized by the syscall layer, as before. */
static char hdr_paths[PKG_MAX_FILES][160];
static u64  hdr_sizes[PKG_MAX_FILES];
static char hdr_shas[PKG_MAX_FILES][65];

/* Parse the APKG1 header of data[0..len). On success returns 0 and
 * sets *nf_out / *dataoff_out (offset of the first blob). */
static const char* hdr_scan(const u8* data, u64 len, u32* nf_out, u64* dataoff_out){
 if(len < 6 || !s_eqn((const char*)data, "APKG1\n", 6)) return "bad package magic";
 u64 pos = 6; u32 nf = 0;
 while(pos < len){
  u64 eol = pos; while(eol < len && data[eol] != '\n') eol++;
  u64 ll = eol - pos;
  if(ll == 4 && s_eqn((const char*)data + pos, "DATA", 4)){ pos = eol + 1; break; }
  if(ll < 6 || !s_eqn((const char*)data + pos, "file ", 5)) return "bad package header";
  if(nf >= PKG_MAX_FILES) return "too many files";
  static char lb[256]; if(ll >= sizeof(lb)) return "header line too long";
  for(u64 i = 0; i < ll; i++) lb[i] = (char)data[pos + i]; lb[ll] = 0;
  if(!field_copy(hdr_paths[nf], 160, lb, 1) || !field_u64(lb, 2, &hdr_sizes[nf]) || !field_copy(hdr_shas[nf], 65, lb, 3)) return "bad file entry";
  if(hdr_paths[nf][0] != '/') return "file path not absolute";
  nf++; pos = eol + 1;
  if(eol >= len) return "package truncated (no DATA)";
 }
 if(!nf) return "empty package";
 *nf_out = nf; *dataoff_out = pos;
 return 0;
}

static int hexv(char c){
 if(c >= '0' && c <= '9') return c - '0';
 if(c >= 'a' && c <= 'f') return c - 'a' + 10;
 if(c >= 'A' && c <= 'F') return c - 'A' + 10;
 return -1;
}
/* The unified signature gate. sighex is the optional 128-hex
 * Ed25519 signature over the whole package (index field 7 on the
 * pkg channel, catalog field on the store channel), or 0/"" when
 * the package is unsigned. Returns 0 when the install may proceed. */
static const char* check_pkg_sig(const u8* data, u64 len, const char* sighex, bool* had_sig){
 *had_sig = false;
 if(sighex && sighex[0]){
  if(s_len(sighex) != 128) return "signature field malformed - package refused";
  u8 sigb[64];
  for(int i = 0; i < 64; i++){
   int hi = hexv(sighex[2 * i]), lo = hexv(sighex[2 * i + 1]);
   if(hi < 0 || lo < 0) return "signature field malformed - package refused";
   sigb[i] = (u8)(hi * 16 + lo);
  }
  if(!store_verify_bytes(data, len, sigb)) return "ed25519 signature mismatch - package refused";
  *had_sig = true;
  return 0;
 }
 if(wm_sig_required()) return "unsigned package refused by signature policy";
 return 0;
}

/* Verify + write an in-memory package image for <name>. The caller
 * has already done transport-level checks (size / whole-package
 * sha256 against its index or catalog). */
static const char* install_data(const char* name, const u8* data, u64 len, const char* sighex){
 pkg_mkdirs();   /* the store channel reaches here without a prior
                  * pkg_update, which was the only mkdir caller */
 u32 nf = 0; u64 pos = 0;
 const char* err = hdr_scan(data, len, &nf, &pos);
 if(err) return err;
 bool had_sig = false;
 err = check_pkg_sig(data, len, sighex, &had_sig);
 if(err) return err;
 u64 off = pos; static char listbuf[PKG_MAX_FILES * 164]; u32 lo = 0;
 for(u32 i = 0; i < nf; i++){
  if(off + hdr_sizes[i] > len) return "package truncated";
  if(!sha_matches(data + off, hdr_sizes[i], hdr_shas[i])) return "file sha256 mismatch - package refused";
  off += hdr_sizes[i];
 }
 off = pos;
 for(u32 i = 0; i < nf; i++){
  mkdir_parents(hdr_paths[i]);
  if(!pkg_put(hdr_paths[i], data + off, hdr_sizes[i])) return "file write failed";
  off += hdr_sizes[i];
  u32 pl = s_len(hdr_paths[i]); for(u32 k = 0; k < pl; k++) listbuf[lo++] = hdr_paths[i][k]; listbuf[lo++] = '\n';
 }
 char lp[192]; { u32 o = 0; const char* pre = PKG_DIR "/"; while(pre[o]){ lp[o] = pre[o]; o++; } u32 i = 0; while(name[i]) lp[o++] = name[i++]; const char* suf = ".list"; i = 0; while(suf[i]) lp[o++] = suf[i++]; lp[o] = 0; }
 if(!pkg_put(lp, listbuf, lo)) return "record write failed";
 serial_text("[PKG] installed "); serial_text(name); ser_num(" files=", nf);
 serial_text(had_sig ? " sig=ok" : " sig=none"); serial_text("\r\n");
 appreg_rescan();   /* N8: a package shipping /APPS/<name>/MANIFEST.TXT registers itself here */
 return 0;
}

const char* pkg_install(const char* name){
 if(!name_ok(name)) return "bad package name";
 if(!load_index()) return "no index (run 'pkg update <base-url>' first)";
 const char* line = idx_find(pkg_idx, name);
 if(!line) return "package not in index";
 char file[64], want_sha[65]; u64 want_size = 0;
 if(!field_copy(file, sizeof(file), line, 3) || !field_u64(line, 4, &want_size) || !field_copy(want_sha, sizeof(want_sha), line, 5)) return "index line malformed";
 /* optional field 7 (index 6): Ed25519 signature over the package */
 char want_sig[129]; want_sig[0] = 0;
 if(field_ptr(line, 6) && field_len(field_ptr(line, 6)) > 0){
  if(!field_copy(want_sig, sizeof(want_sig), line, 6) || s_len(want_sig) != 128) return "index line malformed (sig)";
 }
 if(!want_size || want_size > PKG_DL_CAP) return "package too large";
 char base[128]; if(!load_repo(base, sizeof(base))) return "no repo (run 'pkg update' first)";
 char url[224]; if(!join_url(url, sizeof(url), base, file)) return "url too long";
 u64 len = 0;
 if(!http_get(url, pkg_dl, PKG_DL_CAP, &len)) return "package fetch failed";
 if(len != want_size) return "size mismatch - package refused";
 if(!sha_matches(pkg_dl, len, want_sha)) return "sha256 mismatch - package refused";
 return install_data(name, pkg_dl, len, want_sig[0] ? want_sig : 0);
}

/* Store-channel install (N9-supplement): fetch an .apkg straight
 * from a catalog URL - no repo index involved. shahex/sighex are
 * the catalog's optional integrity fields (0 when absent). The
 * package name is derived from the package itself: the name= line
 * of the /APPS/<seg>/MANIFEST.TXT it ships, which must match <seg>
 * (the same equality the registry enforces). On success the name
 * is copied to name_out. */
const char* pkg_install_url(const char* url, const char* shahex, const char* sighex, char* name_out, u32 name_cap){
 u64 len = 0;
 if(!http_get(url, pkg_dl, PKG_DL_CAP, &len)) return "package fetch failed";
 if(!len || len > PKG_DL_CAP) return "package too large";
 if(shahex && shahex[0] && !sha_matches(pkg_dl, len, shahex)) return "sha256 mismatch - package refused";
 u32 nf = 0; u64 pos = 0;
 const char* err = hdr_scan(pkg_dl, len, &nf, &pos);
 if(err) return err;
 /* locate the manifest blob and read its name= */
 char name[32]; name[0] = 0;
 u64 off = pos;
 for(u32 i = 0; i < nf; i++){
  const char* p = hdr_paths[i];
  if(s_len(p) > 20 && s_eqn(p, "/APPS/", 6)){
   const char* seg = p + 6;
   const char* slash = seg; while(*slash && *slash != '/') slash++;
   if(*slash && s_eq(slash + 1, "MANIFEST.TXT")){
    u32 seglen = (u32)(slash - seg);
    const u8* blob = pkg_dl + off;
    u64 bl = hdr_sizes[i];
    for(u64 s = 0; s < bl;){
     u64 e = s; while(e < bl && blob[e] != '\n') e++;
     if(e - s > 5 && s_eqn((const char*)blob + s, "name=", 5)){
      u64 vs = s + 5, ve = e;
      while(ve > vs && (blob[ve - 1] == '\r' || blob[ve - 1] == ' ')) ve--;
      if(ve - vs >= name_cap) return "package manifest name too long";
      for(u64 k = 0; k < ve - vs; k++) name[k] = (char)blob[vs + k];
      name[ve - vs] = 0;
      /* <seg> must equal name= case-insensitively (registry rule) */
      if(s_len(name) != seglen) return "package manifest name mismatch";
      for(u32 k = 0; k < seglen; k++){
       char a = name[k], b = seg[k];
       if(a >= 'A' && a <= 'Z') a += 32;
       if(b >= 'A' && b <= 'Z') b += 32;
       if(a != b) return "package manifest name mismatch";
      }
      break;
     }
     s = (e < bl) ? e + 1 : bl;
    }
   }
  }
  off += hdr_sizes[i];
 }
 if(!name[0]) return "package has no app manifest";
 if(!name_ok(name)) return "bad package name in manifest";
 const char* r = install_data(name, pkg_dl, len, sighex);
 if(r) return r;
 if(name_out){ u32 i = 0; while(name[i] && i + 1 < name_cap){ name_out[i] = name[i]; i++; } name_out[i] = 0; }
 return 0;
}

const char* pkg_remove(const char* name){
 if(!name_ok(name)) return "bad package name";
 char lp[192]; { u32 o = 0; const char* pre = PKG_DIR "/"; while(pre[o]){ lp[o] = pre[o]; o++; } u32 i = 0; while(name[i]) lp[o++] = name[i++]; const char* suf = ".list"; i = 0; while(suf[i]) lp[o++] = suf[i++]; lp[o] = 0; }
 static char listrd[PKG_MAX_FILES * 164];   /* N9: .list can reach PKG_MAX_FILES lines of <164 B */
 u64 n = 0; if(!fs_read_file(lp, listrd, sizeof(listrd) - 1, &n)) return "not installed";
 listrd[n] = 0;
 /* derive the app dir (/APPS/<seg>) from the first listed path
  * under it - the remove-clears-directory sweep below uses it */
 char appdir[128]; appdir[0] = 0;
 {
  u64 i2 = 0;
  while(i2 < n && !appdir[0]){
   u64 j = i2; while(j < n && listrd[j] != '\n') j++;
   if(j - i2 > 7 && s_eqn(listrd + i2, "/APPS/", 6)){
    u64 k = i2 + 6; while(k < j && listrd[k] != '/') k++;
    if(k < j && k - i2 < sizeof(appdir)){ for(u64 t = i2; t < k; t++) appdir[t - i2] = listrd[t]; appdir[k - i2] = 0; }
   }
   i2 = j + 1;
  }
 }
 u32 cnt = 0; u64 i = 0;
 while(i < n){
  u64 j = i; while(j < n && listrd[j] != '\n') j++;
  if(j > i){ listrd[j] = 0; if(fs_unlink(listrd + i)) cnt++; }
  i = j + 1;
 }
 /* N9-supplement (mainline ruling, from the N10 leftover): remove
  * also clears whatever the app created inside its own directory
  * at runtime (e.g. showcase's DATA.TXT) - uninstall means gone,
  * the same rule appreg_remove applies. Top-level files only;
  * files in subdirectories of the app dir remain a documented
  * residual, again exactly as in appreg_remove. */
 u32 extra = 0;
 if(appdir[0]){
  static char left[32][64]; int nl = 0;
  for(u32 idx = 0; idx < 64 && nl < 32; idx++){
   char nm[64]; u64 fsz = 0; bool d = false;
   if(!vfs_list(appdir, idx, nm, &fsz, &d, 0, 0)) break;
   if(d) continue;
   if((nm[0] == '.' && nm[1] == 0) || (nm[0] == '.' && nm[1] == '.' && nm[2] == 0)) continue;
   u32 t = 0; while(nm[t] && t < 63){ left[nl][t] = nm[t]; t++; } left[nl][t] = 0; nl++;
  }
  for(int t = 0; t < nl; t++){
   char p[192]; u32 o = 0; while(appdir[o]){ p[o] = appdir[o]; o++; } p[o++] = '/'; u32 k = 0; while(left[t][k] && o + 1 < sizeof(p)) p[o++] = left[t][k++]; p[o] = 0;
   if(fs_unlink(p)) extra++;
  }
  fs_unlink(appdir);   /* rmdir semantics where the fs supports it */
 }
 fs_unlink(lp);
 serial_text("[PKG] removed "); serial_text(name); ser_num(" files=", cnt); ser_num(" extra=", extra); serial_text("\r\n");
 appreg_rescan();   /* N8: removing the manifest deregisters the app */
 (void)s_eq;
 return 0;
}
