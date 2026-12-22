#include "ext2.h"
#include "serial.h"
#include "memory.h"

/* Two scratch block buffers (fs calls are serialized by the fs mutex):
 * xb1 for inode/directory/indirect reads, xb2 for the indirect level
 * under active use and for file data staging. Values needed across a
 * call that reuses a buffer are always extracted first. */
static u8 xb1[4096];
static u8 xb2[4096];
static u8 xib[4096];        /* double-indirect outer block staging (declared at top: map_block's triple branch needs it) */
static u8 xib2[4096];       /* o124: triple-indirect outer block staging */
static u8 xtb[4096];    /* o119: truncate/fsck private staging - never
                           clobbered by helpers (they use xb1/xb2/xib) */
static u8 xtb2[4096];
static u8 xbm[4096];    /* o119: fsck inode-walk bitmap - fsck_count_blocks
                           stages indirect blocks in xtb/xtb2, so a bitmap
                           being iterated must never live in either */

/* o90: small direct-mapped block cache. One NVMe command costs ~1.5s under
 * TCG, and a stat/open walks 4-5 blocks, so uncached metadata reads make
 * Go (thousands of stats) take hours. FS calls are serialized by the fs
 * mutex, so no locking is needed here. All ext2 block I/O goes through
 * rd_block/wr_block except sb_bump_free (sector I/O) and ext2_format,
 * which both invalidate/clear below, so a stale entry can never be read. */
#define XCACHE_N 512
typedef struct { u32 dev; u32 blk; u8 valid; u8 data[4096]; } xcache_ent_t;
static xcache_ent_t xcache[XCACHE_N];
static u32 xcache_idx(u32 dev, u32 blk){ return (blk * 2654435761u ^ dev * 40503u) & (XCACHE_N - 1); }
static void xcache_inval(u32 dev, u32 blk){
 xcache_ent_t* ent = &xcache[xcache_idx(dev, blk)];
 if(ent->valid && ent->dev == dev && ent->blk == blk) ent->valid = 0;
}
static void xcache_clear(void){ for(u32 i = 0; i < XCACHE_N; i++) xcache[i].valid = 0; }

static u16 rd16(const u8* p){ return (u16)(p[0] | (p[1] << 8)); }
static u32 rd32(const u8* p){ return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

static bool rd_block(block_device_t* d, const ext2_info_t* e, u32 blk, u8* buf){
 if(!d || !d->read || blk >= e->blocks_count) return false;
 u32 idx = xcache_idx(d->id, blk);
 xcache_ent_t* ent = &xcache[idx];
 if(ent->valid && ent->dev == d->id && ent->blk == blk){
  for(u32 i = 0; i < e->block_size; i++) buf[i] = ent->data[i];
  return true;
 }
 u32 secs = e->block_size / 512;
 u64 lba = (u64)blk * secs;
 if(lba + secs > d->block_count) return false;
 if(!d->read(d, lba, secs, buf)) return false;
 ent->dev = d->id; ent->blk = blk; ent->valid = 1;
 for(u32 i = 0; i < e->block_size; i++) ent->data[i] = buf[i];
 return true;
}

typedef struct { u16 mode; u64 size; u32 atime;   /* o124: 64-bit (i_size + i_size_high) */ u32 ctime; u32 mtime; u16 links; u32 blocks; u32 block[15]; u32 uid; u32 gid; } xino_t;   /* o104hunt: owner, parsed in read_inode (i_uid/i_gid + OS-dependent high halves at 120/122) */

/* o96: inode cache - a stat's walk re-reads every component's inode
 * (2 block reads each); under TCG each uncached block read costs a
 * polled NVMe round-trip, so repeat stats dominated o90's runtime.
 * Direct-mapped by inode number; flushed wholesale whenever a GDT or
 * inode-table block is written (metadata writes are rare). */
#define ICACHE_N 256
static xino_t icache[ICACHE_N];
static u32 icache_ino[ICACHE_N];
static block_device_t* icache_dev[ICACHE_N];
static void icache_flush(void){ for(int i = 0; i < ICACHE_N; i++) icache_ino[i] = 0; }

static bool read_inode(block_device_t* d, const ext2_info_t* e, u32 ino, xino_t* out){
 if(ino < 1 || ino > e->inodes_count) return false;
 { u32 slot = ino & (ICACHE_N - 1);
   if(icache_ino[slot] == ino && icache_dev[slot] == d){ *out = icache[slot]; return true; } }
 u32 grp = (ino - 1) / e->inodes_per_group;
 u32 idx = (ino - 1) % e->inodes_per_group;
 u32 gd_off = grp * 32;
 u32 gd_blk = e->gd_first_block + gd_off / e->block_size;
 if(!rd_block(d, e, gd_blk, xb1)) return false;
 u32 itable = rd32(xb1 + (gd_off % e->block_size) + 8);
 u64 byte_off = (u64)itable * e->block_size + (u64)idx * e->inode_size;
 if(!rd_block(d, e, (u32)(byte_off / e->block_size), xb1)) return false;
 const u8* p = xb1 + (byte_off % e->block_size);
 out->mode = rd16(p + 0);
 out->size = rd32(p + 4);
 if((out->mode & 0xF000) == 0x8000) out->size |= (u64)rd32(p + 108) << 32;   /* o124: i_size_high */
 out->atime = rd32(p + 8);
 out->ctime = rd32(p + 12);
 out->mtime = rd32(p + 16);
 out->links = rd16(p + 26);
 out->uid = (u32)rd16(p + 2) | ((u32)rd16(p + 120) << 16);   /* o104hunt */
 out->gid = (u32)rd16(p + 24) | ((u32)rd16(p + 122) << 16);
 out->blocks = rd32(p + 28);
 for(int i = 0; i < 15; i++) out->block[i] = rd32(p + 40 + i * 4);
 { u32 slot = ino & (ICACHE_N - 1); icache[slot] = *out; icache_ino[slot] = ino; icache_dev[slot] = d; }
 return true;
}

/* logical block -> physical block for a file inode; 0 = hole/absent. */
static u32 map_block(block_device_t* d, const ext2_info_t* e, const xino_t* in, u32 lbn){
 u32 ppb = e->block_size / 4;
 if(lbn < 12) return in->block[lbn];
 lbn -= 12;
 if(lbn < ppb){
  if(!in->block[12] || !rd_block(d, e, in->block[12], xb2)) return 0;
  return rd32(xb2 + lbn * 4);
 }
 lbn -= ppb;
 if(lbn < ppb * ppb){
  if(!in->block[13] || !rd_block(d, e, in->block[13], xb1)) return 0;
  u32 inner = rd32(xb1 + (lbn / ppb) * 4);
  if(!inner || !rd_block(d, e, inner, xb2)) return 0;
  return rd32(xb2 + (lbn % ppb) * 4);
 }
 lbn -= ppb * ppb;
 if(lbn < ppb * ppb * ppb){          /* o124: triple indirect */
  if(!in->block[14] || !rd_block(d, e, in->block[14], xib2)) return 0;
  u32 mid = rd32(xib2 + (lbn / (ppb * ppb)) * 4);
  if(!mid || !rd_block(d, e, mid, xib)) return 0;
  u32 leaf = rd32(xib + ((lbn / ppb) % ppb) * 4);
  if(!leaf || !rd_block(d, e, leaf, xb2)) return 0;
  return rd32(xb2 + (lbn % ppb) * 4);
 }
 return 0;
}

static bool name_eq(const u8* entry_name, u32 entry_len, const char* name, u32 len){
 if(entry_len != len) return false;
 for(u32 i = 0; i < len; i++) if(entry_name[i] != (u8)name[i]) return false;
 return true;
}

/* Find `name` in directory inode `dir_ino`. Returns the child inode
 * number, or 0 when absent/unreadable. */
static u32 dir_find(block_device_t* d, const ext2_info_t* e, u32 dir_ino, const char* name, u32 len){
 xino_t dir;
 if(!read_inode(d, e, dir_ino, &dir)) return 0;
 if((dir.mode & 0xF000) != 0x4000) return 0;
 u32 nblocks = (u32)(((u64)dir.size + e->block_size - 1) / e->block_size);
 for(u32 lb = 0; lb < nblocks; lb++){
  u32 pb = map_block(d, e, &dir, lb);
  if(!pb) continue;
  if(!rd_block(d, e, pb, xb1)) return 0;
  u32 off = 0;
  while(off + 8 <= e->block_size){
   const u8* en = xb1 + off;
   u32 cino = rd32(en + 0);
   u32 reclen = rd16(en + 4);
   u32 nlen = en[6];
   if(reclen < 8 || (reclen & 3)) break;
   if(cino && name_eq(en + 8, nlen, name, len)) return cino;
   off += reclen;
  }
 }
 return 0;
}

/* Read a symlink inode's target (fast links keep it inline in the
 * block-pointer area; slow links in their first data block). */
static bool link_target(block_device_t* d, const ext2_info_t* e, const xino_t* in, char* out, u32* outlen){
 u32 n = (u32)in->size;
 if(!n || n >= 1024) return false;   /* o228: was 128 - a slow symlink holds a full block */
 if(in->blocks == 0 && n < 60){
  const u8* b = (const u8*)in->block;
  for(u32 i = 0; i < n; i++) out[i] = (char)b[i];
 } else {
  u32 pb = map_block(d, e, in, 0);
  if(!pb || !rd_block(d, e, pb, xb1)) return false;
  for(u32 i = 0; i < n; i++) out[i] = (char)xb1[i];
 }
 out[n] = 0;
 *outlen = n;
 return true;
}

/* Walk an absolute path to its inode, following symlinks (the final
 * component only when follow_final). Relative targets resolve against
 * the textual path of the containing directory - the same textual
 * normalization the vfs layer above already applies. Depth-capped. */
/* o228: walk_f's substitution scratch lives in statics, not on the
 * stack: with PATH_MAX-sized pathbuf/prefix the frame was 14.8KB and
 * the deepest LX chain (dispatch + resolve + vfs_open_impl + walk)
 * outgrew the 64KB syscall stack. Safe because every walk entry
 * point is reached through the fs.c public wrappers, which hold the
 * recursive fs mutex (o104 hunt), and walk_f never re-enters. */
static char walk_np[5152];
static char walk_tgt[1025];
static int g_walk_err = 2;   /* o104hunt: why the last walk_f failed - 2 ENOENT, 20 ENOTDIR, 40 ELOOP (Linux errno values) */
static bool walk_f(block_device_t* d, const ext2_info_t* e, const char* path, bool follow_final, int depth, u32* ino_out, xino_t* out){
 if(!path || path[0] != '/') return false;
 if(depth > 40){ g_walk_err = 40; return false; }   /* o104hunt: Linux raises ELOOP at 40 nested links */
 /* o104hunt: symlink following is ITERATIVE (substitute + restart inside
  * this frame), not recursive. The recursive form kept prefix+np on the
  * stack per level, and a symlink 2-cycle (truncate03's testsymlink1 <->
  * testsymlink2) recursed all the way to the ELOOP cap and blew the
  * 16 KiB LX syscall stack into a #GP halt. One frame carries the walk. */
 char pathbuf[4097];   /* o228: was [1088] */
 { u32 i = 0; while(path[i] && i < sizeof(pathbuf) - 1){ pathbuf[i] = path[i]; i++; } if(path[i]){ g_walk_err = 36; return false; } pathbuf[i] = 0; }
 char prefix[4097];   /* o104hunt: was 160 - long loop paths (stat03 ELOOP, ~520 chars) overflowed it into a false ENOENT. o228: PATH_MAX */
 u32 cur; u32 plen; const char* p;
 restart:
 cur = 2;   /* root inode */
 if(!read_inode(d, e, cur, out)) return false;
 plen = 0;
 prefix[0] = 0;
 p = pathbuf;
 while(*p){
  while(*p == '/') p++;
  if(!*p) break;
  const char* s = p;
  while(*p && *p != '/') p++;
  u32 len = (u32)(p - s);
  if(len == 1 && s[0] == '.'){ /* stay */ }
  else if(len == 2 && s[0] == '.' && s[1] == '.'){
   /* o91: ".." is normalized away in the caller's original path, but a
      relative symlink target substituted mid-walk can introduce one
      (e.g. /lib/rustlib -> ../usr/lib/rustlib, the mirror Debian's
      merged-/usr layout relies on). Skipping it made the walk look up
      the next component in the wrong directory and the whole path
      ENOENT. Resolve it for real via the directory's own ".." entry
      and pop the textual prefix to match. */
   u32 nxt = dir_find(d, e, cur, "..", 2);
   if(!nxt) return false;
   xino_t cin;
   if(!read_inode(d, e, nxt, &cin)) return false;
   cur = nxt; *out = cin;
   while(plen > 0 && prefix[plen - 1] != '/') plen--;
   if(plen > 0) plen--;
   prefix[plen] = 0;
  }
  else {
   if((out->mode & 0xF000) != 0x4000){ g_walk_err = 20; return false; }   /* o104hunt: traversing INTO a non-directory (out holds the containing inode) is ENOTDIR, not ENOENT */
   u32 nxt = dir_find(d, e, cur, s, len);
   if(!nxt) return false;
   xino_t cin;
   if(!read_inode(d, e, nxt, &cin)) return false;
   bool last = true;
   for(const char* q = p; *q; q++) if(*q != '/'){ last = false; break; }
   if((cin.mode & 0xF000) == 0xA000 && (follow_final || !last)){
    char* tgt = walk_tgt;   /* o228: statics - see walk_np above */
    u32 tl = 0;
    if(!link_target(d, e, &cin, tgt, &tl)) return false;
    char* np = walk_np;   /* o104hunt: prefix + target + rest must fit long paths; o228: prefix 4096 + target 1024 + slack */
    u32 w = 0;
    if(tgt[0] == '/'){
     for(u32 i = 0; i < tl; i++) np[w++] = tgt[i];
    } else {
     for(u32 i = 0; i < plen; i++) np[w++] = prefix[i];
     np[w++] = '/';
     for(u32 i = 0; i < tl; i++) np[w++] = tgt[i];
    }
    for(const char* q = p; *q && w < sizeof(walk_np) - 4; q++) np[w++] = *q;   /* o228b: np is a char* alias of walk_np - sizeof(np) was 8, silently dropping the rest of every intermediate-symlink path (the K20+ eloop/readlink failures) */
    np[w] = 0;
    if(++depth > 40){ g_walk_err = 40; return false; }
    /* o228: the substituted path must fit pathbuf - the pre-o228 copy
     * was unbounded and a long prefix + target + rest overran the
     * frame. A result over PATH_MAX is ENAMETOOLONG, as on Linux. */
    if(w >= sizeof(pathbuf)){ g_walk_err = 36; return false; }
    { u32 i = 0; while(np[i]){ pathbuf[i] = np[i]; i++; } pathbuf[i] = 0; }
    goto restart;
   }
   cur = nxt;
   *out = cin;
   if(plen + 1 + len >= sizeof(prefix)) return false;
   prefix[plen++] = '/';
   for(u32 i = 0; i < len; i++) prefix[plen++] = s[i];
   prefix[plen] = 0;
  }
 }
 if(ino_out) *ino_out = cur;
 return true;
}
static bool walk(block_device_t* d, const ext2_info_t* e, const char* path, u32* ino_out, xino_t* out){
 g_walk_err = 2;
 return walk_f(d, e, path, true, 0, ino_out, out);
}
static bool walk_nofollow(block_device_t* d, const ext2_info_t* e, const char* path, u32* ino_out, xino_t* out){
 g_walk_err = 2;
 return walk_f(d, e, path, false, 0, ino_out, out);
}

bool ext2_mount(block_device_t* d, ext2_info_t* e){
 if(!d || !d->read || d->block_size != 512 || d->block_count < 8) return false;
 u8 sb[1024];
 if(!d->read(d, 2, 2, sb)) return false;          /* superblock at byte 1024 */
 if(sb[56] != 0x53 || sb[57] != 0xEF) return false;
 u32 log_bs = rd32(sb + 24);
 if(log_bs > 2) return false;                      /* block <= 4096 */
 e->block_size = 1024u << log_bs;
 e->blocks_count = rd32(sb + 4);
 e->inodes_count = rd32(sb + 0);
 e->blocks_per_group = rd32(sb + 32);
 e->inodes_per_group = rd32(sb + 40);
 if(!e->blocks_per_group || !e->inodes_per_group || !e->blocks_count || !e->inodes_count) return false;
 u32 rev = rd32(sb + 76);
 e->inode_size = (rev >= 1) ? rd16(sb + 88) : 128;
 if(e->inode_size != 128 && e->inode_size != 256) return false;
 e->groups = (e->blocks_count + e->blocks_per_group - 1) / e->blocks_per_group;
 e->gd_first_block = (e->block_size == 1024) ? 2 : 1;
 e->first_ino = (rev >= 1) ? rd32(sb + 84) : 11;
 if(e->first_ino < 1) e->first_ino = 11;
 e->incompat = rd32(sb + 96);                          /* o130: s_feature_incompat is at 96; 100 is s_feature_ro_compat (was misread, see format writer) */
 return true;
}

bool ext2_path_info(block_device_t* d, const ext2_info_t* e, const char* path, bool* isdir, u64* size){
 xino_t in;
 if(!walk(d, e, path, 0, &in)) return false;
 if(isdir) *isdir = (in.mode & 0xF000) == 0x4000;
 if(size) *size = in.size;
 return true;
}

bool ext2_path_attr(block_device_t* d, const ext2_info_t* e, const char* path, u8* attr){
 bool isdir = false;
 if(!ext2_path_info(d, e, path, &isdir, 0)) return false;
 if(attr) *attr = isdir ? 0x10 : 0x20;
 return true;
}

bool ext2_read_range(block_device_t* d, const ext2_info_t* e, const char* path, u64 off, void* buf, u64 len, u64* outn){
 if(outn) *outn = 0;
 xino_t in;
 if(!walk(d, e, path, 0, &in)) return false;
 if((in.mode & 0xF000) != 0x8000) return false;   /* regular files only */
 if(off >= in.size) return true;
 u64 avail = in.size - off;
 u64 want = len < avail ? len : avail;
 u64 done = 0;
 u8* dst = (u8*)buf;
 while(done < want){
  u64 pos = off + done;
  u32 lbn = (u32)(pos / e->block_size);
  u32 boff = (u32)(pos % e->block_size);
  u32 pb = map_block(d, e, &in, lbn);
  if(!pb){ /* hole reads as zeros */ }
  else if(!rd_block(d, e, pb, xb2)) return false;
  u32 chunk = e->block_size - boff;
  if(chunk > want - done) chunk = (u32)(want - done);
  for(u32 i = 0; i < chunk; i++) dst[done + i] = pb ? xb2[boff + i] : 0;
  done += chunk;
 }
 if(outn) *outn = done;
 return true;
}

bool ext2_read_file(block_device_t* d, const ext2_info_t* e, const char* path, void* buf, u64 cap, u64* outn){
 u64 sz = 0;
 if(!ext2_path_info(d, e, path, 0, &sz)) return false;
 u64 got = 0;
 if(!ext2_read_range(d, e, path, 0, buf, cap, &got)) return false;
 if(outn) *outn = got;
 return got == sz;   /* same contract as fat32_read_file: true only when fully read */
}

static bool list_entry(block_device_t* d, const ext2_info_t* e, const char* path, u32 idx, fat32_dirent_t* out, u32* count_out){
 xino_t dir;
 if(!walk(d, e, path, 0, &dir)) return false;
 if((dir.mode & 0xF000) != 0x4000) return false;
 u32 nblocks = (u32)(((u64)dir.size + e->block_size - 1) / e->block_size);
 u32 seen = 0;
 for(u32 lb = 0; lb < nblocks; lb++){
  u32 pb = map_block(d, e, &dir, lb);
  if(!pb) continue;
  if(!rd_block(d, e, pb, xb1)) return false;
  u32 off = 0;
  while(off + 8 <= e->block_size){
   const u8* en = xb1 + off;
   u32 cino = rd32(en + 0);
   u32 reclen = rd16(en + 4);
   u32 nlen = en[6];
   if(reclen < 8 || (reclen & 3)) break;
   off += reclen;
   if(!cino || nlen == 0 || nlen > 127) continue;
   if(nlen == 1 && en[8] == '.') continue;
   if(nlen == 2 && en[8] == '.' && en[9] == '.') continue;
   if(count_out){ seen++; continue; }
   if(seen == idx){
    for(u32 i = 0; i < nlen; i++) out->name[i] = (char)en[8 + i];
    out->name[nlen] = 0;
    xino_t child;
    out->size = 0; out->attr = 0x20; out->ino = cino;
    if(read_inode(d, e, cino, &child)){
     out->size = child.size > 0xFFFFFFFFu ? 0xFFFFFFFFu : child.size;
     u32 t = child.mode & 0xF000;
     out->attr = t == 0x4000 ? 0x10 : (t == 0xA000 ? 0xA0 : 0x20);
    }
    return true;
   }
   seen++;
  }
 }
 if(count_out) *count_out = seen;
 return false;
}

/* o96: single-pass directory scan (getdents64 fast path). list_entry
 * answers ONE index per call after a full path walk + scan from block
 * 0 + read_inode, so enumerating an n-entry dir costs O(n^2) walks -
 * the 630-entry GOROOT/src/runtime took >300s and go list drowned in
 * it. Here the dir is walked once and its blocks scanned once; emit()
 * is called for every entry with idx >= skip and returns false to
 * stop early. Returns true iff the scan reached the end of the dir. */
bool ext2_list_scan(block_device_t* d, const ext2_info_t* e, const char* path, u32 skip,
                    void* ctx, bool (*emit)(void* ctx, const fat32_dirent_t* ent, u32 idx)){
 xino_t dir;
 if(!walk(d, e, path, 0, &dir)) return false;
 if((dir.mode & 0xF000) != 0x4000) return false;
 u32 nblocks = (u32)(((u64)dir.size + e->block_size - 1) / e->block_size);
 u32 seen = 0;
 for(u32 lb = 0; lb < nblocks; lb++){
  u32 pb = map_block(d, e, &dir, lb);
  if(!pb) continue;
  if(!rd_block(d, e, pb, xb2)) return false;   /* xb2, not xb1: read_inode below stages through xb1 and would clobber the block being scanned */
  u32 off = 0;
  while(off + 8 <= e->block_size){
   const u8* en = xb2 + off;
   u32 cino = rd32(en + 0);
   u32 reclen = rd16(en + 4);
   u32 nlen = en[6];
   if(reclen < 8 || (reclen & 3)) break;
   off += reclen;
   if(!cino || nlen == 0 || nlen > 127) continue;
   if(nlen == 1 && en[8] == '.') continue;
   if(nlen == 2 && en[8] == '.' && en[9] == '.') continue;
   if(seen >= skip){
    fat32_dirent_t ent;
    for(u32 i = 0; i < nlen; i++) ent.name[i] = (char)en[8 + i];
    ent.name[nlen] = 0;
    xino_t child;
    ent.size = 0; ent.attr = 0x20; ent.ino = cino;
    if(read_inode(d, e, cino, &child)){
     ent.size = child.size > 0xFFFFFFFFu ? 0xFFFFFFFFu : (u32)child.size;
     u32 t = child.mode & 0xF000;
     ent.attr = t == 0x4000 ? 0x10 : (t == 0xA000 ? 0xA0 : 0x20);
    }
    if(!emit(ctx, &ent, seen)) return false;   /* caller full: not EOF */
   }
   seen++;
  }
 }
 return true;
}
bool ext2_list_dir(block_device_t* d, const ext2_info_t* e, const char* path, u32 idx, fat32_dirent_t* out){
 if(!out) return false;
 return list_entry(d, e, path, idx, out, 0);
}
bool ext2_list(block_device_t* d, const ext2_info_t* e, u32 idx, fat32_dirent_t* out){
 return ext2_list_dir(d, e, "/", idx, out);
}
u32 ext2_file_count(block_device_t* d, const ext2_info_t* e){
 fat32_dirent_t tmp;
 u32 n = 0;
 list_entry(d, e, "/", 0, &tmp, &n);
 return n;
}

/* ================= write path (P2 step 2, o79) =================
 * Correctness-first allocation: linear bitmap scans, every metadata
 * update written straight through (superblock, group descriptor,
 * bitmap, inode table, directory block). i_blocks is recomputed from
 * the block map at persist time so e2fsck stays clean. All state is
 * in the shared scratch buffers - the fs mutex serializes callers. */
#include "rtc.h"

static u8 xsb[1024];        /* superblock read-modify-write */
static const u8 xzero[4096]; /* zero block template (BSS) */

static void wr16(u8* p, u16 v){ p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void wr32(u8* p, u32 v){ p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

static bool wr_block(block_device_t* d, const ext2_info_t* e, u32 blk, const u8* buf){
 if(!d || !d->write || blk >= e->blocks_count) return false;
 u32 secs = e->block_size / 512;
 u64 lba = (u64)blk * secs;
 if(lba + secs > d->block_count) return false;
 if(!d->write(d, lba, secs, buf)) return false;
 xcache_inval(d->id, blk);
 icache_flush();   /* o96: any write may touch an inode table / dir block the cache mirrors */
 return true;
}
static void dev_flush(block_device_t* d){ if(d && d->flush) d->flush(d->ctx); }

static bool sb_bump_free(block_device_t* d, u32 off, int delta){
 if(!d->read(d, 2, 2, xsb)) return false;
 wr32(xsb + off, (u32)((int)rd32(xsb + off) + delta));
 if(!d->write(d, 2, 2, xsb)) return false;
 /* sector I/O bypasses the cache: bytes 1024-2047 live in block 0 (4K/2K blocks) or block 1 (1K blocks). Invalidate both; over-invalidation only costs a re-read. */
 xcache_inval(d->id, 0);
 xcache_inval(d->id, 1);
 return true;
}
static void sb_set_large_file(block_device_t* d){   /* o124: set s_feature_ro_compat LARGE_FILE (sb+100 bit 0x2) once a regular file crosses 4 GiB, so real readers honour i_size_high. o130 fixed the format writer to put the filetype bit at sb+96, so sb+100 is now purely ro_compat and this sets it only when a large file actually exists. */
 if(!d->read(d, 2, 2, xsb)) return;
 if(rd32(xsb + 100) & 0x2) return;
 wr32(xsb + 100, rd32(xsb + 100) | 0x2);
 if(!d->write(d, 2, 2, xsb)) return;
 xcache_inval(d->id, 0);
 xcache_inval(d->id, 1);
}

/* Load group g's descriptor block into xb1; *goff = byte offset of the
 * descriptor inside xb1. */
static bool gd_load(block_device_t* d, const ext2_info_t* e, u32 g, u32* goff){
 u32 off = g * 32;
 *goff = off % e->block_size;
 return rd_block(d, e, e->gd_first_block + off / e->block_size, xb1);
}

static bool alloc_block(block_device_t* d, const ext2_info_t* e, u32* out){
 if(!d || !d->write) return false;
 u32 fdb = (e->block_size == 1024) ? 1 : 0;
 for(u32 g = 0; g < e->groups; g++){
  u32 goff;
  if(!gd_load(d, e, g, &goff)) return false;
  u32 bmap = rd32(xb1 + goff + 0);
  if(!bmap || !rd16(xb1 + goff + 12)) continue;
  u32 gblk = e->gd_first_block + (g * 32) / e->block_size;
  if(!rd_block(d, e, bmap, xb1)) return false;
  u64 gbase = (u64)g * e->blocks_per_group + fdb;
  u32 limit = e->blocks_per_group;
  if(gbase + limit > e->blocks_count) limit = (u32)(e->blocks_count - gbase);
  for(u32 i = 0; i < limit; i++){
   if(xb1[i / 8] & (1u << (i % 8))) continue;
   xb1[i / 8] |= (u8)(1u << (i % 8));
   if(!wr_block(d, e, bmap, xb1)) return false;
   if(!gd_load(d, e, g, &goff)) return false;
   wr16(xb1 + goff + 12, (u16)(rd16(xb1 + goff + 12) - 1));
   if(!wr_block(d, e, gblk, xb1)) return false;
   if(!sb_bump_free(d, 12, -1)) return false;
   u32 blk = (u32)(gbase + i);
   if(!wr_block(d, e, blk, xzero)) return false;   /* new blocks start zeroed */
   *out = blk;
   return true;
  }
 }
 return false;
}

static bool free_block(block_device_t* d, const ext2_info_t* e, u32 blk){
 u32 fdb = (e->block_size == 1024) ? 1 : 0;
 if(blk < fdb || blk >= e->blocks_count) return false;
 u32 rel = blk - fdb;
 u32 g = rel / e->blocks_per_group, i = rel % e->blocks_per_group, goff;
 if(!gd_load(d, e, g, &goff)) return false;
 u32 bmap = rd32(xb1 + goff + 0);
 u32 gblk = e->gd_first_block + (g * 32) / e->block_size;
 if(!bmap || !rd_block(d, e, bmap, xb1)) return false;
 xb1[i / 8] &= (u8)~(1u << (i % 8));
 if(!wr_block(d, e, bmap, xb1)) return false;
 if(!gd_load(d, e, g, &goff)) return false;
 wr16(xb1 + goff + 12, (u16)(rd16(xb1 + goff + 12) + 1));
 if(!wr_block(d, e, gblk, xb1)) return false;
 return sb_bump_free(d, 12, +1);
}

static bool alloc_inode(block_device_t* d, const ext2_info_t* e, bool is_dir, u32* out){
 if(!d || !d->write) return false;
 for(u32 g = 0; g < e->groups; g++){
  u32 goff;
  if(!gd_load(d, e, g, &goff)) return false;
  u32 imap = rd32(xb1 + goff + 4);
  if(!imap || !rd16(xb1 + goff + 14)) continue;
  u32 gblk = e->gd_first_block + (g * 32) / e->block_size;
  if(!rd_block(d, e, imap, xb1)) return false;
  u32 start = (g == 0 && e->first_ino > 0) ? e->first_ino - 1 : 0;
  for(u32 idx = start; idx < e->inodes_per_group; idx++){
   u32 ino = g * e->inodes_per_group + idx + 1;
   if(ino > e->inodes_count) break;
   if(xb1[idx / 8] & (1u << (idx % 8))) continue;
   xb1[idx / 8] |= (u8)(1u << (idx % 8));
   if(!wr_block(d, e, imap, xb1)) return false;
   if(!gd_load(d, e, g, &goff)) return false;
   wr16(xb1 + goff + 14, (u16)(rd16(xb1 + goff + 14) - 1));
   if(is_dir) wr16(xb1 + goff + 16, (u16)(rd16(xb1 + goff + 16) + 1));
   if(!wr_block(d, e, gblk, xb1)) return false;
   if(!sb_bump_free(d, 16, -1)) return false;
   *out = ino;
   return true;
  }
 }
 return false;
}

/* Locate the block+offset holding inode `ino`'s slot. */
static bool inode_loc(block_device_t* d, const ext2_info_t* e, u32 ino, u32* blk, u32* off){
 if(ino < 1 || ino > e->inodes_count) return false;
 u32 grp = (ino - 1) / e->inodes_per_group;
 u32 idx = (ino - 1) % e->inodes_per_group;
 u32 goff;
 if(!gd_load(d, e, grp, &goff)) return false;
 u32 itable = rd32(xb1 + goff + 8);
 u64 byte_off = (u64)itable * e->block_size + (u64)idx * e->inode_size;
 *blk = (u32)(byte_off / e->block_size);
 *off = (u32)(byte_off % e->block_size);
 return true;
}

static bool free_inode(block_device_t* d, const ext2_info_t* e, u32 ino, bool is_dir){
 u32 grp = (ino - 1) / e->inodes_per_group;
 u32 idx = (ino - 1) % e->inodes_per_group;
 u32 goff;
 if(!gd_load(d, e, grp, &goff)) return false;
 u32 imap = rd32(xb1 + goff + 4);
 u32 gblk = e->gd_first_block + (grp * 32) / e->block_size;
 if(!imap || !rd_block(d, e, imap, xb1)) return false;
 xb1[idx / 8] &= (u8)~(1u << (idx % 8));
 if(!wr_block(d, e, imap, xb1)) return false;
 if(!gd_load(d, e, grp, &goff)) return false;
 wr16(xb1 + goff + 14, (u16)(rd16(xb1 + goff + 14) + 1));
 if(is_dir && rd16(xb1 + goff + 16)) wr16(xb1 + goff + 16, (u16)(rd16(xb1 + goff + 16) - 1));
 if(!wr_block(d, e, gblk, xb1)) return false;
 if(!sb_bump_free(d, 16, +1)) return false;
 u32 blk, off;
 if(!inode_loc(d, e, ino, &blk, &off)) return false;
 if(!rd_block(d, e, blk, xb1)) return false;
 wr16(xb1 + off + 0, 0);                                   /* i_mode = 0 */
 wr32(xb1 + off + 20, (u32)rtc_epoch_now());               /* i_dtime */
 return wr_block(d, e, blk, xb1);
}

/* i_blocks (512-byte units) recomputed from the live block map. */
static u32 count_file_sectors(block_device_t* d, const ext2_info_t* e, const xino_t* in){
 u64 n = 0;
 u32 ppb = e->block_size / 4;
 for(u32 i = 0; i < 12; i++) if(in->block[i]) n++;
 if(in->block[12]){
  n++;
  if(rd_block(d, e, in->block[12], xb2))
   for(u32 j = 0; j < ppb; j++) if(rd32(xb2 + j * 4)) n++;
 }
 if(in->block[13]){
  n++;
  if(rd_block(d, e, in->block[13], xib))
   for(u32 j = 0; j < ppb; j++){
    u32 inner = rd32(xib + j * 4);
    if(!inner) continue;
    n++;
    if(rd_block(d, e, inner, xb2))
     for(u32 k = 0; k < ppb; k++) if(rd32(xb2 + k * 4)) n++;
   }
 }
 if(in->block[14]){                  /* o124: triple (i_blocks must include the whole chain or e2fsck disagrees) */
  n++;
  if(rd_block(d, e, in->block[14], xib2))
   for(u32 t = 0; t < ppb; t++){
    u32 mid = rd32(xib2 + t * 4);
    if(!mid) continue;
    n++;
    if(rd_block(d, e, mid, xib))
     for(u32 j = 0; j < ppb; j++){
      u32 leaf = rd32(xib + j * 4);
      if(!leaf) continue;
      n++;
      if(rd_block(d, e, leaf, xb2))
       for(u32 k = 0; k < ppb; k++) if(rd32(xb2 + k * 4)) n++;
     }
   }
 }
 return (u32)(n * (e->block_size / 512));
}

static bool persist_inode(block_device_t* d, const ext2_info_t* e, u32 ino, const xino_t* in, bool fresh){
 /* Fast symlinks store their target inline in the block[] area, so
  * counting "pointers" there would invent phantom blocks (and break
  * the blocks==0 test link_target uses to recognize fast links). */
 u32 secs = ((in->mode & 0xF000) == 0xA000 && in->size < 60) ? 0 : count_file_sectors(d, e, in);
 u32 blk, off;
 if(!inode_loc(d, e, ino, &blk, &off)) return false;
 if(!rd_block(d, e, blk, xb1)) return false;
 u8* p = xb1 + off;
 u32 now = (u32)rtc_epoch_now();
 if(fresh){
  for(u32 i = 0; i < e->inode_size; i++) p[i] = 0;
  wr32(p + 8, now);        /* i_atime */
 }
 wr16(p + 0, in->mode);
 wr32(p + 4, (u32)in->size);
 if((in->mode & 0xF000) == 0x8000){ wr32(p + 108, (u32)(in->size >> 32)); if(in->size >> 32) sb_set_large_file(d); }   /* o124: i_size_high in the i_dir_acl slot */
 wr32(p + 12, now);        /* i_ctime */
 wr32(p + 16, now);        /* i_mtime */
 wr32(p + 20, 0);          /* i_dtime */
 wr16(p + 26, in->links);
 wr32(p + 28, secs);       /* i_blocks */
 for(u32 i = 0; i < 15; i++) wr32(p + 40 + i * 4, in->block[i]);
 return wr_block(d, e, blk, xb1);
}

/* Point logical block lbn of *in at the existing physical block phys,
 * allocating indirect blocks as needed. Caller persists *in. */
static bool link_block(block_device_t* d, const ext2_info_t* e, xino_t* in, u32 lbn, u32 phys){
 u32 ppb = e->block_size / 4;
 if(lbn < 12){ in->block[lbn] = phys; return true; }
 lbn -= 12;
 if(lbn < ppb){
  if(!in->block[12]){ u32 nb; if(!alloc_block(d, e, &nb)) return false; in->block[12] = nb; }
  if(!rd_block(d, e, in->block[12], xb2)) return false;
  wr32(xb2 + lbn * 4, phys);
  return wr_block(d, e, in->block[12], xb2);
 }
 lbn -= ppb;
 if(lbn < ppb * ppb){
  if(!in->block[13]){ u32 nb; if(!alloc_block(d, e, &nb)) return false; in->block[13] = nb; }
  u32 oi = lbn / ppb, ii = lbn % ppb;
  if(!rd_block(d, e, in->block[13], xib)) return false;
  u32 inner = rd32(xib + oi * 4);
  if(!inner){
   u32 nb; if(!alloc_block(d, e, &nb)) return false;
   wr32(xib + oi * 4, nb);
   if(!wr_block(d, e, in->block[13], xib)) return false;
   inner = nb;
  }
  if(!rd_block(d, e, inner, xb2)) return false;
  wr32(xb2 + ii * 4, phys);
  return wr_block(d, e, inner, xb2);
 }
 lbn -= ppb * ppb;
 if(lbn < ppb * ppb * ppb){          /* o124: triple indirect (same publish order as double: parent entry persisted before the new child block is filled; alloc_block pre-zeroes, so a crash in between leaves a hole, never garbage) */
  if(!in->block[14]){ u32 nb; if(!alloc_block(d, e, &nb)) return false; in->block[14] = nb; }
  u32 ti = lbn / (ppb * ppb), mi = (lbn / ppb) % ppb, li = lbn % ppb;
  if(!rd_block(d, e, in->block[14], xib2)) return false;
  u32 mid = rd32(xib2 + ti * 4);
  if(!mid){
   u32 nb; if(!alloc_block(d, e, &nb)) return false;
   wr32(xib2 + ti * 4, nb);
   if(!wr_block(d, e, in->block[14], xib2)) return false;
   mid = nb;
  }
  if(!rd_block(d, e, mid, xib)) return false;
  u32 leaf = rd32(xib + mi * 4);
  if(!leaf){
   u32 nb; if(!alloc_block(d, e, &nb)) return false;
   wr32(xib + mi * 4, nb);
   if(!wr_block(d, e, mid, xib)) return false;
   leaf = nb;
  }
  if(!rd_block(d, e, leaf, xb2)) return false;
  wr32(xb2 + li * 4, phys);
  return wr_block(d, e, leaf, xb2);
 }
 return false;
}

static bool ensure_block(block_device_t* d, const ext2_info_t* e, xino_t* in, u32 lbn, u32* out){
 u32 p = map_block(d, e, in, lbn);
 if(p){ *out = p; return true; }
 u32 ppb = e->block_size / 4;
 if((u64)lbn >= 12 + (u64)ppb + (u64)ppb * ppb + (u64)ppb * ppb * ppb) return false;   /* o124: triple-indirect ceiling */
 u32 nb;
 if(!alloc_block(d, e, &nb)) return false;
 if(!link_block(d, e, in, lbn, nb)){ free_block(d, e, nb); return false; }
 *out = nb;
 return true;
}

static void free_file_blocks(block_device_t* d, const ext2_info_t* e, xino_t* in){
 u32 ppb = e->block_size / 4;
 for(u32 i = 0; i < 12; i++)
  if(in->block[i]){ free_block(d, e, in->block[i]); in->block[i] = 0; }
 if(in->block[12]){
  if(rd_block(d, e, in->block[12], xb2))
   for(u32 j = 0; j < ppb; j++){ u32 p = rd32(xb2 + j * 4); if(p) free_block(d, e, p); }
  free_block(d, e, in->block[12]);
  in->block[12] = 0;
 }
 if(in->block[13]){
  if(rd_block(d, e, in->block[13], xib))
   for(u32 j = 0; j < ppb; j++){
    u32 inner = rd32(xib + j * 4);
    if(!inner) continue;
    if(rd_block(d, e, inner, xb2))
     for(u32 k = 0; k < ppb; k++){ u32 p = rd32(xb2 + k * 4); if(p) free_block(d, e, p); }
    free_block(d, e, inner);
   }
  free_block(d, e, in->block[13]);
  in->block[13] = 0;
 }
 if(in->block[14]){                  /* o124: triple */
  if(rd_block(d, e, in->block[14], xib2))
   for(u32 t = 0; t < ppb; t++){
    u32 mid = rd32(xib2 + t * 4);
    if(!mid) continue;
    if(rd_block(d, e, mid, xib))
     for(u32 j = 0; j < ppb; j++){
      u32 leaf = rd32(xib + j * 4);
      if(!leaf) continue;
      if(rd_block(d, e, leaf, xb2))
       for(u32 k = 0; k < ppb; k++){ u32 p = rd32(xb2 + k * 4); if(p) free_block(d, e, p); }
      free_block(d, e, leaf);
     }
    free_block(d, e, mid);
   }
  free_block(d, e, in->block[14]);
  in->block[14] = 0;
 }
}

static void put_dirent(u8* base, u32 ino, u16 reclen, const char* name, u32 len, u8 ftype, bool has_ft){
 wr32(base + 0, ino);
 wr16(base + 4, reclen);
 base[6] = (u8)len;
 base[7] = has_ft ? ftype : 0;
 for(u32 i = 0; i < len; i++) base[8 + i] = (u8)name[i];
}

static bool dir_add(block_device_t* d, const ext2_info_t* e, u32 dir_ino, const char* name, u32 len, u32 child, u8 ftype){
 xino_t dir;
 if(!read_inode(d, e, dir_ino, &dir)) return false;
 if((dir.mode & 0xF000) != 0x4000) return false;
 bool has_ft = (e->incompat & 0x2) != 0;
 u32 needed = (8 + len + 3) & ~3u;
 u32 nblocks = (u32)((dir.size + e->block_size - 1) / e->block_size);
 for(u32 lb = 0; lb < nblocks; lb++){
  u32 pb = map_block(d, e, &dir, lb);
  if(!pb) continue;
  if(!rd_block(d, e, pb, xb1)) return false;
  u32 off = 0;
  while(off + 8 <= e->block_size){
   u8* en = xb1 + off;
   u32 cino = rd32(en + 0), reclen = rd16(en + 4), nlen = en[6];
   if(reclen < 8 || (reclen & 3)) break;
   if(!cino && reclen >= needed){
    u32 ours = (reclen - needed >= 8) ? needed : reclen;
    put_dirent(en, child, (u16)ours, name, len, ftype, has_ft);
    if(ours < reclen){
     u8* rem = en + ours;
     wr32(rem + 0, 0); wr16(rem + 4, (u16)(reclen - ours)); rem[6] = 0; rem[7] = 0;
    }
    return wr_block(d, e, pb, xb1);
   }
   u32 used = (8 + nlen + 3) & ~3u;
   if(cino && off + reclen == e->block_size && reclen - used >= needed){
    wr16(en + 4, (u16)used);
    put_dirent(en + used, child, (u16)(reclen - used), name, len, ftype, has_ft);
    return wr_block(d, e, pb, xb1);
   }
   off += reclen;
  }
 }
 /* No room: append a fresh (zeroed) block and place the entry there. */
 u32 nb;
 if(!alloc_block(d, e, &nb)) return false;
 u32 lbn = (u32)(dir.size / e->block_size);
 if(!link_block(d, e, &dir, lbn, nb)){ free_block(d, e, nb); return false; }
 dir.size += e->block_size;
 if(!persist_inode(d, e, dir_ino, &dir, false)) return false;
 for(u32 i = 0; i < e->block_size; i++) xb1[i] = 0;
 u32 ours = (needed + 8 <= e->block_size) ? needed : e->block_size;
 put_dirent(xb1, child, (u16)ours, name, len, ftype, has_ft);
 if(ours < e->block_size){
  u8* rem = xb1 + ours;
  wr32(rem + 0, 0); wr16(rem + 4, (u16)(e->block_size - ours)); rem[6] = 0; rem[7] = 0;
 }
 return wr_block(d, e, nb, xb1);
}

static bool dir_remove(block_device_t* d, const ext2_info_t* e, u32 dir_ino, const char* name, u32 len, u32* child_out){
 xino_t dir;
 if(!read_inode(d, e, dir_ino, &dir)) return false;
 if((dir.mode & 0xF000) != 0x4000) return false;
 u32 nblocks = (u32)((dir.size + e->block_size - 1) / e->block_size);
 for(u32 lb = 0; lb < nblocks; lb++){
  u32 pb = map_block(d, e, &dir, lb);
  if(!pb) continue;
  if(!rd_block(d, e, pb, xb1)) return false;
  u32 off = 0;
  int prev = -1;
  while(off + 8 <= e->block_size){
   u8* en = xb1 + off;
   u32 cino = rd32(en + 0), reclen = rd16(en + 4), nlen = en[6];
   if(reclen < 8 || (reclen & 3)) break;
   if(cino && name_eq(en + 8, nlen, name, len)){
    if(prev >= 0) wr16(xb1 + prev + 4, (u16)(rd16(xb1 + prev + 4) + reclen));
    else wr32(xb1 + off + 0, 0);
    if(child_out) *child_out = cino;
    return wr_block(d, e, pb, xb1);
   }
   prev = (int)off;
   off += reclen;
  }
 }
 return false;
}

static bool split_path(const char* path, char* parent, const char** leaf, u32* leaf_len){
 if(!path || path[0] != '/') return false;
 u32 n = 0;
 while(path[n]) n++;
 if(n < 2 || n > 4096) return false;   /* o228: was 126 - the whole-path cap is PATH_MAX now; per-component NAME_MAX is judged by the callers (llen > 255) */
 u32 last = 0;
 for(u32 i = 1; i < n; i++) if(path[i] == '/') last = i;
 *leaf = path + last + 1;
 *leaf_len = n - (last + 1);
 if(!*leaf_len) return false;
 if(last == 0){ parent[0] = '/'; parent[1] = 0; }
 else {
  for(u32 i = 0; i < last; i++) parent[i] = path[i];
  parent[last] = 0;
 }
 return true;
}

static void zero_inode(xino_t* in){
 in->mode = 0; in->size = 0; in->ctime = 0; in->mtime = 0; in->links = 0;
 for(u32 i = 0; i < 15; i++) in->block[i] = 0;
}

bool ext2_write_range(block_device_t* d, const ext2_info_t* e, const char* path, u64 off, const void* buf, u64 len){
 u32 ino;
 xino_t in;
 if(!walk(d, e, path, &ino, &in)) return false;
 if((in.mode & 0xF000) != 0x8000) return false;
 const u8* src = (const u8*)buf;
 u64 done = 0;
 while(done < len){
  u64 pos = off + done;
  u32 lbn = (u32)(pos / e->block_size);
  u32 boff = (u32)(pos % e->block_size);
  u32 pb;
  if(!ensure_block(d, e, &in, lbn, &pb)) return false;
  u32 chunk = e->block_size - boff;
  if(chunk > len - done) chunk = (u32)(len - done);
  if(!rd_block(d, e, pb, xb1)) return false;
  for(u32 i = 0; i < chunk; i++) xb1[boff + i] = src[done + i];
  if(!wr_block(d, e, pb, xb1)) return false;
  done += chunk;
 }
 if(off + len > in.size) in.size = off + len;   /* o124: 64-bit size */
 if(!persist_inode(d, e, ino, &in, false)) return false;
 dev_flush(d);
 return true;
}

bool ext2_truncate_file(block_device_t* d, const ext2_info_t* e, const char* path, u64 newlen){
 u32 ino;
 xino_t in;
 if(!walk(d, e, path, &ino, &in)) return false;
 if((in.mode & 0xF000) != 0x8000) return false;
 u32 bs = e->block_size, ppb = bs / 4;
 if(newlen < in.size){
  u32 keep = (u32)((newlen + bs - 1) / bs);
  u32 base = 12 + ppb;
  u32 tbase = base + ppb * ppb;   /* o124: first triple-indirect lbn */
  u32 orig[15];
  for(u32 i = 0; i < 15; i++) orig[i] = in.block[i];
  bool drop12 = orig[12] && keep <= 12;
  bool drop13 = orig[13] && keep <= base;
  bool drop14 = orig[14] && keep <= tbase;
  /* P7/o119 ordered truncate: a block is freed only AFTER every
     on-disk pointer to it has been persisted clear. A power cut
     mid-truncate can then only LEAK blocks (still marked used,
     referenced by nothing - fsck-lite reclaims them), never leave
     a live inode pointing at a freed block. The pre-o119 order
     freed first and persisted the inode last, so a cut in between
     left the file referencing free blocks - cross-file corruption
     once one was reallocated. */
  /* Phase A: single-indirect partial trim - persist the indirect
     block with its tail zeroed BEFORE freeing the tail blocks
     (originals staged in xtb). */
  if(orig[12] && !drop12 && keep > 12 && rd_block(d, e, orig[12], xtb)){
   bool any = false;
   for(u32 j = keep - 12; j < ppb; j++) if(rd32(xtb + j * 4)) any = true;
   if(any){
    for(u32 i = 0; i < bs; i++) xb2[i] = xtb[i];
    for(u32 j = keep - 12; j < ppb; j++) wr32(xb2 + j * 4, 0);
    if(wr_block(d, e, orig[12], xb2))
     for(u32 j = keep - 12; j < ppb; j++){ u32 p = rd32(xtb + j * 4); if(p) free_block(d, e, p); }
   }
  }
  /* Phase B: double-indirect partial - persist the outer block
     with fully-beyond entries zeroed and persist a trimmed
     boundary inner, THEN free what they pointed at. */
  if(orig[13] && !drop13 && rd_block(d, e, orig[13], xtb2)){
   bool outer_dirty = false;
   for(u32 oi = 0; oi < ppb; oi++){
    u32 lo = base + oi * ppb;
    if(rd32(xtb2 + oi * 4) && lo >= keep) outer_dirty = true;
   }
   if(outer_dirty){
    for(u32 i = 0; i < bs; i++) xb2[i] = xtb2[i];
    for(u32 oi = 0; oi < ppb; oi++){
     u32 lo = base + oi * ppb;
     if(rd32(xb2 + oi * 4) && lo >= keep) wr32(xb2 + oi * 4, 0);
    }
    wr_block(d, e, orig[13], xb2);
   }
   for(u32 oi = 0; oi < ppb; oi++){
    u32 inner = rd32(xtb2 + oi * 4);
    if(!inner) continue;
    u32 lo = base + oi * ppb, hi = lo + ppb;
    if(hi <= keep) continue;
    if(lo >= keep){
     if(rd_block(d, e, inner, xb2))
      for(u32 k = 0; k < ppb; k++){ u32 p = rd32(xb2 + k * 4); if(p) free_block(d, e, p); }
     free_block(d, e, inner);
    } else if(rd_block(d, e, inner, xtb)){
     for(u32 i = 0; i < bs; i++) xb2[i] = xtb[i];
     for(u32 k = keep - lo; k < ppb; k++) wr32(xb2 + k * 4, 0);
     if(wr_block(d, e, inner, xb2))
      for(u32 k = keep - lo; k < ppb; k++){ u32 p = rd32(xtb + k * 4); if(p) free_block(d, e, p); }
    }
   }
  }
  /* Phase B2 (o124): triple-indirect partial - B's order one
     level deeper: outer entries for fully-beyond mids and the
     boundary mid's fully-beyond leaf entries (and its boundary
     leaf's tail) are persisted clear BEFORE the blocks they
     pointed at are freed. Mid originals staged in xtb, boundary
     leaf originals in xib2, outer originals in xtb2. */
  if(orig[14] && !drop14 && rd_block(d, e, orig[14], xtb2)){
   bool outer_dirty = false;
   for(u32 oi = 0; oi < ppb; oi++){
    u32 lo = tbase + oi * ppb * ppb;
    if(rd32(xtb2 + oi * 4) && lo >= keep) outer_dirty = true;
   }
   if(outer_dirty){
    for(u32 i = 0; i < bs; i++) xb2[i] = xtb2[i];
    for(u32 oi = 0; oi < ppb; oi++){
     u32 lo = tbase + oi * ppb * ppb;
     if(rd32(xb2 + oi * 4) && lo >= keep) wr32(xb2 + oi * 4, 0);
    }
    wr_block(d, e, orig[14], xb2);
   }
   for(u32 oi = 0; oi < ppb; oi++){
    u32 mid = rd32(xtb2 + oi * 4);
    if(!mid) continue;
    u32 lo = tbase + oi * ppb * ppb, hi = lo + ppb * ppb;
    if(hi <= keep) continue;
    if(lo >= keep){
     if(rd_block(d, e, mid, xtb))
      for(u32 li = 0; li < ppb; li++){
       u32 leaf = rd32(xtb + li * 4);
       if(!leaf) continue;
       if(rd_block(d, e, leaf, xb2))
        for(u32 k = 0; k < ppb; k++){ u32 p = rd32(xb2 + k * 4); if(p) free_block(d, e, p); }
       free_block(d, e, leaf);
      }
     free_block(d, e, mid);
    } else if(rd_block(d, e, mid, xtb)){
     bool mid_dirty = false;
     for(u32 li = 0; li < ppb; li++){
      u32 llo = lo + li * ppb;
      if(rd32(xtb + li * 4) && llo >= keep) mid_dirty = true;
     }
     if(mid_dirty){
      for(u32 i = 0; i < bs; i++) xb2[i] = xtb[i];
      for(u32 li = 0; li < ppb; li++){
       u32 llo = lo + li * ppb;
       if(rd32(xb2 + li * 4) && llo >= keep) wr32(xb2 + li * 4, 0);
      }
      wr_block(d, e, mid, xb2);
     }
     for(u32 li = 0; li < ppb; li++){
      u32 leaf = rd32(xtb + li * 4);
      if(!leaf) continue;
      u32 llo = lo + li * ppb, lhi = llo + ppb;
      if(lhi <= keep) continue;
      if(llo >= keep){
       if(rd_block(d, e, leaf, xb2))
        for(u32 k = 0; k < ppb; k++){ u32 p = rd32(xb2 + k * 4); if(p) free_block(d, e, p); }
       free_block(d, e, leaf);
      } else if(rd_block(d, e, leaf, xib2)){
       for(u32 i = 0; i < bs; i++) xb2[i] = xib2[i];
       for(u32 k = keep - llo; k < ppb; k++) wr32(xb2 + k * 4, 0);
       if(wr_block(d, e, leaf, xb2))
        for(u32 k = keep - llo; k < ppb; k++){ u32 p = rd32(xib2 + k * 4); if(p) free_block(d, e, p); }
      }
     }
    }
   }
  }
  /* Phase C: persist the inode (dropped pointers zeroed, new
     size), THEN free the dropped trees and direct blocks. If a
     dropped tree's contents cannot be read, skip its frees: the
     blocks leak, which fsck-lite reclaims - never free blind. */
  bool have12 = drop12 && rd_block(d, e, orig[12], xtb);
  bool have13 = drop13 && rd_block(d, e, orig[13], xtb2);
  bool have14 = drop14 && rd_block(d, e, orig[14], xib2);
  {
   xino_t nin = in;
   for(u32 i = keep < 12 ? keep : 12; i < 12; i++) nin.block[i] = 0;
   if(keep <= 12) nin.block[12] = 0;
   if(keep <= base) nin.block[13] = 0;
   if(keep <= tbase) nin.block[14] = 0;
   nin.size = newlen;
   if(!persist_inode(d, e, ino, &nin, false)) return false;
  }
  for(u32 i = keep < 12 ? keep : 12; i < 12; i++)
   if(orig[i]) free_block(d, e, orig[i]);
  if(have12){
   for(u32 j = 0; j < ppb; j++){ u32 p = rd32(xtb + j * 4); if(p) free_block(d, e, p); }
   free_block(d, e, orig[12]);
  }
  if(have13){
   for(u32 oi = 0; oi < ppb; oi++){
    u32 inner = rd32(xtb2 + oi * 4);
    if(!inner) continue;
    if(rd_block(d, e, inner, xb2))
     for(u32 k = 0; k < ppb; k++){ u32 p = rd32(xb2 + k * 4); if(p) free_block(d, e, p); }
    free_block(d, e, inner);
   }
   free_block(d, e, orig[13]);
  }
  if(have14){
   for(u32 oi = 0; oi < ppb; oi++){
    u32 mid = rd32(xib2 + oi * 4);
    if(!mid) continue;
    if(rd_block(d, e, mid, xtb2))
     for(u32 li = 0; li < ppb; li++){
      u32 leaf = rd32(xtb2 + li * 4);
      if(!leaf) continue;
      if(rd_block(d, e, leaf, xb2))
       for(u32 k = 0; k < ppb; k++){ u32 p = rd32(xb2 + k * 4); if(p) free_block(d, e, p); }
      free_block(d, e, leaf);
     }
    free_block(d, e, mid);
   }
   free_block(d, e, orig[14]);
  }
  dev_flush(d);
  return true;
 }
 in.size = newlen;
 if(!persist_inode(d, e, ino, &in, false)) return false;
 dev_flush(d);
 return true;
}

bool ext2_create_file(block_device_t* d, const ext2_info_t* e, const char* path, const void* buf, u64 len){
 char parent[4097];   /* o228: was [128] */
 const char* leaf;
 u32 llen;
 if(!split_path(path, parent, &leaf, &llen) || llen > 255) return false;
 u32 pino;
 xino_t pin;
 if(!walk(d, e, parent, &pino, &pin)) return false;
 if((pin.mode & 0xF000) != 0x4000) return false;
 if(dir_find(d, e, pino, leaf, llen)) return false;
 u32 cino;
 if(!alloc_inode(d, e, false, &cino)) return false;
 xino_t ch;
 zero_inode(&ch);
 ch.mode = 0100644;
 ch.links = 1;
 if(!persist_inode(d, e, cino, &ch, true)){ free_inode(d, e, cino, false); return false; }
 if(!dir_add(d, e, pino, leaf, llen, cino, 1)){ free_inode(d, e, cino, false); return false; }
 if(len && !ext2_write_range(d, e, path, 0, buf, len)) return false;
 dev_flush(d);
 return true;
}

bool ext2_create_sock(block_device_t* d, const ext2_info_t* e, const char* path){
 char parent[4097];   /* o228: was [128] */
 const char* leaf;
 u32 llen;
 if(!split_path(path, parent, &leaf, &llen) || llen > 255) return false;
 u32 pino;
 xino_t pin;
 if(!walk(d, e, parent, &pino, &pin)) return false;
 if((pin.mode & 0xF000) != 0x4000) return false;
 if(dir_find(d, e, pino, leaf, llen)) return false;
 u32 cino;
 if(!alloc_inode(d, e, false, &cino)) return false;
 xino_t ch;
 zero_inode(&ch);
 ch.mode = 0140777;
 ch.links = 1;
 if(!persist_inode(d, e, cino, &ch, true)){ free_inode(d, e, cino, false); return false; }
 if(!dir_add(d, e, pino, leaf, llen, cino, 6)){ free_inode(d, e, cino, false); return false; }
 dev_flush(d);
 return true;
}

bool ext2_create_fifo(block_device_t* d, const ext2_info_t* e, const char* path, u32 perm){
 char parent[4097];   /* o228: was [128] */
 const char* leaf;
 u32 llen;
 if(!split_path(path, parent, &leaf, &llen) || llen > 255) return false;
 u32 pino;
 xino_t pin;
 if(!walk(d, e, parent, &pino, &pin)) return false;
 if((pin.mode & 0xF000) != 0x4000) return false;
 if(dir_find(d, e, pino, leaf, llen)) return false;
 u32 cino;
 if(!alloc_inode(d, e, false, &cino)) return false;
 xino_t ch;
 zero_inode(&ch);
 ch.mode = 0x1000 | (perm & 0777);
 ch.links = 1;
 if(!persist_inode(d, e, cino, &ch, true)){ free_inode(d, e, cino, false); return false; }
 if(!dir_add(d, e, pino, leaf, llen, cino, 5)){ free_inode(d, e, cino, false); return false; }
 dev_flush(d);
 return true;
}

bool ext2_write_file(block_device_t* d, const ext2_info_t* e, const char* path, const void* buf, u64 len){
 bool isdir = false;
 u64 sz = 0;
 if(!ext2_path_info(d, e, path, &isdir, &sz))
  return ext2_create_file(d, e, path, buf, len);
 if(isdir) return false;
 if(!ext2_truncate_file(d, e, path, 0)) return false;
 if(len && !ext2_write_range(d, e, path, 0, buf, len)) return false;
 return true;
}

bool ext2_mkdir(block_device_t* d, const ext2_info_t* e, const char* path){
 char parent[4097];   /* o228: was [128] */
 const char* leaf;
 u32 llen;
 if(!split_path(path, parent, &leaf, &llen) || llen > 255) return false;
 u32 pino;
 xino_t pin;
 if(!walk(d, e, parent, &pino, &pin)) return false;
 if((pin.mode & 0xF000) != 0x4000) return false;
 if(dir_find(d, e, pino, leaf, llen)) return false;
 u32 cino;
 if(!alloc_inode(d, e, true, &cino)) return false;
 u32 blk;
 if(!alloc_block(d, e, &blk)){ free_inode(d, e, cino, true); return false; }
 bool has_ft = (e->incompat & 0x2) != 0;
 for(u32 i = 0; i < e->block_size; i++) xb1[i] = 0;
 put_dirent(xb1, cino, 12, ".", 1, 2, has_ft);
 put_dirent(xb1 + 12, pino, (u16)(e->block_size - 12), "..", 2, 2, has_ft);
 if(!wr_block(d, e, blk, xb1)){ free_block(d, e, blk); free_inode(d, e, cino, true); return false; }
 xino_t ch;
 zero_inode(&ch);
 ch.mode = 040755;
 ch.links = 2;
 ch.size = e->block_size;
 ch.block[0] = blk;
 if(!persist_inode(d, e, cino, &ch, true)){ free_block(d, e, blk); free_inode(d, e, cino, true); return false; }
 if(!dir_add(d, e, pino, leaf, llen, cino, 2)) return false;
 pin.links++;
 if(!persist_inode(d, e, pino, &pin, false)) return false;
 dev_flush(d);
 return true;
}

bool ext2_unlink(block_device_t* d, const ext2_info_t* e, const char* path){
 char parent[4097];   /* o228: was [128] */
 const char* leaf;
 u32 llen;
 if(!split_path(path, parent, &leaf, &llen)) return false;
 u32 pino;
 xino_t pin;
 if(!walk(d, e, parent, &pino, &pin)) return false;
 if((pin.mode & 0xF000) != 0x4000) return false;
 u32 cino = dir_find(d, e, pino, leaf, llen);
 if(!cino) return false;
 xino_t ch;
 if(!read_inode(d, e, cino, &ch)) return false;
 bool is_dir = (ch.mode & 0xF000) == 0x4000;
 if(is_dir){
  /* refuse non-empty directories */
  u32 nblocks = (u32)((ch.size + e->block_size - 1) / e->block_size);
  for(u32 lb = 0; lb < nblocks; lb++){
   u32 pb = map_block(d, e, &ch, lb);
   if(!pb) continue;
   if(!rd_block(d, e, pb, xb1)) return false;
   u32 off = 0;
   while(off + 8 <= e->block_size){
    u8* en = xb1 + off;
    u32 ei = rd32(en + 0), reclen = rd16(en + 4), nlen = en[6];
    if(reclen < 8 || (reclen & 3)) break;
    off += reclen;
    if(!ei) continue;
    if(nlen == 1 && en[8] == '.') continue;
    if(nlen == 2 && en[8] == '.' && en[9] == '.') continue;
    return false;
   }
  }
 }
 u32 removed = 0;
 if(!dir_remove(d, e, pino, leaf, llen, &removed) || removed != cino) return false;
 if(is_dir){
  free_file_blocks(d, e, &ch);
  free_inode(d, e, cino, true);
  if(pin.links > 1) pin.links--;
  if(!persist_inode(d, e, pino, &pin, false)) return false;
 } else {
  if(ch.links > 0) ch.links--;
  if(ch.links == 0){
   free_file_blocks(d, e, &ch);
   free_inode(d, e, cino, false);
  } else if(!persist_inode(d, e, cino, &ch, false)) return false;
 }
 dev_flush(d);
 return true;
}

/* ================= semantics completion (P2 step 3, o80) ================= */

bool ext2_path_stat(block_device_t* d, const ext2_info_t* e, const char* path, bool follow, u64* ino, u32* mode, u64* size, u32* nlink, bool* isdir, u64* atime, u64* mtime, u64* ctime, u32* uid, u32* gid, int* errp){
 u32 i2;
 xino_t in;
 g_walk_err = 2;
 if(!walk_f(d, e, path, follow, 0, &i2, &in)){ if(errp) *errp = g_walk_err; return false; }
 if(ino) *ino = i2;
 if(mode) *mode = in.mode;
 if(size) *size = in.size;
 if(nlink) *nlink = in.links;
 if(isdir) *isdir = (in.mode & 0xF000) == 0x4000;
 if(atime) *atime = in.atime;
 if(mtime) *mtime = in.mtime;
 if(ctime) *ctime = in.ctime;
 if(uid) *uid = in.uid;   /* o104hunt: owner was parsed but never surfaced - stat reported 0/0 forever */
 if(gid) *gid = in.gid;
 if(errp) *errp = 0;
 return true;
}

bool ext2_readlink_e(block_device_t* d, const ext2_info_t* e, const char* path, char* buf, u32 cap, u32* outn, int* errp){
 xino_t in;
 if(!walk_nofollow(d, e, path, 0, &in)){ if(errp) *errp = g_walk_err; return false; }   /* o228b: surface ELOOP etc. */
 if((in.mode & 0xF000) != 0xA000) return false;
 char tgt[1025];   /* o228 */
 u32 tl = 0;
 if(!link_target(d, e, &in, tgt, &tl)) return false;
 u32 c = tl < cap ? tl : cap;
 for(u32 i = 0; i < c; i++) buf[i] = tgt[i];
 if(outn) *outn = c;
 return true;
}
bool ext2_readlink(block_device_t* d, const ext2_info_t* e, const char* path, char* buf, u32 cap, u32* outn){ return ext2_readlink_e(d, e, path, buf, cap, outn, 0); }

static u8 ftype_of(u32 mode){
 u32 t = mode & 0xF000;
 return t == 0x4000 ? 2 : (t == 0xA000 ? 7 : 1);
}

bool ext2_symlink(block_device_t* d, const ext2_info_t* e, const char* target, const char* linkpath){
 u32 tlen = 0;
 while(target && target[tlen]) tlen++;
 if(!tlen || tlen >= 1024) return false;   /* o228: was 128 */
 char parent[4097];   /* o228: was [128] */
 const char* leaf;
 u32 llen;
 if(!split_path(linkpath, parent, &leaf, &llen) || llen > 255) return false;
 u32 pino;
 xino_t pin;
 if(!walk(d, e, parent, &pino, &pin)) return false;
 if((pin.mode & 0xF000) != 0x4000) return false;
 if(dir_find(d, e, pino, leaf, llen)) return false;
 u32 cino;
 if(!alloc_inode(d, e, false, &cino)) return false;
 xino_t ch;
 zero_inode(&ch);
 ch.mode = 0120777;
 ch.links = 1;
 ch.size = tlen;
 if(tlen < 60){
  u8* b = (u8*)ch.block;
  for(u32 i = 0; i < tlen; i++) b[i] = (u8)target[i];
 } else {
  u32 blk;
  if(!alloc_block(d, e, &blk)){ free_inode(d, e, cino, false); return false; }
  for(u32 i = 0; i < e->block_size; i++) xb1[i] = 0;
  for(u32 i = 0; i < tlen; i++) xb1[i] = (u8)target[i];
  if(!wr_block(d, e, blk, xb1)){ free_block(d, e, blk); free_inode(d, e, cino, false); return false; }
  ch.block[0] = blk;
 }
 if(!persist_inode(d, e, cino, &ch, true)){ free_inode(d, e, cino, false); return false; }
 if(!dir_add(d, e, pino, leaf, llen, cino, 7)){ free_inode(d, e, cino, false); return false; }
 dev_flush(d);
 return true;
}

bool ext2_link(block_device_t* d, const ext2_info_t* e, const char* oldpath, const char* newpath){
 u32 oino;
 xino_t oin;
 if(!walk_nofollow(d, e, oldpath, &oino, &oin)) return false;
 if((oin.mode & 0xF000) == 0x4000) return false;   /* no hard links to directories */
 char parent[4097];   /* o228: was [128] */
 const char* leaf;
 u32 llen;
 if(!split_path(newpath, parent, &leaf, &llen) || llen > 255) return false;
 u32 pino;
 xino_t pin;
 if(!walk(d, e, parent, &pino, &pin)) return false;
 if((pin.mode & 0xF000) != 0x4000) return false;
 if(dir_find(d, e, pino, leaf, llen)) return false;
 if(!dir_add(d, e, pino, leaf, llen, oino, ftype_of(oin.mode))) return false;
 oin.links++;
 if(!persist_inode(d, e, oino, &oin, false)) return false;
 dev_flush(d);
 return true;
}

bool ext2_rename(block_device_t* d, const ext2_info_t* e, const char* oldpath, const char* newpath){
 bool same = true;
 for(u32 i = 0;; i++){
  if(oldpath[i] != newpath[i]){ same = false; break; }
  if(!oldpath[i]) break;
 }
 if(same) return true;
 char oparent[4097], nparent[4097];   /* o228: was [128] */
 const char* oleaf;
 const char* nleaf;
 u32 olen, nlen;
 if(!split_path(oldpath, oparent, &oleaf, &olen)) return false;
 if(!split_path(newpath, nparent, &nleaf, &nlen)) return false;
 u32 opino, npino;
 xino_t opin, npin;
 if(!walk(d, e, oparent, &opino, &opin)) return false;
 if(!walk(d, e, nparent, &npino, &npin)) return false;
 if((opin.mode & 0xF000) != 0x4000 || (npin.mode & 0xF000) != 0x4000) return false;
 u32 oino = dir_find(d, e, opino, oleaf, olen);
 if(!oino) return false;
 xino_t oin;
 if(!read_inode(d, e, oino, &oin)) return false;
 bool oisdir = (oin.mode & 0xF000) == 0x4000;
 /* Replace an existing target (ext2_unlink enforces dir-emptiness
  * and refuses type mismatches only via its own checks, so verify
  * the pairing here first). */
 u32 nino = dir_find(d, e, npino, nleaf, nlen);
 if(nino){
  xino_t nin;
  if(!read_inode(d, e, nino, &nin)) return false;
  bool nisdir = (nin.mode & 0xF000) == 0x4000;
  if(oisdir != nisdir) return false;
  if(!ext2_unlink(d, e, newpath)) return false;
  /* parents may have changed link counts: re-read them */
  if(!walk(d, e, oparent, &opino, &opin)) return false;
  if(!walk(d, e, nparent, &npino, &npin)) return false;
 }
 u32 removed = 0;
 if(!dir_remove(d, e, opino, oleaf, olen, &removed) || removed != oino) return false;
 if(!dir_add(d, e, npino, nleaf, nlen, oino, ftype_of(oin.mode))){
  dir_add(d, e, opino, oleaf, olen, oino, ftype_of(oin.mode));   /* best-effort rollback */
  return false;
 }
 if(oisdir && opino != npino){
  /* The moved directory's ".." must name the new parent, and the
   * parent link counts shift by one each. */
  u32 pb = map_block(d, e, &oin, 0);
  if(pb && rd_block(d, e, pb, xb1)){
   u32 off = 0;
   while(off + 8 <= e->block_size){
    u8* en = xb1 + off;
    u32 reclen = rd16(en + 4), enl = en[6];
    if(reclen < 8 || (reclen & 3)) break;
    if(enl == 2 && en[8] == '.' && en[9] == '.'){ wr32(en + 0, npino); wr_block(d, e, pb, xb1); break; }
    off += reclen;
   }
  }
  if(opin.links > 1) opin.links--;
  npin.links++;
  if(!persist_inode(d, e, opino, &opin, false)) return false;
  if(!persist_inode(d, e, npino, &npin, false)) return false;
 }
 dev_flush(d);
 return true;
}

bool ext2_chmod(block_device_t* d, const ext2_info_t* e, const char* path, u32 mode){
 u32 ino;
 xino_t in;
 if(!walk(d, e, path, &ino, &in)) return false;
 in.mode = (u16)((in.mode & 0xF000) | (mode & 0xFFF));
 return persist_inode(d, e, ino, &in, false);
}

bool ext2_chown(block_device_t* d, const ext2_info_t* e, const char* path, bool follow, u32 uid, u32 gid){
 u32 ino;
 xino_t in;
 if(!walk_f(d, e, path, follow, 0, &ino, &in)) return false;
 u32 blk, off;
 if(!inode_loc(d, e, ino, &blk, &off)) return false;
 if(!rd_block(d, e, blk, xb1)) return false;
 u8* p = xb1 + off;
 if(uid != (u32)-1){ wr16(p + 2, (u16)uid); wr16(p + 120, (u16)(uid >> 16)); }
 if(gid != (u32)-1){ wr16(p + 24, (u16)gid); wr16(p + 122, (u16)(gid >> 16)); }
 wr32(p + 12, (u32)rtc_epoch_now());
 return wr_block(d, e, blk, xb1);
}

bool ext2_utimens(block_device_t* d, const ext2_info_t* e, const char* path, bool follow, u64 atime, u64 mtime){
 u32 ino;
 xino_t in;
 if(!walk_f(d, e, path, follow, 0, &ino, &in)) return false;
 u32 blk, off;
 if(!inode_loc(d, e, ino, &blk, &off)) return false;
 if(!rd_block(d, e, blk, xb1)) return false;
 u8* p = xb1 + off;
 if(atime != (u64)-1) wr32(p + 8, (u32)atime);
 if(mtime != (u64)-1) wr32(p + 16, (u32)mtime);
 wr32(p + 12, (u32)rtc_epoch_now());
 return wr_block(d, e, blk, xb1);
}

/* ================= formatter (o81: installer data volumes) =================
 * Minimal ext2 formatter producing exactly the layout this driver
 * (and e2fsck) expects: 4K blocks, 256B inodes, filetype dirents, no
 * backup superblocks, root + lost+found only. Group metadata sits at
 * the start of each 32768-block group span (group 0 also carries the
 * superblock block and the group descriptor block). */
bool ext2_format(block_device_t* d, u32 serial){
 if(!d || !d->write) return false;
 xcache_clear();   /* a previous filesystem on this device must not leave stale cached blocks behind */
 u32 blocks = (u32)(d->block_count / 8);
 if(blocks < 4096) return false;
 ext2_info_t e;
 e.block_size = 4096;
 e.blocks_count = blocks;
 e.inodes_per_group = 8192;
 e.blocks_per_group = 32768;
 e.groups = (blocks + 32767) / 32768;
 if(e.groups > 8192) return false;             /* o102: GDT cap 64 blocks -> volumes to 1 TiB (blocks is u32) */
 const u32 gdt_blocks = (e.groups * 32 + 4095) / 4096;   /* o102: multi-block GDT; the reader already walks it (gd_first_block + off/block_size). Was: groups>128 rejected outright, so any data partition over ~16 GiB failed format - the 2026-11-01 NAS 32 GiB install failure. */
 e.inodes_count = e.groups * 8192;
 e.inode_size = 256;
 e.gd_first_block = 1;
 e.first_ino = 11;
 e.incompat = 0x2;
 const u32 itable_blocks = 512;                /* 8192 inodes * 256B / 4096 */
 u32 now = (u32)rtc_epoch_now();
 u32 free_blocks_total = 0;

 /* Group descriptors (blocks 1..gdt_blocks) + per-group bitmaps and
  * inode tables. Group 0 layout shifts with the GDT size: block 0 is
  * the superblock, then the GDT, then bitmaps and the inode table. */
 for(u32 gb = 0; gb < gdt_blocks; gb++){
  for(u32 i = 0; i < 4096; i++) xb1[i] = 0;
  for(u32 gi = 0; gi < 128; gi++){
   u32 g = gb * 128 + gi;
   if(g >= e.groups) break;
   u32 base = g * 32768;
   u32 span = blocks - base;
   if(span > 32768) span = 32768;
   u32 bb, ib, it;
   u32 meta;                                     /* metadata blocks in this group */
   if(g == 0){ bb = 1 + gdt_blocks; ib = bb + 1; it = ib + 1; meta = it + itable_blocks; }
   else { bb = base; ib = base + 1; it = base + 2; meta = 2 + itable_blocks; }
   if(span < meta + 2) return false;
   u32* gd = (u32*)(xb1 + gi * 32);
   gd[0] = bb; gd[1] = ib; gd[2] = it;
   u32 used = meta + (g == 0 ? 2 : 0);           /* + root and lost+found blocks */
   u16* gdw = (u16*)(xb1 + gi * 32);
   gdw[6] = (u16)(span - used);                  /* bg_free_blocks_count */
   gdw[7] = (u16)(8192 - (g == 0 ? 11 : 0));      /* bg_free_inodes_count */
   gdw[8] = (u16)(g == 0 ? 2 : 0);               /* bg_used_dirs_count */
   free_blocks_total += span - used;
  }
  if(!wr_block(d, &e, 1 + gb, xb1)) return false;
 }

 for(u32 g = 0; g < e.groups; g++){
  u32 base = g * 32768;
  u32 span = blocks - base;
  if(span > 32768) span = 32768;
  u32 bb, ib, it;
  u32 meta;
  if(g == 0){ bb = 1 + gdt_blocks; ib = bb + 1; it = ib + 1; meta = it + itable_blocks; }
  else { bb = base; ib = base + 1; it = base + 2; meta = 2 + itable_blocks; }
  /* block bitmap: metadata (+ root/lost+found in g0) used; tail beyond
   * the volume end marked used, as e2fsck requires of the padding. */
  for(u32 i = 0; i < 4096; i++) xb1[i] = 0;
  u32 used = meta + (g == 0 ? 2 : 0);
  for(u32 i = 0; i < used; i++) xb1[i / 8] |= (u8)(1u << (i % 8));
  for(u32 i = span; i < 32768; i++) xb1[i / 8] |= (u8)(1u << (i % 8));
  if(!wr_block(d, &e, bb, xb1)) return false;
  /* inode bitmap: group 0 has inodes 1..11 allocated */
  for(u32 i = 0; i < 4096; i++) xb1[i] = 0;
  if(g == 0) for(u32 i = 0; i < 11; i++) xb1[i / 8] |= (u8)(1u << (i % 8));
  if(!wr_block(d, &e, ib, xb1)) return false;
  /* inode table: zeroed */
  for(u32 b = 0; b < itable_blocks; b++)
   if(!wr_block(d, &e, it + b, xzero)) return false;
 }

 /* Root (inode 2) and lost+found (inode 11) records + their blocks. */
 u32 root_blk = 3 + gdt_blocks + itable_blocks;   /* group 0's inode table end (516 when gdt_blocks == 1) */
 u32 lf_blk = root_blk + 1;                    /* 517 */
 for(u32 i = 0; i < 4096; i++) xb1[i] = 0;
 {
  u8* r = xb1 + 256;                            /* inode 2 slot */
  wr16(r + 0, 040755); wr32(r + 4, 4096);
  wr32(r + 8, now); wr32(r + 12, now); wr32(r + 16, now);
  wr16(r + 26, 3); wr32(r + 28, 8); wr32(r + 40, root_blk);
  u8* l = xb1 + 2560;                           /* inode 11 slot */
  wr16(l + 0, 040700); wr32(l + 4, 4096);
  wr32(l + 8, now); wr32(l + 12, now); wr32(l + 16, now);
  wr16(l + 26, 2); wr32(l + 28, 8); wr32(l + 40, lf_blk);
 }
 if(!wr_block(d, &e, root_blk - itable_blocks, xb1)) return false;   /* group 0's first inode-table block (was hardcoded 4: only right while gdt_blocks == 1) */
 for(u32 i = 0; i < 4096; i++) xb1[i] = 0;
 put_dirent(xb1, 2, 12, ".", 1, 2, true);
 put_dirent(xb1 + 12, 2, 12, "..", 2, 2, true);
 put_dirent(xb1 + 24, 11, (u16)(4096 - 24), "lost+found", 10, 2, true);
 if(!wr_block(d, &e, root_blk, xb1)) return false;
 for(u32 i = 0; i < 4096; i++) xb1[i] = 0;
 put_dirent(xb1, 11, 12, ".", 1, 2, true);
 put_dirent(xb1 + 12, 2, (u16)(4096 - 12), "..", 2, 2, true);
 if(!wr_block(d, &e, lf_blk, xb1)) return false;

 /* Superblock at offset 1024 inside block 0. */
 for(u32 i = 0; i < 4096; i++) xb1[i] = 0;
 u8* sb = xb1 + 1024;
 wr32(sb + 0, e.inodes_count);
 wr32(sb + 4, blocks);
 wr32(sb + 12, free_blocks_total);
 wr32(sb + 16, e.inodes_count - 11);
 wr32(sb + 24, 2);                             /* s_log_block_size */
 wr32(sb + 28, 2);                             /* s_log_frag_size */
 wr32(sb + 32, 32768);                         /* s_blocks_per_group */
 wr32(sb + 36, 32768);                         /* s_frags_per_group */
 wr32(sb + 40, 8192);                          /* s_inodes_per_group */
 wr32(sb + 44, now);                           /* s_mtime */
 wr32(sb + 48, now);                           /* s_wtime */
 wr16(sb + 54, 0xFFFF);                        /* s_max_mnt_count = -1 */
 wr16(sb + 56, 0xEF53);                        /* s_magic */
 wr16(sb + 58, 1);                             /* s_state: cleanly unmounted */
 wr32(sb + 76, 1);                             /* s_rev_level: dynamic (first_ino/inode_size valid) */
 wr32(sb + 84, 11);                            /* s_first_ino */
 wr16(sb + 88, 256);                           /* s_inode_size */
 wr32(sb + 96, 0x2);                           /* o130: s_feature_incompat: filetype (was written at 100, the ro_compat slot, colliding with o124's LARGE_FILE bit) */
 wr32(sb + 104 + 0, serial);                   /* uuid from the volume serial */
 wr32(sb + 104 + 4, serial ^ 0xA17C05u);
 { const char* vn = "Alex OS Data"; for(u32 i = 0; i < 12; i++) sb[120 + i] = (u8)vn[i]; }
 if(!wr_block(d, &e, 0, xb1)) return false;
 dev_flush(d);
 return true;
}

/* ================= P7/o119: fsck-lite =================
 * Mount-time consistency pass over the ext2 volume:
 *   - directory scan collects the set of referenced inodes;
 *   - referenced inodes whose bitmap bit is clear get it set
 *     (a live inode marked free could be reallocated);
 *   - every used inode's block pointers are refcounted;
 *   - a block referenced but marked free gets marked used
 *     (the dangerous direction - prevents double allocation);
 *   - a block marked used but referenced by nothing (and not
 *     filesystem metadata) is a leak: freed (crash leftovers of
 *     the ordered write paths land here, by design);
 *   - double-referenced blocks and orphan inodes are reported;
 *     orphan inodes (used, unreferenced, links > 0 - an unlink
 *     interrupted between dir_remove and free_inode) are
 *     completed: their refcount contribution is removed and the
 *     inode bit cleared, so the leak pass frees their blocks;
 *   - group/superblock free counts are recomputed from the
 *     bitmaps and rewritten when drifted.
 * Repairs happen only when `repair` is set. One [FSCK] line is
 * printed either way. Returns false when the pass was skipped
 * (oversized volume or allocation failure) - never fatal. */
#define FSCK_META 0xFF
static u8* fsck_rc;            /* per-block refcount, FSCK_META = metadata */
static u8* fsck_refino;        /* bitmap: inode referenced by a dirent */
static u8* fsck_scanned;       /* bitmap: directory already scanned */
static block_device_t* fsck_d;
static const ext2_info_t* fsck_e;
static bool fsck_scan_ok;

static bool fsck_bit(const u8* bm, u32 i){ return (bm[i / 8] >> (i % 8)) & 1; }
static void fsck_setbit(u8* bm, u32 i){ bm[i / 8] |= (u8)(1u << (i % 8)); }
static void fsck_clrbit(u8* bm, u32 i){ bm[i / 8] &= (u8)~(1u << (i % 8)); }

static void fsck_count_blocks(const xino_t* in, int delta){
 const ext2_info_t* e = fsck_e;
 if((in->mode & 0xF000) == 0xA000 && in->size < 60) return;   /* fast symlink: block[] is text */
 for(u32 i = 0; i < 12; i++){
  u32 b = in->block[i];
  if(b && b < e->blocks_count && fsck_rc[b] != FSCK_META){
   if(delta > 0){ if(fsck_rc[b] < 0xFE) fsck_rc[b]++; }
   else if(fsck_rc[b] > 0 && fsck_rc[b] != FSCK_META) fsck_rc[b]--;
  }
 }
 u32 ppb = e->block_size / 4;
 if(in->block[12] && rd_block(fsck_d, e, in->block[12], xtb)){
  for(u32 j = 0; j < ppb; j++){
   u32 b = rd32(xtb + j * 4);
   if(b && b < e->blocks_count && fsck_rc[b] != FSCK_META){
    if(delta > 0){ if(fsck_rc[b] < 0xFE) fsck_rc[b]++; }
    else if(fsck_rc[b] > 0) fsck_rc[b]--;
   }
  }
 }
 if(in->block[13] && rd_block(fsck_d, e, in->block[13], xtb2)){
  for(u32 oi = 0; oi < ppb; oi++){
   u32 inner = rd32(xtb2 + oi * 4);
   if(!inner || !rd_block(fsck_d, e, inner, xtb)) continue;
   for(u32 k = 0; k < ppb; k++){
    u32 b = rd32(xtb + k * 4);
    if(b && b < e->blocks_count && fsck_rc[b] != FSCK_META){
     if(delta > 0){ if(fsck_rc[b] < 0xFE) fsck_rc[b]++; }
     else if(fsck_rc[b] > 0) fsck_rc[b]--;
    }
   }
  }
 }
 if(in->block[14] && rd_block(fsck_d, e, in->block[14], xib2)){   /* o124: triple data walk (outer xib2, mid xtb2, leaf xtb) */
  for(u32 t = 0; t < ppb; t++){
   u32 mid = rd32(xib2 + t * 4);
   if(!mid || !rd_block(fsck_d, e, mid, xtb2)) continue;
   for(u32 j = 0; j < ppb; j++){
    u32 leaf = rd32(xtb2 + j * 4);
    if(!leaf || !rd_block(fsck_d, e, leaf, xtb)) continue;
    for(u32 k = 0; k < ppb; k++){
     u32 b = rd32(xtb + k * 4);
     if(b && b < e->blocks_count && fsck_rc[b] != FSCK_META){
      if(delta > 0){ if(fsck_rc[b] < 0xFE) fsck_rc[b]++; }
      else if(fsck_rc[b] > 0) fsck_rc[b]--;
     }
    }
   }
  }
 }
 /* the indirect blocks themselves are referenced too */
 if(delta != 0){
  u32 inds[3]; u32 ni = 0;
  if(in->block[12]) inds[ni++] = in->block[12];
  if(in->block[13]){ inds[ni++] = in->block[13]; }
  if(in->block[14]){ inds[ni++] = in->block[14]; }
  for(u32 t = 0; t < ni; t++){
   u32 b = inds[t];
   if(b < e->blocks_count && fsck_rc[b] != FSCK_META){
    if(delta > 0){ if(fsck_rc[b] < 0xFE) fsck_rc[b]++; }
    else if(fsck_rc[b] > 0) fsck_rc[b]--;
   }
  }
  if(in->block[13] && rd_block(fsck_d, e, in->block[13], xtb2))
   for(u32 oi = 0; oi < ppb; oi++){
    u32 inner = rd32(xtb2 + oi * 4);
    if(inner && inner < e->blocks_count && fsck_rc[inner] != FSCK_META){
     if(delta > 0){ if(fsck_rc[inner] < 0xFE) fsck_rc[inner]++; }
     else if(fsck_rc[inner] > 0) fsck_rc[inner]--;
    }
   }
  if(in->block[14] && rd_block(fsck_d, e, in->block[14], xtb2))   /* o124: triple chain blocks themselves */
   for(u32 oi = 0; oi < ppb; oi++){
    u32 mid = rd32(xtb2 + oi * 4);
    if(!mid) continue;
    if(mid < e->blocks_count && fsck_rc[mid] != FSCK_META){
     if(delta > 0){ if(fsck_rc[mid] < 0xFE) fsck_rc[mid]++; }
     else if(fsck_rc[mid] > 0) fsck_rc[mid]--;
    }
    if(!rd_block(fsck_d, e, mid, xtb)) continue;
    for(u32 li = 0; li < ppb; li++){
     u32 leaf = rd32(xtb + li * 4);
     if(leaf && leaf < e->blocks_count && fsck_rc[leaf] != FSCK_META){
      if(delta > 0){ if(fsck_rc[leaf] < 0xFE) fsck_rc[leaf]++; }
      else if(fsck_rc[leaf] > 0) fsck_rc[leaf]--;
     }
    }
   }
 }
}

/* i_file_acl (inode offset 104) names a dedicated extended-
 * attribute block owned by the inode but invisible in block[].
 * mke2fs -d images carry ~1900 of them; they must be refcounted
 * or the leak pass would free live EA blocks. */
static u32 fsck_acl_block(u32 ino){
 u32 blk, off;
 if(!inode_loc(fsck_d, fsck_e, ino, &blk, &off)) return 0;
 if(!rd_block(fsck_d, fsck_e, blk, xb1)) return 0;
 return rd32(xb1 + off + 104);
}
static void fsck_count_acl(u32 ino, int delta){
 u32 b = fsck_acl_block(ino);
 if(!b || b >= fsck_e->blocks_count || fsck_rc[b] == FSCK_META) return;
 if(delta > 0){ if(fsck_rc[b] < 0xFE) fsck_rc[b]++; }
 else if(fsck_rc[b] > 0) fsck_rc[b]--;
}

static u32 fsck_entries;
static void fsck_scan_dir(u32 ino, u32 depth){
 const ext2_info_t* e = fsck_e;
 if(depth > 48){ fsck_scan_ok = false; return; }   /* pruned: orphan repairs stay off */
 if(fsck_bit(fsck_scanned, ino)) return;
 fsck_setbit(fsck_scanned, ino);
 xino_t in;
 if(!read_inode(fsck_d, e, ino, &in)) return;
 if((in.mode & 0xF000) != 0x4000) return;
 u32 nblocks = (u32)((in.size + e->block_size - 1) / e->block_size);
 for(u32 lb = 0; lb < nblocks; lb++){
  u32 pb = map_block(fsck_d, e, &in, lb);
  if(!pb || !rd_block(fsck_d, e, pb, xtb)) continue;
  u32 off = 0;
  while(off + 8 <= e->block_size){
   u8* en = xtb + off;
   u32 ei = rd32(en + 0), reclen = rd16(en + 4), nlen = en[6];
   if(reclen < 8 || (reclen & 3)) break;
   off += reclen;
   if(!ei || ei > e->inodes_count) continue;
   if(nlen == 1 && en[8] == '.') continue;
   if(nlen == 2 && en[8] == '.' && en[9] == '.') continue;
   fsck_setbit(fsck_refino, ei);
   if(++fsck_entries > 200000){ fsck_scan_ok = false; return; }
   xino_t ch;
   if(read_inode(fsck_d, e, ei, &ch) && (ch.mode & 0xF000) == 0x4000){
    fsck_scan_dir(ei, depth + 1);
    if(!rd_block(fsck_d, e, pb, xtb)) break;   /* recursion staged its own blocks in xtb */
   }
  }
 }
}

bool ext2_fsck_lite(block_device_t* d, const ext2_info_t* e, bool repair, ext2_fsck_t* out){
 ext2_fsck_t c;
 for(u32 i = 0; i < sizeof c; i++) ((u8*)&c)[i] = 0;
 if(out) *out = c;
 if(!d || !e || e->blocks_count == 0 || e->blocks_count > (16u << 20)) return false;
 fsck_rc = (u8*)kmalloc(e->blocks_count);
 u32 ibm_bytes = e->inodes_count / 8 + 1;
 fsck_refino = (u8*)kmalloc(ibm_bytes);
 fsck_scanned = (u8*)kmalloc(ibm_bytes);
 if(!fsck_rc || !fsck_refino || !fsck_scanned){
  if(fsck_rc) kfree(fsck_rc);
  if(fsck_refino) kfree(fsck_refino);
  if(fsck_scanned) kfree(fsck_scanned);
  return false;
 }
 for(u32 i = 0; i < e->blocks_count; i++) fsck_rc[i] = 0;
 for(u32 i = 0; i < ibm_bytes; i++){ fsck_refino[i] = 0; fsck_scanned[i] = 0; }
 fsck_d = d; fsck_e = e; fsck_scan_ok = true; fsck_entries = 0;
 u32 bs = e->block_size, fdb = (bs == 1024) ? 1 : 0;
 /* metadata: superblock/GDT region + per-group bitmaps/tables */
 u32 gdt_blocks = (e->groups * 32 + bs - 1) / bs;
 for(u32 b = 0; b < e->gd_first_block + gdt_blocks && b < e->blocks_count; b++) fsck_rc[b] = FSCK_META;
 for(u32 g = 0; g < e->groups; g++){
  u32 goff;
  if(!gd_load(d, e, g, &goff)) continue;
  u32 bb = rd32(xb1 + goff + 0), ib = rd32(xb1 + goff + 4), it = rd32(xb1 + goff + 8);
  u32 it_blocks = (e->inodes_per_group * e->inode_size + bs - 1) / bs;
  if(bb && bb < e->blocks_count) fsck_rc[bb] = FSCK_META;
  if(ib && ib < e->blocks_count) fsck_rc[ib] = FSCK_META;
  for(u32 t = 0; t < it_blocks; t++)
   if(it + t < e->blocks_count) fsck_rc[it + t] = FSCK_META;
 }
 /* sparse-super backup superblock + GDT copies sit at the head
  * of backup groups; mark the head of EVERY group (a couple of
  * blocks per group at most) as metadata so the leak pass never
  * frees them. Over-marking is the safe direction. */
 for(u32 g = 0; g < e->groups; g++)
  for(u32 t = 0; t <= gdt_blocks; t++){
   u32 b = g * e->blocks_per_group + fdb + t;
   if(b < e->blocks_count) fsck_rc[b] = FSCK_META;
  }
 /* (1) directory scan -> referenced inode set */
 fsck_setbit(fsck_refino, 2);
 fsck_scan_dir(2, 0);
 /* (2) referenced inodes must have their bitmap bit set */
 if(repair){
  for(u32 g = 0; g < e->groups; g++){
   u32 goff;
   if(!gd_load(d, e, g, &goff)) continue;
   u32 ib = rd32(xb1 + goff + 4);
   if(!ib || !rd_block(d, e, ib, xtb)) continue;
   bool dirty = false;
   for(u32 i = 0; i < e->inodes_per_group; i++){
    u32 ino = g * e->inodes_per_group + i + 1;
    if(ino > e->inodes_count) break;
    if(fsck_bit(fsck_refino, ino) && !fsck_bit(xtb, i)){ fsck_setbit(xtb, i); dirty = true; c.ino_fixed++; }
   }
   if(dirty) wr_block(d, e, ib, xtb);
  }
 }
 /* (3) inode walk -> refcounts, drift, orphan candidates */
 static u32 orphans[512];
 u32 norph = 0;
 for(u32 g = 0; g < e->groups; g++){
  u32 goff;
  if(!gd_load(d, e, g, &goff)) continue;
  u32 ib = rd32(xb1 + goff + 4);
  if(!ib || !rd_block(d, e, ib, xbm)) continue;
  bool dirty = false;
  for(u32 i = 0; i < e->inodes_per_group; i++){
   u32 ino = g * e->inodes_per_group + i + 1;
   if(ino > e->inodes_count) break;
   if(!fsck_bit(xbm, i)) continue;
   xino_t xi;
   if(!read_inode(d, e, ino, &xi)) continue;
   c.inodes_scanned++;
   if(xi.mode == 0){
    if(repair && ino >= e->first_ino){ fsck_clrbit(xbm, i); dirty = true; }
    c.drift_inodes++;
    continue;
   }
   if(xi.links == 0 && !fsck_bit(fsck_refino, ino)){
    /* deleted inode whose free never completed: skip its blocks;
       the leak pass below frees them, the bit clear completes it */
    if(repair){ fsck_clrbit(xbm, i); dirty = true; }
    c.orphans_freed++;
    continue;
   }
   fsck_count_blocks(&xi, +1);
   fsck_count_acl(ino, +1);
   if(fsck_scan_ok && xi.links > 0 && ino >= e->first_ino && !fsck_bit(fsck_refino, ino)){
    if(norph < 512) orphans[norph++] = ino;
    else c.orphans_held++;
   }
  }
  if(dirty) wr_block(d, e, ib, xbm);
 }
 /* (4) complete recorded orphans: drop their refcounts + bits */
 if(repair && fsck_scan_ok){
  for(u32 oi = 0; oi < norph; oi++){
   u32 ino = orphans[oi];
   xino_t xi;
   if(!read_inode(d, e, ino, &xi)) continue;
   fsck_count_blocks(&xi, -1);
   fsck_count_acl(ino, -1);
   u32 g = (ino - 1) / e->inodes_per_group, i = (ino - 1) % e->inodes_per_group;
   u32 goff;
   if(!gd_load(d, e, g, &goff)) continue;
   u32 ib = rd32(xb1 + goff + 4);
   if(ib && rd_block(d, e, ib, xtb) && fsck_bit(xtb, i)){
    fsck_clrbit(xtb, i);
    wr_block(d, e, ib, xtb);
    c.orphans_freed++;
   }
  }
 }
 /* (5) block bitmap pass + group/superblock recount */
 u32 total_free = 0;
 for(u32 g = 0; g < e->groups; g++){
  u32 goff;
  if(!gd_load(d, e, g, &goff)) continue;
  u32 bb = rd32(xb1 + goff + 0);
  if(!bb || !rd_block(d, e, bb, xtb)) continue;
  bool dirty = false;
  u32 freen = 0;
  for(u32 i = 0; i < e->blocks_per_group; i++){
   u32 rel = g * e->blocks_per_group + i;
   if(rel + fdb >= e->blocks_count) break;
   u32 b = rel + fdb;
   bool bit = fsck_bit(xtb, i);
   if(fsck_rc[b] == FSCK_META){ if(!bit) freen++; continue; }
   if(fsck_rc[b] > 0 && !bit){
    if(repair){ fsck_setbit(xtb, i); dirty = true; bit = true; }
    c.ref_fixed++;
   } else if(fsck_rc[b] == 0 && bit){
    if(repair){ fsck_clrbit(xtb, i); dirty = true; bit = false; }
    c.leaks_freed++;
   }
   if(fsck_rc[b] > 1) c.dbl_ref++;
   if(!bit) freen++;
  }
  if(dirty) wr_block(d, e, bb, xtb);
  total_free += freen;
  if(repair){
   if(!gd_load(d, e, g, &goff)) continue;
   if(rd16(xb1 + goff + 12) != (u16)freen){
    wr16(xb1 + goff + 12, (u16)freen);
    u32 gblk = e->gd_first_block + (g * 32) / bs;
    if(wr_block(d, e, gblk, xb1)) c.gd_fixed++;
   }
  }
 }
 /* free-inode recount per group */
 for(u32 g = 0; g < e->groups; g++){
  u32 goff;
  if(!gd_load(d, e, g, &goff)) continue;
  u32 ib = rd32(xb1 + goff + 4);
  if(!ib || !rd_block(d, e, ib, xtb)) continue;
  u32 freen = 0;
  for(u32 i = 0; i < e->inodes_per_group; i++){
   u32 ino = g * e->inodes_per_group + i + 1;
   if(ino > e->inodes_count) break;
   if(!fsck_bit(xtb, i)) freen++;
  }
  if(repair && gd_load(d, e, g, &goff) && rd16(xb1 + goff + 14) != (u16)freen){
   wr16(xb1 + goff + 14, (u16)freen);
   u32 gblk = e->gd_first_block + (g * 32) / bs;
   if(wr_block(d, e, gblk, xb1)) c.gd_fixed++;
  }
 }
 if(repair){
  /* superblock free-block total (sector I/O, like sb_bump_free) */
  static u8 xsb2[1024];
  if(d->read(d, 2, 2, xsb2) && rd32(xsb2 + 12) != total_free){
   wr32(xsb2 + 12, total_free);
   if(d->write(d, 2, 2, xsb2)){ xcache_inval(d->id, 0); xcache_inval(d->id, 1); }
  }
 }
 serial_text("[FSCK] ino scan="); serial_hex32(c.inodes_scanned);
 serial_text(" ref-fixed="); serial_hex32(c.ref_fixed);
 serial_text(" leaks="); serial_hex32(c.leaks_freed);
 serial_text(" dbl="); serial_hex32(c.dbl_ref);
 serial_text(" orphans="); serial_hex32(c.orphans_freed);
 serial_text(" ino-fixed="); serial_hex32(c.ino_fixed);
 serial_text(" gd-fixed="); serial_hex32(c.gd_fixed);
 serial_text("\r\n");
 if(out) *out = c;
 kfree(fsck_rc); kfree(fsck_refino); kfree(fsck_scanned);
 fsck_rc = 0; fsck_refino = 0; fsck_scanned = 0;
 return true;
}
