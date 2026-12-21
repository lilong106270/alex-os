#include "process.h"
#include "spinlock.h"
#include "lx.h"
#include "rng.h"
#include "version.h"
#include "memory.h"
#include "paging.h"
#include "sched.h"
#include "input_dev.h"
#include "mouse.h"
#include "virtio_input.h"
#include "ehci.h"
#include "uhci.h"
#include "keycode.h"
#include "serial.h"
#include "vfs.h"
#include "fs.h"
#include "rtc.h"
#include "hpet.h"   /* o104hunt: hpet_counter/hpet_per10 for sub-tick clock resolution */
#include "desktop.h"
#include "net.h"

#define USER_BASE 0x0000400000000000ULL
#define USER_LIMIT (USER_BASE + 0x10000000ULL)     /* 256 MiB user window */
#define LX_ARENA_BASE (USER_BASE + 0x40000000ULL)  /* O59: mmap arena starts at +1 GiB */
#define LX_ARENA_HI   (USER_BASE + (64ULL << 30))  /* O59: lx VA ceiling +64 GiB (bionic/scudo expect a wide VA space) */
#define USER_STACK_TOP (USER_BASE + 0x1000000ULL)  /* stack grows down from here */
#define USER_STACK_PAGES 64   /* O50: 256 KiB initial stack (Rust main threads) */
#define LX_STACK_PHYS_MAX 256   /* cap on recorded per-proc stack pages; the sbx renderer runs 256 (1 MiB) for the 768 KiB JS budget, everyone else stays at USER_STACK_PAGES */
#define LX_STACK_TOP USER_STACK_TOP   /* O38: Linux procs live in the user window (see load branch) */
#define MAX_PROC_FRAMES 262144   /* A-7: 2048; raised 2026-10-26 to 16384 (bionic child ~6000 frames); raised o90 to 65536: a Go build parent touches >64MB of live pages during a from-source stdlib build and the 16384 cap filled mid-build. Raised o91 to 262144: a rustc build maps >256MB (librustc_driver 69MB + libLLVM 124MB + libicudata 31MB of eager-filled segments alone are ~61K pages) and the 65536 cap filled during library load (ld.so 'failed to map segment'). Cost is 2MB BSS per proc slot x16 = 32MB, acceptable. The registry is a teardown bookkeeping limit, not a semantic one. */
#define MAXPROCS 48   /* H3: was 32 (o104: was 16). Measured peak 8/32 with 5 LX renderers + eviction churn (H3 probe, 2026-11-20); 48 = 6x browser peak, room for a watchdog + LTP-style fork bursts. Cost +32MB BSS (2MB/proc slot). */
#define LX_PATH_BUF 4097   /* o228: guest path buffers carry PATH_MAX (4096) + NUL - the pre-o228 128 caps truncated or EFAULTed long paths */

#define PG_P 0x1ULL
#define PG_RW 0x2ULL
#define PG_U 0x4ULL

typedef struct { u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff; u32 flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx; } elf64_hdr;
typedef struct { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; } elf64_phdr;

/* A user process: an ELF image in its own page tables, running as a
   sched thread whose saved frame IS the ring-3 entry frame. Traps
   (syscall/fault/timer) arrive on the shared RSP0 stack; the scheduler
   copies frames in and out of the TCB, so several processes can be
   alive at once and the shell spawns + waits instead of running the
   program itself. */
/* A file endpoint behind a user fd (fds 0..10 share one table):
   kind 0 empty, 1 console-in (keyboard), 2 console-out (tty),
   3 vfs file, 4 pipe read end, 5 pipe write end. `owned` matters for
   vfs endpoints: an endpoint inherited by a child (spawn2/dup2) is
   shared and must not vfs_close the parent's descriptor. Pipe ends
   are refcounted inside the pipe object instead. */
typedef struct { u8 kind; int vfd; int pipe; u8 owned; u8 nb; u8 cx; int own; int asig; int ownt; u8 asy; u8 opath; } ep_t;   /* opath: O_PATH fd (o104hunt) - content syscalls on it must EBADF */   /* own/asig/ownt: F_SETOWN(_EX)/F_SETSIG state (o104); asy: O_ASYNC (FASYNC) */   /* nb: O_NONBLOCK (O47); cx: FD_CLOEXEC (A-7). pipe: pipe/unix index for PIPE/UNIX eps; read pos for SYNTH; getdents cursor for VFS dirs - o96: was u8, wrapped at 256 and wedged readdir on >255-entry dirs (the o90 Go hang) */
#define EP_EMPTY 0
#define EP_KBD 1
#define EP_TTY 2
#define EP_VFS 3
#define EP_PIPE_R 4
#define EP_PIPE_W 5
#define EP_SOCK_TCP 6
#define EP_SOCK_UDP 7
#define EP_EPOLL    8
#define EP_EVENTFD  9
#define EP_TIMERFD  10
#define EP_UNIX     11
#define EP_BINDER   12   /* A-8: /dev/binder */
#define EP_NULL     13   /* A-9: /dev/null (vfd 0) and /dev/zero (vfd 1) */
#define EP_SYNTH    14   /* A-9: synthetic /proc/self files; vfd = content id, pipe = read offset */
#define EP_MEMFD    15   /* P1: memfd_create; vfd = lx_mfds index */
#define EP_SIGNALFD 16   /* P1: signalfd; vfd = lx_sfds index */
#define EP_INOTIFY  17   /* P1: inotify; vfd = lx_inos index */
#define EP_UX       18   /* o93: named AF_UNIX socket; vfd = uxs index */
#define EP_NL       19   /* o94: AF_NETLINK socket; vfd = nls index */
#define EP_PTYM     20   /* o123: pty master; vfd = lx_ptys index */
#define EP_PTYS     21   /* o123: pty slave; vfd = lx_ptys index */

/* O47: epoll instances, eventfds and timerfds are small static tables;
 * the fd's vfd is the table index. epoll is level-triggered by default
 * and edge-triggered for entries with EPOLLET (prev_ready edge memory),
 * matching what mio/tokio rely on. */
typedef struct { bool used; int fd; u32 events; u64 data; bool prev; } epitem_t;
typedef struct { bool inuse; int refs; epitem_t items[24]; } epinst_t;
static epinst_t lx_epolls[3];
typedef struct { bool inuse; int refs; u64 counter; } lxefd_t;
static lxefd_t lx_efds[4];
/* P1: memfd_create backing store. A slot IS the file description (shared
 * by dup/fork through refs, like lx_efds): byte buffer grown on demand,
 * per-slot file offset, F_SEAL_* bits. Sealing defaults to F_SEAL_SEAL
 * unless MFD_ALLOW_SEALING was given, matching Linux. */
typedef struct { bool inuse; int refs; u8* buf; u64 cap; u64 size; u64 pos; u32 seals; bool sealing; char name[16]; u64* frames; u64 nframes; } lxmfd_t;
#define LX_MFD_MAX 64   /* o113: was 8 - a GTK session churns memfds
   (window pools per resize + cursor pool on every pointer enter);
   exhaustion made memfd_create fail inside GDK's cursor path,
   which then NULL-derefed at +0x40 and died on button presses */
static lxmfd_t lx_mfds[LX_MFD_MAX];
static void mfd_free_storage(lxmfd_t* m);   /* o107: defined with the memfd helpers below */
/* o106: drop one memfd reference. Shared by ep close semantics and the
 * SCM_RIGHTS queue paths, which hold a ref on behalf of each in-flight
 * passed fd and must release it when the fd is discarded undelivered. */
static void lx_mfd_unref(int idx){ if(idx < 0 || idx >= LX_MFD_MAX) return; lxmfd_t* m = &lx_mfds[idx]; if(m->refs > 0) m->refs--; if(m->refs == 0 && m->inuse){ mfd_free_storage(m); m->buf = 0; m->size = 0; m->pos = 0; m->inuse = false; } }
typedef struct { bool inuse; int refs; u64 mask; } lxsf_t;
static lxsf_t lx_sfds[4];
/* P1: inotify basics. An instance holds up to 8 watches on canonical
 * paths and a byte FIFO of preformatted inotify_event records. Event
 * sources: lx vfs traffic (open/write/close via lx_notify_file) and the
 * fs metadata wrappers (create/mkdir/unlink/rename). Masks use the
 * Linux IN_* values; records are 16-byte headers plus an 8-aligned
 * NUL-padded name. */
#define INO_NWATCH 8
#define INO_QBYTES 4096
typedef struct { bool used; int wd; char path[LX_PATH_BUF]; u32 mask; } inow_t;   /* o228: path was [128] */
typedef struct { bool inuse; int refs; inow_t w[INO_NWATCH]; u8 q[INO_QBYTES]; u32 qh; u32 qt; bool ovf; } inoinst_t;
static inoinst_t lx_inos[3];
static u32 ino_cookie_ctr;
static void ino_push(inoinst_t* I, int wd, u32 ev, u32 cookie, const char* name){
 u32 nl = 0; if(name) while(name[nl]) nl++;
 u32 len = name ? ((nl + 1 + 7) & ~7u) : 0;
 u32 rec = 16 + len;
 u32 used = (I->qt + INO_QBYTES - I->qh) % INO_QBYTES;
 if(rec + 1 > INO_QBYTES - used){ I->ovf = true; return; }
 u8 hdr[16]; *(int*)(hdr + 0) = wd; *(u32*)(hdr + 4) = ev; *(u32*)(hdr + 8) = cookie; *(u32*)(hdr + 12) = len;
 for(u32 i = 0; i < rec; i++){
  u8 c = (i < 16) ? hdr[i] : ((i - 16 < nl) ? (u8)name[i - 16] : 0);
  I->q[I->qt] = c; I->qt = (I->qt + 1) % INO_QBYTES;
 }
}
static void ino_emit_to(inoinst_t* I, inow_t* w, u32 ev, u32 cookie, const char* name){
 if(!((w->mask & ev) || (ev & 0x8000u) || (ev & 0x4000u))) return;   /* caller asked for it, or IN_IGNORED/IN_Q_OVERFLOW */
 ino_push(I, w->wd, ev, cookie, name);
 if(w->mask & 0x80000000u){ ino_push(I, w->wd, 0x8000u, 0, 0); w->used = false; }   /* IN_ONESHOT */
}
static bool ino_split(const char* path, char* parent_out, const char** leaf){
 int last = -1; for(int i = 0; path[i]; i++) if(path[i] == '/') last = i;
 if(last < 0) return false;
 if(last == 0){ parent_out[0] = '/'; parent_out[1] = 0; }
 else { int i = 0; while(i < last){ parent_out[i] = path[i]; i++; } parent_out[i] = 0; }
 *leaf = path + last + 1;
 return **leaf != 0;
}
static bool ino_streq(const char* a, const char* b){ while(*a && *a == *b){ a++; b++; } return *a == *b; }
void lx_notify_file(u32 ev, const char* path){
 char parent[LX_PATH_BUF]; const char* leaf = 0;   /* o228: was [128] and ino_split filled it unbounded - every create/mkdir on a >127-char parent smashed this frame (the o228 hunt: RIP became path bytes) */
 bool hp = ino_split(path, parent, &leaf);
 for(int ii = 0; ii < 3; ii++){ inoinst_t* I = &lx_inos[ii]; if(!I->inuse) continue;
  for(int wi = 0; wi < INO_NWATCH; wi++){ inow_t* w = &I->w[wi]; if(!w->used) continue;
   if(ino_streq(w->path, path)) ino_emit_to(I, w, ev, 0, 0);
   else if(hp && ino_streq(w->path, parent)) ino_emit_to(I, w, ev, 0, leaf);
  }
 }
}
void lx_notify_dir_ev(u32 ev, const char* fullpath, u32 cookie){
 char parent[LX_PATH_BUF]; const char* leaf = 0;   /* o228: was [128], see lx_notify_file */
 if(!ino_split(fullpath, parent, &leaf)) return;
 for(int ii = 0; ii < 3; ii++){ inoinst_t* I = &lx_inos[ii]; if(!I->inuse) continue;
  for(int wi = 0; wi < INO_NWATCH; wi++){ inow_t* w = &I->w[wi]; if(!w->used) continue;
   if(ino_streq(w->path, parent)) ino_emit_to(I, w, ev, cookie, leaf);
  }
 }
}
void lx_notify_delete_self(const char* path){
 for(int ii = 0; ii < 3; ii++){ inoinst_t* I = &lx_inos[ii]; if(!I->inuse) continue;
  for(int wi = 0; wi < INO_NWATCH; wi++){ inow_t* w = &I->w[wi]; if(!w->used) continue;
   if(ino_streq(w->path, path)){ ino_emit_to(I, w, 0x400u, 0, 0); ino_push(I, w->wd, 0x8000u, 0, 0); w->used = false; }
  }
 }
}
static bool ino_starts(const char* s, const char* pfx){ while(*pfx){ if(*s++ != *pfx++) return false; } return true; }
static int ino_len(const char* s){ int n = 0; while(s[n]) n++; return n; }
void lx_notify_rename(const char* op, const char* np){
 u32 ck = ++ino_cookie_ctr;
 lx_notify_dir_ev(0x40, op, ck);   /* IN_MOVED_FROM */
 lx_notify_dir_ev(0x80, np, ck);   /* IN_MOVED_TO */
 for(int ii = 0; ii < 3; ii++){ inoinst_t* I = &lx_inos[ii]; if(!I->inuse) continue;
  for(int wi = 0; wi < INO_NWATCH; wi++){ inow_t* w = &I->w[wi]; if(!w->used) continue;
   if(ino_streq(w->path, op)){
    ino_emit_to(I, w, 0x800u, 0, 0);   /* IN_MOVE_SELF; the watch follows the file */
    int k = 0; while(np[k]){ w->path[k] = np[k]; k++; } w->path[k] = 0;
   } else if(ino_starts(w->path, op) && w->path[ino_len(op)] == '/'){
    char nb[LX_PATH_BUF]; int a = 0; while(np[a] && a < LX_PATH_BUF - 1){ nb[a] = np[a]; a++; }   /* o228: was [128] with an unbounded first copy */
    int b = ino_len(op); bool ok = true;
    while(w->path[b]){ if(a >= LX_PATH_BUF - 2){ ok = false; break; } nb[a++] = w->path[b++]; }
    if(ok){ nb[a] = 0; int k = 0; while(nb[k]){ w->path[k] = nb[k]; k++; } w->path[k] = 0; }
   }
  }
 }
}
#define MFD_MAX_BYTES (16ULL * 1024 * 1024)
/* o107: memfd storage is REAL PMM frames, not a kmalloc byte buffer.
 * The frames belong to the slot alone and are never entered into any
 * process's frame registry, so munmap / exit teardown (which free only
 * registry frames) can never pull them from under another mapper -
 * that is what makes MAP_SHARED on a memfd sound across processes.
 * (Pre-o107 the slot held a kmalloc buffer and mmap copy-in served
 * MAP_SHARED as private; the buf/cap fields remain, unused.) */
static bool mfd_ensure(lxmfd_t* m, u64 need){
 u64 np = (need + 4095) / 4096;
 if(np <= m->nframes) return true;
 if(need > MFD_MAX_BYTES) return false;
 u64* nf = (u64*)kmalloc(np * 8); if(!nf) return false;
 for(u64 i = 0; i < m->nframes; i++) nf[i] = m->frames[i];
 for(u64 i = m->nframes; i < np; i++){
  u64 ph = pmm_alloc_frames(1);
  if(!ph){ for(u64 j = m->nframes; j < i; j++) pmm_free_frames(nf[j], 1); kfree(nf); return false; }
  nf[i] = ph; u8* z = (u8*)(uptr)ph; for(int k = 0; k < 4096; k++) z[k] = 0;
 }
 if(m->frames) kfree(m->frames);
 m->frames = nf; m->nframes = np; m->cap = np * 4096; return true;
}
static bool mfd_grow(lxmfd_t* m, u64 need){ return mfd_ensure(m, need); }   /* name kept for the fallocate/ftruncate call sites */
static void mfd_free_storage(lxmfd_t* m){ if(m->frames){ for(u64 i = 0; i < m->nframes; i++) pmm_free_frames(m->frames[i], 1); kfree(m->frames); m->frames = 0; m->nframes = 0; } m->cap = 0; }
static long mfd_read_at(lxmfd_t* m, u64 off, u8* dst, u64 len){
 if(off >= m->size) return 0;
 u64 n = len; if(off + n > m->size) n = m->size - off;
 u64 d = 0;
 while(d < n){ u64 o = off + d; u64 take = 4096 - (o & 4095); if(take > n - d) take = n - d; u8* sp = (u8*)(uptr)m->frames[o / 4096] + (o & 4095); for(u64 i = 0; i < take; i++) dst[d + i] = sp[i]; d += take; }
 return (long)n;
}
static long mfd_write_at(lxmfd_t* m, u64 off, const u8* src, u64 len){
 if(m->seals & 0x008u) return -1;                       /* F_SEAL_WRITE */
 if(off >= MFD_MAX_BYTES) return -28;
 if(off + len > MFD_MAX_BYTES) len = MFD_MAX_BYTES - off;
 if(!mfd_ensure(m, off + len)) return -28;
 u64 d = 0;
 while(d < len){ u64 o = off + d; u64 take = 4096 - (o & 4095); if(take > len - d) take = len - d; u8* dp = (u8*)(uptr)m->frames[o / 4096] + (o & 4095); for(u64 i = 0; i < take; i++) dp[i] = src[d + i]; d += take; }
 if(off + len > m->size){
  if(m->seals & 0x004u) return -1;                      /* F_SEAL_GROW (size already partially written is a Linux race too; probes don't seal+grow) */
  m->size = off + len;
 }
 return (long)len;
}
typedef struct { bool inuse; int refs; u64 expiry; u64 interval; } lxtfd_t;
static lxtfd_t lx_tfds[4];
typedef struct { bool active; u64 expiry; u64 interval; } lx_itimer_t;   /* o96: setitimer slots, ticks (10ms) */
typedef struct { bool used; int clockid; int sig; u64 expiry; u64 interval; } lx_ptimer_t;   /* o96: POSIX timers, sig 0 = SIGEV_NONE */


typedef struct {
 bool used;
 int tid;
 u64 pml4;
 u64 entry;
 u64 frames[MAX_PROC_FRAMES];
 u32 nframes;
 ep_t ep[1024];              /* user fds 0..1023 (0/1/2 default to console); o90: was 32 - go build's parallel package load hit EMFILE against the RLIMIT_NOFILE=1024 we advertise */
 char cwd[LX_PATH_BUF];       /* per-process working directory (guest view); o228: was [128] */
 char lx_root[LX_PATH_BUF];   /* o83: chroot prefix (volume path); "/" = none. Guest paths resolve root+guest; fd paths are already volume paths. o228: was [128] */
 char pbuf[148];              /* tty output held while another process owns the line */
 int plen;
 bool linux;                    /* O38: Linux personality */
 u64 lx_phdr; u32 lx_phnum; u64 lx_brk;
 u64 lx_interp_base; u64 lx_exe_entry;                 /* O58: dynamic linking (AT_BASE / AT_ENTRY) */
 char lx_path[LX_PATH_BUF];                              /* O59: spawn path, backs /proc/self/exe. o228: was [128] */
 char pscratch[4][LX_PATH_BUF];                          /* o228: fallback wide path scratch when no thread record exists yet */
 u64 lx_rsv_va[512]; u64 lx_rsv_len[512]; int lx_nrsv;   /* o104 fix: 64 -> 512 - o104's real mprotect splits reservations (each split eats a slot), and many-threaded glibc programs (rustc: per-thread 64MB arena + 8MB stack reservations, plus LLVM) exhausted 64 and every later big mmap returned ENOMEM ('memory allocation of 4 bytes failed') */
 u8 lx_rsv_prot[512];   /* o104: per-reservation protection (3 = RW default); fault materialization honors it, PROT_NONE faults through to SIGSEGV */
 int lx_sig_from[64];   /* o104: last sender tid per signal (for siginfo si_pid; 0 = kernel) */
 u64 lx_vma_va[64]; u64 lx_vma_len[64]; u8 lx_vma_maxp[64]; bool lx_vma_shr[64]; int lx_nvma;   /* o104: every live mmap: coverage + MAP_SHARED max-prot (from the file's open mode) for mprotect/munmap validation. mremap moves are not tracked (documented staleness) */   /* O59: lazy mmap reservations (demand-paged); A-9: 16 -> 64 (ART's heap/card/mark-stack reservations exhausted 16) */
 u64 lx_shm_va[32]; u64 lx_shm_len[32]; int lx_shm_vfd[32]; u64 lx_shm_off[32]; int lx_nshm;   /* o90: MAP_SHARED VFS mappings (eager pages); written back on munmap/msync/exec/teardown - Go's linker writes its output file this way, and served-as-private silently produced an all-zero file of the right size */
 u64 lx_mshm_va[8]; u64 lx_mshm_len[8]; int lx_mshm_slot[8]; u64 lx_mshm_off[8]; int lx_nmshm;
 u64 nv_map_va[64]; u64 nv_map_len[64]; u8 nv_map_prot[64]; int nv_nmap;   /* dev-platform N2: native eager mmap regions (API 46-48), records trimmed/split by munmap/mprotect */
 u64 nv_fva_va[64]; u64 nv_fva_len[64]; int nv_nfva;                        /* N2: freed arena VA ranges (first-fit reuse, neighbor-coalesced) */
 u64 nv_map_next;                                                           /* N2: arena bump pointer (reset in spawn_src) */   /* o107: MAP_SHARED memfd mappings - the VA range maps the slot's own frames; fork shares these PTEs verbatim instead of deep-copying them */
 u64 lx_fva_va[256]; u64 lx_fva_len[256]; int lx_nfva;   /* o108: freed mmap VA ranges (first-fit reuse, neighbor-coalesced) - the bump allocator alone exhausts the arena under mapping churn (o105 soak: ~2000 iterations of 32MB reservations burned the whole arena) */
 u32 lx_umask;                                          /* O59: per-process umask */
 u64 lx_rlim_fsize;                                     /* o104hunt: RLIMIT_FSIZE, really stored (was accept-only) - truncate checks it for EFBIG */
 u16 lx_ws_row, lx_ws_col;                              /* o121: TIOCSWINSZ state (0 = unset -> 24x80 default) */
 u8 lx_termios[36]; bool lx_termios_set;                /* o121: TCSETS stores the blob, TCGETS reads it back (was accept-and-forget: a program that set raw mode read back cooked values) */
 int lx_pgid; int lx_sid;                               /* A-4: process group / session ids (= tid space) */
 int lx_ruid, lx_euid, lx_suid, lx_rgid, lx_egid, lx_sgid;   /* o104: real credential bookkeeping (was: getters hardcoded 0, setreuid/setresuid ENOSYS); identity only - file access checks do not consult these yet */
 int lx_ppid; int lx_wstatus; bool lx_zombie;           /* A-7: parent tid, wait4 status word, zombie-until-reaped */
 bool fr_full_warned; u32 fr_alloc; u32 fr_freed;      /* o90: frame-registry lifetime counters (diagnostic at full warning: freed>0 means munmap recycling works and the cap was just live size) */
 u64 lx_sigpend;                                        /* A-4: process-directed pending signal bits (kill); thread-directed pend lives in lxthr_t */
 lx_itimer_t lx_it[3];                                   /* o96: 0 REAL/SIGALRM, 1 VIRTUAL/SIGVTALRM, 2 PROF/SIGPROF */
 lx_ptimer_t lx_pt[8];                                   /* o96: POSIX timers */
 u64 lx_sigact_flags[65]; u64 lx_sigact_restorer[65]; u64 lx_sigact_mask[65];  /* o90: was [35] - Go initsig traverses signals 1..64 */
 u64 lx_stack_phys[LX_STACK_PHYS_MAX]; u32 lx_stack_pages;   /* effective stack pages for this proc; 0 = default USER_STACK_PAGES (sbx renderer: 256 via sbx_spawn_prepare) */
 u64 lx_brk_cur; u64 lx_mmap_next; u64 lx_fs; u64 lx_tid_addr;  /* O38-2 runtime state */
 u64 lx_sighand[65];                                   /* O48: signal registrations (process-wide dispositions) */
 /* (sigsuspend state moved to lxthr_t with the rest of per-thread signal state) */
 u64 bnd_va; u64 bnd_len; int bnd_cur; bool bnd_looper; u8 bnd_slotmask;   /* A-8: binder receive buffer (mmap of the binder fd), delivered-txn record awaiting my BC_REPLY, looper flag, buffer slot in use */
 int bnd_hobj[24]; int bnd_nh;   /* A-8 stage 2: this process's binder handle table — handle h (1-based) refers to global object bnd_hobj[h-1] */
 bool lx_low; u64 lx_stack_top; u64 lx_brk_cap;                 /* O38-4 low-address mode */
 char lx_exe[64];                                              /* O38-4b: spawn path for /proc/self/exe */
 void* lx_kstack;                                              /* O44: per-process lx syscall stack (16KB) */
 void* nv_kstack;                                              /* N3: per-process native syscall stack (same size/role as lx_kstack; int 0x80 path) */
 int lx_pres_win; int lx_pres_mfd; u32 lx_pres_stride;         /* o110: presented pixel surface (window handle, memfd index, source stride) */
 int lx_uts;                                                   /* o144: UTS namespace pool index (0 = initial ns) */
 int lx_mnt;                                                   /* o145: mount namespace pool index (0 = initial ns) */
} proc_t;

/* o144: UTS namespaces - real, refcounted objects with Linux
   semantics (fork shares, CLONE_NEWUTS copies, unshare detaches,
   sethostname mutates the shared object). Pool slot 0 is the
   initial namespace ("alexos") and is pinned: get/put on it are
   no-ops. Magic-cookie init: this boot chain does not guarantee
   zeroed statics (o139 lesson). */
#define LX_UTS_SLOTS 16
#define LX_UTS_MAGIC 0x17514414u
typedef struct { int ref; char nodename[65]; char domainname[65]; } lx_uts_t;
static lx_uts_t lx_uts_pool[LX_UTS_SLOTS];
static u32 lx_uts_magic;
static void lx_uts_init(void){
 if(lx_uts_magic == LX_UTS_MAGIC) return;
 for(int i = 0; i < LX_UTS_SLOTS; i++){ lx_uts_pool[i].ref = 0; for(int j = 0; j < 65; j++){ lx_uts_pool[i].nodename[j] = 0; lx_uts_pool[i].domainname[j] = 0; } }
 const char* d = "alexos"; int i = 0; while(d[i]){ lx_uts_pool[0].nodename[i] = d[i]; i++; }
 lx_uts_pool[0].ref = 1 << 28;   /* pinned */
 lx_uts_magic = LX_UTS_MAGIC;
}
static lx_uts_t* lx_uts_of(proc_t* pr){ lx_uts_init(); return &lx_uts_pool[pr->lx_uts]; }
static int lx_uts_clone_new(proc_t* par){
 lx_uts_init();
 for(int i = 1; i < LX_UTS_SLOTS; i++) if(!lx_uts_pool[i].ref){
  lx_uts_pool[i] = lx_uts_pool[par->lx_uts]; lx_uts_pool[i].ref = 1; return i;
 }
 return -1;
}
static void lx_uts_get(int idx){ if(idx > 0) lx_uts_pool[idx].ref++; }
static void lx_uts_put(proc_t* pr){
 if(!pr->linux) return;
 int idx = pr->lx_uts; pr->lx_uts = 0;
 if(idx > 0 && lx_uts_pool[idx].ref > 0) lx_uts_pool[idx].ref--;
}

/* o145: mount namespaces - a bind table is the only mount
   mechanism a single global volume can honestly support.
   dst[] holds GUEST-absolute paths (the view), src[] holds
   VOLUME paths resolved at mount time (no bind chains).
   Resolution does one longest-prefix substitution; entries
   stack, latest wins ties, umount pops. Slot 0 = the empty
   initial table, pinned like the UTS initial ns. */
#define LX_MNT_SLOTS 16
#define LX_MNT_MAX 16
#define LX_MNT_MAGIC 0x17514515u
typedef struct { int ref; int n; char dst[LX_MNT_MAX][128]; char src[LX_MNT_MAX][128]; } lx_mnt_t;
static lx_mnt_t lx_mnt_pool[LX_MNT_SLOTS];
static u32 lx_mnt_magic;
static void lx_mnt_init(void){
 if(lx_mnt_magic == LX_MNT_MAGIC) return;
 for(int i = 0; i < LX_MNT_SLOTS; i++){ lx_mnt_pool[i].ref = 0; lx_mnt_pool[i].n = 0; }
 lx_mnt_pool[0].ref = 1 << 28;   /* pinned */
 lx_mnt_magic = LX_MNT_MAGIC;
}
static lx_mnt_t* lx_mnt_of(proc_t* pr){ lx_mnt_init(); return &lx_mnt_pool[pr->lx_mnt]; }
static int lx_mnt_clone_new(proc_t* par){
 lx_mnt_init();
 for(int i = 1; i < LX_MNT_SLOTS; i++) if(!lx_mnt_pool[i].ref){
  lx_mnt_pool[i] = lx_mnt_pool[par->lx_mnt]; lx_mnt_pool[i].ref = 1; return i;
 }
 return -1;
}
static void lx_mnt_get(int idx){ if(idx > 0) lx_mnt_pool[idx].ref++; }
static void lx_mnt_put(proc_t* pr){
 if(!pr->linux) return;
 int idx = pr->lx_mnt; pr->lx_mnt = 0;
 if(idx > 0 && lx_mnt_pool[idx].ref > 0) lx_mnt_pool[idx].ref--;
}

static u64 build_stack_linux(proc_t* pr, const char* args, const char* name);
static u64 build_stack_linux_sep(proc_t* pr, const char* args, const char* envargs, const char* name, char sep);
static void tty_proc_gone(proc_t* pr);   /* defined with the tty code below */
static void lx_child_exited(proc_t* pr, int wstatus);        /* A-7 */
static void lx_reparent_children(proc_t* pr);                /* A-7 */
static proc_t procs[MAXPROCS];

/* O49: cloned threads (clone/CLONE_VM) share their owner's proc_t.
   Per-thread Linux state lives here: TLS base, clear-tid address and
   the thread's own lx syscall stack (reclaimed at proc teardown). */
/* o90: signal state is PER-THREAD (Linux rule). A proc-level mask meant a
   handler running on one thread blocked signals on every other thread of
   the process - Go's SIGQUIT world-stop then deadlocked waiting for a
   futex-parked thread whose SIGURG could never be delivered, and
   thread-targeted SIGURG preemption went to whichever thread happened to
   hit a syscall boundary instead of the spinning thread. Dispositions
   (lx_sighand/lx_sigact_*) stay proc-level; masks, thread-directed
   pending, handler nesting and sigsuspend state live here. */
#define LX_SIGDEPTH 16   /* o134: handler nesting depth (was 4; the unwind below reclaims abandoned slots, this covers genuine deep nesting) */
typedef struct { bool used; int tid; proc_t* pr; u64 ctid; u64 fs; void* kstack;
 u64 sigmask; u64 sigpend_t; frame sigstk[LX_SIGDEPTH]; u64 sigstk_mask[LX_SIGDEPTH]; u64 sigstk_sp[LX_SIGDEPTH]; int sigsp;
 u64 susp_saved; bool susp_pend;
 u64 alt_sp; u64 alt_size; u32 alt_flags;
 int nv_exit; bool nv_exited; bool nv_join_claimed; u64 nv_stack_base; u64 nv_stack_len;
 char pscratch[4][LX_PATH_BUF];   /* o228: per-thread wide path scratch for lx_dispatch_inner (see lx_pscratch) */
} lxthr_t;   /* N5: native-thread bookkeeping (exit code, join claim state, kernel-mapped user stack range - 0 when the caller supplied the stack) */   /* o96: sigaltstack (per-thread; Go installs a 32K gsignal stack on every M and marks its handlers SA_ONSTACK) */
#define LX_THR_MAX 64   /* N5/D1: was 16. One table shared by LX clone threads and native (API 50) threads; the scheduler's MAXT is also 64, so the scheduler is the hard ceiling and this table no longer binds first */
static lxthr_t lx_thrs[LX_THR_MAX];
static lxthr_t* lx_thr_find(int tid){
 for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].tid == tid) return &lx_thrs[i];
 return 0;
}
/* N5/D1: the single claim path for lxthr slots (spawn main thread,
   fork child, clone thread, native thread_create). Fills the common
   fields; callers layer their own policy on top (fs/sigmask
   inheritance, kstack ownership, ctid). Returns 0 when the table is
   full. spawn/fork call sites ignore a 0 return exactly as their old
   open-coded loops did - their silent-failure behavior is frozen. */
static lxthr_t* lx_thr_claim(proc_t* pr, int tid){
 for(int i = 0; i < LX_THR_MAX; i++) if(!lx_thrs[i].used){
  lxthr_t* lt = &lx_thrs[i];
  lt->used = true; lt->tid = tid; lt->pr = pr; lt->kstack = 0; lt->ctid = 0; lt->fs = 0;
  lt->sigmask = 0; lt->sigpend_t = 0; lt->sigsp = 0; lt->susp_pend = false;
  lt->nv_exit = 0; lt->nv_exited = false; lt->nv_join_claimed = false; lt->nv_stack_base = 0; lt->nv_stack_len = 0;
  return lt;
 }
 return 0;
}
static lxthr_t* lx_cur_thr(void){ return lx_thr_find(sched_current_tid()); }
/* o228: PATH_MAX-wide path buffers for the LX dispatch live in
 * per-thread scratch, NOT on the syscall stack. With ~35 cases
 * carrying two 4097-byte buffers each, the compiler gave
 * lx_dispatch_inner a 275,816-byte frame (measured with
 * -fstack-usage; the pre-o228 frame was 32,856) against the 64KB LX
 * kernel stack - the overflow corrupted neighbouring scheduler
 * frames (SFRAME bad-faddr halts at boot, wild RIP in the probe).
 * A thread executes one syscall at a time, so per-thread slots are
 * race-free; the per-proc fallback covers dispatch that happens
 * before a thread record exists. */
static char* lx_pscratch(proc_t* pr, int slot){
 lxthr_t* t = lx_cur_thr();
 if(t) return t->pscratch[slot & 3];
 return pr->pscratch[slot & 3];
}
/* pending visible to the current thread: thread-directed + process-directed */
static u64 lx_cur_pend(proc_t* pr, lxthr_t* lt){
 u64 p = pr->lx_sigpend;
 if(lt) p |= lt->sigpend_t;
 return p;
}
static void lx_raise(proc_t* t, int sig);   /* forward: defined with kill below */
static void lx_fasync_notify_pipe(int idx);   /* o104: forward: defined before lx_dispatch_inner */
/* o96: fire due interval/POSIX timers for pr. Firing only sets the
   pending bit; handler invocation stays at the syscall boundary like
   kill. Called from lx_eintr_pending (so every blocking wait wakes)
   and at syscall entry (so compute-bound threads see timer signals
   at the next boundary). Tick base is sched_ticks_count, shared with
   timerfd; ITIMER_VIRTUAL/PROF currently measure wall ticks, not
   process CPU time (documented v1 gap). */
static void lx_timer_fire(proc_t* pr){
 u64 now = sched_ticks_count();
 for(int w = 0; w < 3; w++){
  lx_itimer_t* t = &pr->lx_it[w];
  if(!t->active || !t->expiry || now < t->expiry) continue;
  lx_raise(pr, w == 0 ? 14 : (w == 1 ? 26 : 27));
  if(t->interval){ u64 over = now - t->expiry; t->expiry += (over / t->interval + 1) * t->interval; }
  else { t->active = false; t->expiry = 0; }
 }
 for(int i = 0; i < 8; i++){
  lx_ptimer_t* t = &pr->lx_pt[i];
  if(!t->used || !t->expiry || now < t->expiry) continue;
  if(t->sig) lx_raise(pr, t->sig);
  if(t->interval){ u64 over = now - t->expiry; t->expiry += (over / t->interval + 1) * t->interval; }
  else t->expiry = 0;
 }
}
static u64 lx_tv_ticks(u64 sec, u64 usec){ u64 t = sec * 100 + usec / 10000ULL; return t; }
static u64 lx_ts_ticks(u64 sec, u64 nsec){ u64 t = sec * 100 + nsec / 10000000ULL; return t; }
/* EINTR predicate for a thread blocked in a wait: a deliverable pending
   signal (SIGCHLD alone never EINTRs, house rule). */
static bool lx_eintr_pending(proc_t* pr){
 lx_timer_fire(pr);
 lxthr_t* lt = lx_cur_thr();
 u64 m = lt ? lt->sigmask : 0;
 u64 p = lx_cur_pend(pr, lt) & ~m & ~(1ULL << 16);
 /* o96: a signal whose handler carries SA_RESTART does not EINTR a wait
    on Linux - the wait resumes after the handler runs. Go installs
    SIGURG (23, async preempt) with SA_RESTART|SA_ONSTACK; EINTR-ing its
    futex/nanosleep waits (and running its handler on the interrupted
    stack, altstack ignored) was the tiny/gotest wedge. */
 for(int s = 1; s <= 64; s++) if((p & (1ULL << (s - 1))) && pr->lx_sighand[s] > 1 && (pr->lx_sigact_flags[s] & 0x10000000ULL)) p &= ~(1ULL << (s - 1));
 return p != 0;
}
static void lx_raise_thread(int tid, int sig){
 lxthr_t* lt = lx_thr_find(tid);
 if(lt && sig >= 1 && sig <= 64) lt->sigpend_t |= (1ULL << (sig - 1));
}
/* consume one pending instance: thread-directed first, else process-directed
   (a signal pending in both is delivered once per thread visit; the
   process-directed instance stays for another thread, Linux-faithful). */
static void lx_pend_clear(proc_t* pr, lxthr_t* lt, u64 bit){
 if(lt && (lt->sigpend_t & bit)) lt->sigpend_t &= ~bit;
 else pr->lx_sigpend &= ~bit;
}
void lx_switch_fs(int tid){                 /* O49: called from the sched switch funnel */
 lxthr_t* lt = lx_thr_find(tid);
 if(lt){ lx_set_fs(lt->fs); return; }
 for(int i = 0; i < MAXPROCS; i++) if(procs[i].used && procs[i].tid == tid && procs[i].linux){ lx_set_fs(procs[i].lx_fs); return; }
}
static proc_t* proc_by_tid(int tid){
 for(int i=0;i<MAXPROCS;i++)if(procs[i].used&&procs[i].tid==tid)return &procs[i];
 lxthr_t* lt = lx_thr_find(tid); if(lt) return lt->pr;
 return 0;
}
static void zero_page(u64 phys){ u8* p=(u8*)(uptr)phys; for(u32 i=0;i<4096;i++)p[i]=0; }
/* o113: page-table creation lock. map_user/map_user_prot do
   check-then-create at three table levels; fault_dispatch runs
   WITHOUT the syscall serialization, so two CPUs faulting the same
   fresh region (GTK's threaded startup churns the lazy arenas)
   could both create an intermediate table - the loser's table was
   orphaned with its PTEs, losing mappings and corrupting walks.
   One leaf spinlock around both creators closes the window. */
static spinlock_t lx_map_lock;
static bool map_user_locked(proc_t* pr, u64 va, u64 phys);
static u64 proc_new_frame(proc_t* pr){
 u64 f=pmm_alloc_frames(1);
 if(!f)return 0;
 zero_page(f);
 pr->fr_alloc++;
 if(pr->nframes<MAX_PROC_FRAMES)pr->frames[pr->nframes++]=f;
 else if(!pr->fr_full_warned){ pr->fr_full_warned = true; serial_text("[LX] frame registry full tid="); serial_hex32((u32)pr->tid); serial_text(" live="); serial_hex32(pr->nframes); serial_text(" alloc="); serial_hex32(pr->fr_alloc); serial_text(" freed="); serial_hex32(pr->fr_freed); serial_text(" - unregistered frames will leak at exit\r\n"); }
 return f;
}
static bool map_user(proc_t* pr, u64 va, u64 phys){
 u64 lf = spin_lock(&lx_map_lock);
 bool ok = map_user_locked(pr, va, phys);
 spin_unlock(&lx_map_lock, lf);
 return ok;
}
static bool map_user_locked(proc_t* pr, u64 va, u64 phys){
 u64* pml4=(u64*)(uptr)pr->pml4;
 u64 i4=(va>>39)&0x1FF, i3=(va>>30)&0x1FF, i2=(va>>21)&0x1FF, i1=(va>>12)&0x1FF;
 if(!pml4[i4]){ u64 t=proc_new_frame(pr); if(!t)return false; pml4[i4]=t|PG_P|PG_RW|PG_U; }
 u64* pdpt=(u64*)(uptr)(pml4[i4]&~0xFFFULL);
 if(!pdpt[i3]){ u64 t=proc_new_frame(pr); if(!t)return false; pdpt[i3]=t|PG_P|PG_RW|PG_U; }
 u64* pd=(u64*)(uptr)(pdpt[i3]&~0xFFFULL);
 if(!pd[i2]){ u64 t=proc_new_frame(pr); if(!t)return false; pd[i2]=t|PG_P|PG_RW|PG_U; }
 u64* pt=(u64*)(uptr)(pd[i2]&~0xFFFULL);
 pt[i1]=phys|PG_P|PG_RW|PG_U;
 return true;
}
static bool map_user_prot_locked(proc_t* pr, u64 va, u64 phys, bool writable){
 u64* pml4=(u64*)(uptr)pr->pml4;
 u64 i4=(va>>39)&0x1FF, i3=(va>>30)&0x1FF, i2=(va>>21)&0x1FF, i1=(va>>12)&0x1FF;
 if(!pml4[i4]){ u64 t=proc_new_frame(pr); if(!t)return false; pml4[i4]=t|PG_P|PG_RW|PG_U; }
 u64* pdpt=(u64*)(uptr)(pml4[i4]&~0xFFFULL);
 if(!pdpt[i3]){ u64 t=proc_new_frame(pr); if(!t)return false; pdpt[i3]=t|PG_P|PG_RW|PG_U; }
 u64* pd=(u64*)(uptr)(pdpt[i3]&~0xFFFULL);
 if(!pd[i2]){ u64 t=proc_new_frame(pr); if(!t)return false; pd[i2]=t|PG_P|PG_RW|PG_U; }
 u64* pt=(u64*)(uptr)(pd[i2]&~0xFFFULL);
 pt[i1]=phys|PG_P|(writable?PG_RW:0)|PG_U;
 return true;
}
static bool map_user_prot(proc_t* pr, u64 va, u64 phys, bool writable){
 u64 lf = spin_lock(&lx_map_lock);
 bool ok = map_user_prot_locked(pr, va, phys, writable);
 spin_unlock(&lx_map_lock, lf);
 return ok;
}
/* o104: raw leaf-PTE pointer for an already-created table path, else 0.
   Bit 9 (0x200) of a non-present entry is our PROT_NONE marker: the
   frame phys stays in the entry so mprotect can restore it. */
static u64* lx_pte_of(proc_t* pr, u64 va){
 u64* pml4=(u64*)(uptr)pr->pml4;
 u64 e = pml4[(va>>39)&0x1FF]; if(!(e & 1)) return 0;
 u64* pdpt=(u64*)(uptr)(e&~0xFFFULL); e = pdpt[(va>>30)&0x1FF]; if(!(e & 1)) return 0;
 u64* pd=(u64*)(uptr)(e&~0xFFFULL); e = pd[(va>>21)&0x1FF]; if(!(e & 1)) return 0;
 u64* pt=(u64*)(uptr)(e&~0xFFFULL);
 return &pt[(va>>12)&0x1FF];
}
static void lx_vma_add(proc_t* pr, u64 va, u64 len, int maxp, bool shr){
 if(pr->lx_nvma >= 64) return;
 int i = pr->lx_nvma++;
 pr->lx_vma_va[i] = va; pr->lx_vma_len[i] = len; pr->lx_vma_maxp[i] = (u8)maxp; pr->lx_vma_shr[i] = shr;
}
static void lx_rsv_split(proc_t* pr, u64 at){
 if(!at) return;
 for(int i = 0; i < pr->lx_nrsv; i++){
  u64 va = pr->lx_rsv_va[i], ln = pr->lx_rsv_len[i];
  if(at > va && at < va + ln){
   if(pr->lx_nrsv >= 512) return;
   int j = pr->lx_nrsv++;
   pr->lx_rsv_va[j] = at; pr->lx_rsv_len[j] = va + ln - at; pr->lx_rsv_prot[j] = pr->lx_rsv_prot[i];
   pr->lx_rsv_len[i] = at - va;
   return;
  }
 }
}
static void lx_shm_flush_all(proc_t* pr);
static void lx_shm_clear(proc_t* pr);
static void proc_free_frames(proc_t* pr){
 lx_shm_flush_all(pr); lx_shm_clear(pr);   /* o90: shared file mappings reach the disk before their frames go away */
  for(u32 i=0;i<pr->nframes;i++) pmm_free_frames(pr->frames[i],1);
 pr->nframes=0; pr->pml4=0; pr->fr_full_warned=false; pr->fr_alloc=0; pr->fr_freed=0;
}
/* Translate a user VA in this process to a kernel pointer (page walk). */
static u8* proc_va_ptr(proc_t* pr, u64 va){
 u64* t=(u64*)(uptr)pr->pml4;
 u64 e=t[(va>>39)&0x1FF]; if(!(e&PG_P))return 0;
 t=(u64*)(uptr)(e&~0xFFFULL); e=t[(va>>30)&0x1FF]; if(!(e&PG_P))return 0;
 t=(u64*)(uptr)(e&~0xFFFULL); e=t[(va>>21)&0x1FF]; if(!(e&PG_P))return 0;
 if(e&0x80ULL)return (u8*)(uptr)((e&~0x1FFFFFULL)|(va&0x1FFFFFULL));  /* 2 MiB page (not used for user pages) */
 t=(u64*)(uptr)(e&~0xFFFULL); e=t[(va>>12)&0x1FF]; if(!(e&PG_P))return 0;
 return (u8*)(uptr)((e&~0xFFFULL)|(va&0xFFFULL));
}
/* o90: write back the [va0, va0+len0) overlap of every registered
   MAP_SHARED VFS mapping to its file. Pages are eager (all present),
   so this is a straight walk; whole pages are written except where
   the record or the flush range cuts them. The fd offset is saved
   and restored around the positional writes. */
static void lx_shm_flush_range(proc_t* pr, u64 va0, u64 len0){
 u64 tot = 0;
 for(int i = 0; i < pr->lx_nshm; i++){
  u64 rva = pr->lx_shm_va[i], rlen = pr->lx_shm_len[i];
  u64 lo = va0 > rva ? va0 : rva;
  u64 hi = (va0 + len0) < (rva + rlen) ? (va0 + len0) : (rva + rlen);
  if(lo >= hi) continue;
  long saved = vfs_lseek(pr->lx_shm_vfd[i], 0, 1);
  { long fsz = vfs_lseek(pr->lx_shm_vfd[i], 0, 2);   /* o104: never write back at/past EOF - the tail of the last page is scratch, not file content (mmap01: msync grew a 12-byte file to 4096) */
    if(fsz >= 0){
     if((u64)fsz <= pr->lx_shm_off[i]) continue;
     u64 vend = rva + ((u64)fsz - pr->lx_shm_off[i]);
     if(vend < hi) hi = vend;
     if(lo >= hi) continue;
    } }
  for(u64 pg = lo & ~0xFFFULL; pg < hi; pg += 4096){
   u8* ptr = proc_va_ptr(pr, pg);
   if(!ptr) continue;
   u64 n = 4096;
   if(pg + n > rva + rlen) n = rva + rlen - pg;
   if(pg + n > hi) n = hi - pg;
   u64 within = pg < lo ? lo - pg : 0;
   if(within >= n) continue;
   vfs_lseek(pr->lx_shm_vfd[i], (long)(pr->lx_shm_off[i] + (pg - rva) + within), 0);
   long w = vfs_write(pr->lx_shm_vfd[i], ptr + within, (u32)(n - within));
   if(w > 0) tot += (u64)w;
  }
  if(saved >= 0) vfs_lseek(pr->lx_shm_vfd[i], saved, 0);
 }
 (void)tot;
}
static void lx_shm_flush_all(proc_t* pr){ if(pr->lx_nshm) lx_shm_flush_range(pr, 0, 1ULL << 48); }
/* o104: drop all records, releasing the vfd pin each one took at
 * registration (vfs_pin keeps the slot from being recycled while a
 * deferred flush may still target it). */
static void lx_shm_clear(proc_t* pr){ for(int i = 0; i < pr->lx_nshm; i++) vfs_unpin(pr->lx_shm_vfd[i]); pr->lx_nshm = 0; }
/* A-8 stage 2: physical frame backing a user page, optionally
   materializing a lazy-reservation page on demand (mremap needs it). */
static u64 lx_page_phys(proc_t* pr, u64 va, bool materialize){
 u8* p = proc_va_ptr(pr, va);
 if(p) return (u64)(uptr)p & ~0xFFFULL;
 if(materialize){
  for(int i = 0; i < pr->lx_nrsv; i++)
   if(va >= pr->lx_rsv_va[i] && va < pr->lx_rsv_va[i] + pr->lx_rsv_len[i]){
    u64 fr = proc_new_frame(pr); if(!fr) return 0;
    if(!map_user(pr, va & ~0xFFFULL, fr)) return 0;
    return fr;
   }
 }
 return 0;
}
static void lx_unmap_page(proc_t* pr, u64 va){
 u64* pml4 = (u64*)(uptr)pr->pml4;
 u64 e = pml4[(va >> 39) & 0x1FF]; if(!(e & PG_P)) return;
 u64* pdpt = (u64*)(uptr)(e & ~0xFFFULL); e = pdpt[(va >> 30) & 0x1FF]; if(!(e & PG_P)) return;
 u64* pd = (u64*)(uptr)(e & ~0xFFFULL); e = pd[(va >> 21) & 0x1FF]; if(!(e & PG_P) || (e & 0x80ULL)) return;
 u64* pt = (u64*)(uptr)(e & ~0xFFFULL); pt[(va >> 12) & 0x1FF] = 0;
}
/* Dev-platform N2: native eager mmap (API 46-48). Regions live in the
   arena [USER_BASE+32MiB, USER_LIMIT): the image sits at USER_BASE and
   the stack top is at +16MiB, so the arena is clear of both. VA comes
   from a first-fit free list over munmap'ed ranges, else a per-process
   bump pointer. Frames are proc_new_frame-registered, so exit teardown
   (proc_free_frames) reclaims whatever munmap did not. Page-table
   mutation follows the o113 discipline: creators take lx_map_lock, and
   the PTE edits/clears below take it too. prot uses the Linux bit
   values (1=R, 2=W, 4=X): W is enforced via PG_RW, PROT_NONE via the
   codebase's bit-9 marker encoding (frame phys kept in the entry),
   R is implicit (x86 user pages are always readable) and X is accepted
   but unenforced (no user PTE in this kernel carries NX). */
#define NV_ARENA_BASE (USER_BASE + 0x2000000ULL)   /* +32 MiB */
#define NV_ARENA_END  USER_LIMIT                   /* +256 MiB */
#define NV_MAX_MAP    (128ULL * 1024 * 1024)       /* single-mapping cap */
#define NV_NREG 64
static bool nv_reg_drop(proc_t* pr, u64 phys){
 for(u32 i = pr->nframes; i-- > 0; )
  if(pr->frames[i] == phys){ pr->nframes--; pr->frames[i] = pr->frames[pr->nframes]; pr->fr_freed++; return true; }
 return false;
}
static void nv_unmap_free_page(proc_t* pr, u64 va){
 u64 lf = spin_lock(&lx_map_lock);
 u64* pte = lx_pte_of(pr, va);
 u64 e = pte ? *pte : 0;
 if(e & 1ULL || e & 0x200ULL) lx_unmap_page(pr, va);
 spin_unlock(&lx_map_lock, lf);
 if(e & 1ULL || e & 0x200ULL){ u64 phys = e & ~0xFFFULL; if(nv_reg_drop(pr, phys)) pmm_free_frames(phys, 1); }
 __asm__ volatile("invlpg (%0)"::"r"(va):"memory");
}
static u64 nv_va_alloc(proc_t* pr, u64 len){
 for(int i = 0; i < pr->nv_nfva; i++)
  if(pr->nv_fva_len[i] >= len){
   u64 va = pr->nv_fva_va[i];
   pr->nv_fva_va[i] += len; pr->nv_fva_len[i] -= len;
   if(!pr->nv_fva_len[i]){ pr->nv_nfva--; pr->nv_fva_va[i] = pr->nv_fva_va[pr->nv_nfva]; pr->nv_fva_len[i] = pr->nv_fva_len[pr->nv_nfva]; }
   return va;
  }
 /* N6/D6: the bump path must skip live records (the interpreter
    sentinel above all): walk forward past any record the candidate
    range intersects. Bump-allocated records always sit behind the
    frontier, so in the pre-N6 world this loop never iterates. */
 u64 bva = pr->nv_map_next;
 for(;;){
  if(bva + len > NV_ARENA_END || bva + len < bva) return 0;
  bool ov = false;
  for(int i = 0; i < pr->nv_nmap; i++){
   u64 rv = pr->nv_map_va[i], rl = pr->nv_map_len[i];
   if(bva < rv + rl && rv < bva + len){ bva = (rv + rl + 0xFFFULL) & ~0xFFFULL; ov = true; break; }
  }
  if(!ov) break;
 }
 pr->nv_map_next = bva + len;
 return bva;
}
static void nv_va_free(proc_t* pr, u64 va, u64 len){
 for(int i = 0; i < pr->nv_nfva; i++){
  if(pr->nv_fva_va[i] + pr->nv_fva_len[i] == va){
   pr->nv_fva_len[i] += len;
   for(int j = 0; j < pr->nv_nfva; j++)
    if(j != i && pr->nv_fva_va[i] + pr->nv_fva_len[i] == pr->nv_fva_va[j]){ pr->nv_fva_len[i] += pr->nv_fva_len[j]; pr->nv_nfva--; pr->nv_fva_va[j] = pr->nv_fva_va[pr->nv_nfva]; pr->nv_fva_len[j] = pr->nv_fva_len[pr->nv_nfva]; break; }
   return;
  }
  if(va + len == pr->nv_fva_va[i]){ pr->nv_fva_va[i] = va; pr->nv_fva_len[i] += len; return; }
 }
 if(pr->nv_nfva < NV_NREG){ int i = pr->nv_nfva++; pr->nv_fva_va[i] = va; pr->nv_fva_len[i] = len; }
 /* free-list full: the VA range leaks until exit (its frames were still freed) */
}
/* N5/D5: release a thread slot's kernel-mapped user stack (the
   thread_create stack_top=0 path), if it has one. Pages go back
   through the N2 unmap path (frames dropped from the proc registry
   and freed) and the VA range returns to the arena free list.
   Called from thread_join and from every lxthr teardown sweep. */
static void nv_thr_stack_release(proc_t* pr, lxthr_t* lt){
 if(!lt->nv_stack_len) return;
 for(u64 pg = lt->nv_stack_base + lt->nv_stack_len; pg > lt->nv_stack_base; ){ pg -= 4096; nv_unmap_free_page(pr, pg); }
 nv_va_free(pr, lt->nv_stack_base, lt->nv_stack_len);
 lt->nv_stack_base = 0; lt->nv_stack_len = 0;
}
static void nv_rec_split(proc_t* pr, u64 at){
 if(!at) return;
 for(int i = 0; i < pr->nv_nmap; i++){
  u64 va = pr->nv_map_va[i], ln = pr->nv_map_len[i];
  if(at > va && at < va + ln){
   if(pr->nv_nmap >= NV_NREG) return;
   int j = pr->nv_nmap++;
   pr->nv_map_va[j] = at; pr->nv_map_len[j] = va + ln - at; pr->nv_map_prot[j] = pr->nv_map_prot[i];
   pr->nv_map_len[i] = at - va;
   return;
  }
 }
}
static bool proc_write_bytes(proc_t* pr, u64 va, const void* src, u64 n){
 const u8* s=(const u8*)src;
 while(n){
  u8* d=proc_va_ptr(pr,va); if(!d)return false;
  u64 chunk=4096-(va&0xFFFULL); if(chunk>n)chunk=n;
  for(u64 i=0;i<chunk;i++)d[i]=s[i];
  s+=chunk; va+=chunk; n-=chunk;
 }
 return true;
}
#define PIPE_CAP 65536   /* o84: Linux-sized pipe. 4096 deadlocked apt: its 10.7KB 601 Configuration only fits a >=64KB pipe in one drain cycle of the method's single-read message loop. */
typedef struct { bool used; u8* buf; u32 r, w, cnt; int readers, writers; bool fasync; int fifo_slot; bool r_lat, w_lat; } pipe_t;   /* r_lat/w_lat (o228): FIFO rendezvous latches - a peer open that already came and went still completes a blocked open, as Linux's synchronous wake does; cleared when the pipe drains to no ends (pipe_release frees it) */   /* fifo_slot (o120): -1 anonymous, >=0 = lx_fifos[] index owning this pipe */   /* fasync: some endpoint asked for O_ASYNC - writes notify owners (o104) */
#define LX_NPIPE 32   /* o104: was 4 - a process legitimately holding 4+ pipes open (leaked read ends, shell pipelines) made every later pipe() fail EMFILE; p114 C5 starved and hung on unchecked fds */
static pipe_t pipes[LX_NPIPE];
/* o120: named-pipe (FIFO) registry - one shared pipe_t per FIFO path.
   The pipe is freed when its last end closes (pipe_release); the slot
   then re-creates it on next open. fifo_slot on the pipe guards
   against index reuse by an unrelated pipe. */
#define LX_NFIFO 16
static struct { bool used; char path[LX_PATH_BUF]; int pipe; } lx_fifos[LX_NFIFO];   /* o228: path was [128] */
/* o120: futex wake accounting. The old poll-the-word futex could
 * only see wakes that CHANGE the word; LTP's tst_checkpoint_wake
 * never changes it - it calls FUTEX_WAKE in a loop until the RETURN
 * VALUE says every waiter was woken. With WAKE hardwired to return
 * 0, waker and waiter both burned their full timeouts (the whole
 * waitpid06-13 family, plus knock-on process-table exhaustion).
 * This table keys waiters by the word's physical address (shared
 * pages key identically in every process; private pages key by
 * their own frame), counts registered waiters so WAKE can report
 * truthfully, and hands out wake credits so WAKE(n) releases at
 * most n waiters. Waiters still poll once a tick - the generation
 * bump is what they watch now, not only the word. */
#define LX_FUTEX_SLOTS 64
static struct { u64 key; u32 gen; int waiters; int credit; } lx_futex_tab[LX_FUTEX_SLOTS];
static u64 lx_futex_key(proc_t* pr, u64 va){
 u64* pte = lx_pte_of(pr, va);
 if(pte && (*pte & 1)) return (*pte & ~0xFFFULL) + (va & 0xFFF);
 return va ^ pr->pml4;
}
static int lx_futex_slot(u64 key, bool create){
 int free_slot = -1;
 for(int i = 0; i < LX_FUTEX_SLOTS; i++){
  if(lx_futex_tab[i].key == key) return i;
  if(free_slot < 0 && lx_futex_tab[i].waiters == 0) free_slot = i;
 }
 if(!create || free_slot < 0) return -1;
 lx_futex_tab[free_slot].key = key;
 lx_futex_tab[free_slot].gen = 0;
 lx_futex_tab[free_slot].credit = 0;
 return free_slot;
}
static int lx_futex_do_wake(proc_t* pr, u64 va, int n){
 int si = lx_futex_slot(lx_futex_key(pr, va), false);
 if(si < 0) return 0;
 int w = lx_futex_tab[si].waiters;
 if(w > n) w = n;
 if(w < 0) w = 0;
 lx_futex_tab[si].credit += w;
 lx_futex_tab[si].gen++;
 return w;
}

/* o120: does any page of [va, va+len) sit in a recorded region whose
 * protection forbids this access? The syscall copy paths deref user
 * pointers directly in kernel context; a PROT_NONE buffer (read02's
 * bad-address page) passed the VA bounds check and then faulted the
 * KERNEL (cs=8 halt). Regions with no record (ELF, brk heap, stacks)
 * keep the legacy allow - only an explicit recorded denial (VMA
 * max-prot or reservation prot lacking the bit) rejects, with EFAULT
 * at the syscall layer where Linux puts it. */
static bool lx_buf_denied(proc_t* pr, u64 va, u64 len, bool writable){
 if(!len) return false;
 u64 need = writable ? 2 : 1;
 for(u64 a = va & ~0xFFFULL; a < va + len; a += 4096){
  /* o128: an anonymous reservation's CURRENT prot is authoritative and
     must be consulted FIRST: a fresh PROT_NONE mmap materializes
     present+U+read-only pages (probe159: the guest itself can read
     them), so the PTE cannot tell PROT_NONE from PROT_READ - but
     lx_rsv_prot can, and mprotect keeps it current. Without this, the
     VMA branch below blesses the page via maxp (a ceiling of 3) and
     kernel copy-in reads a PROT_NONE struct as zeros (fcntl13). */
  for(int i = 0; i < pr->lx_nrsv; i++)
   if(a >= pr->lx_rsv_va[i] && a < pr->lx_rsv_va[i] + pr->lx_rsv_len[i] && !(pr->lx_rsv_prot[i] & need)) return true;
  { u64* pm = lx_pte_of(pr, a); if(pm && (*pm & 0x200ULL) && !(*pm & 1ULL)) return true; }   /* o128: the PROT_NONE marker encoding (mprotect-to-NONE, and fresh PROT_NONE anon mmaps since o128) is denied in BOTH directions - the branches below never see it (non-present PTE, VMA maxp is a ceiling) */
  u64* pte = lx_pte_of(pr, a);   /* a present PTE states the CURRENT prot directly (VMA maxp is only a ceiling: a PROT_NONE mmap records maxp 3 but maps the page non-writable, and the kernel copy died on exactly that) */
  if(pte && (*pte & 1)){
   if(writable && !(*pte & 2)) return true;
   if(!writable && !(*pte & 4)) return true;
   continue;
  }
  for(int i = 0; i < pr->lx_nvma; i++)
   if(a >= pr->lx_vma_va[i] && a < pr->lx_vma_va[i] + pr->lx_vma_len[i]){
    if(!(pr->lx_vma_maxp[i] & need)) return true;
    a = (pr->lx_vma_va[i] + pr->lx_vma_len[i] - 1) & ~0xFFFULL;   /* covered; skip to region end */
    goto next_page;
   }
  for(int i = 0; i < pr->lx_nrsv; i++)
   if(a >= pr->lx_rsv_va[i] && a < pr->lx_rsv_va[i] + pr->lx_rsv_len[i]){
    if(!(pr->lx_rsv_prot[i] & need)) return true;
    a = (pr->lx_rsv_va[i] + pr->lx_rsv_len[i] - 1) & ~0xFFFULL;
    goto next_page;
   }
  next_page:;
 }
 return false;
}

static int lx_fifo_pipe(const char* apath){
 for(int i = 0; i < LX_NFIFO; i++){
  if(!lx_fifos[i].used) continue;
  bool eq = true;
  for(int k = 0; k < LX_PATH_BUF; k++){ if(lx_fifos[i].path[k] != apath[k]){ eq = false; break; } if(!apath[k]) break; }   /* o228: was 128 */
  if(eq && pipes[lx_fifos[i].pipe].used && pipes[lx_fifos[i].pipe].fifo_slot == i) return lx_fifos[i].pipe;
 }
 int pi = -1; for(int k = 0; k < LX_NPIPE; k++) if(!pipes[k].used){ pi = k; break; }
 if(pi < 0) return -1;
 int slot = -1; for(int i = 0; i < LX_NFIFO; i++) if(!lx_fifos[i].used){ slot = i; break; }
 if(slot < 0) return -1;
 pipes[pi].used = true; pipes[pi].r = 0; pipes[pi].w = 0; pipes[pi].cnt = 0;
 if(!pipes[pi].buf) pipes[pi].buf = (u8*)kmalloc(PIPE_CAP);
 pipes[pi].readers = 0; pipes[pi].writers = 0; pipes[pi].fifo_slot = slot; pipes[pi].r_lat = false; pipes[pi].w_lat = false;
 lx_fifos[slot].used = true; lx_fifos[slot].pipe = pi;
 for(int k = 0; k < LX_PATH_BUF - 1 && apath[k]; k++) lx_fifos[slot].path[k] = apath[k];   /* o228 */
 lx_fifos[slot].path[LX_PATH_BUF - 1] = 0;
 return pi;
}
/* O51: AF_UNIX SOCK_STREAM pairs (socketpair). ep vfd = pair index,
   ep pipe = end (0/1). buf[e] is the incoming queue for end e: a write
   at end e appends to buf[1-e], a read at end e drains buf[e]. Tokio's
   signal self-pipe is the first consumer. */
#define UPAIR_MAX 16
typedef struct { bool used; u8 buf[2][4096]; u32 r[2], w[2], cnt[2]; int ends; int refs[2];
 bool named; bool shut_rd[2]; bool shut_wr[2];
 char own[2][108]; char peer[2][108];
 /* o98: SCM_RIGHTS side-channel. The byte ring has no message
    boundaries, so a passed fd rides a per-direction FIFO queue and is
    consumed by the next recvmsg with a control buffer (nginx's channel
    reads exactly one message per recvmsg, so the pairing holds). A read
    without a control buffer discards queued fds, like Linux discards
    unread ancillary data. Only socketpair ends are passable (v1).
    o106 (P6a): the queue entries gain a kind tag (fdq_kind: 0 = upair
    end as in v1, 1 = memfd slot in fdq_pair) - memfds are the Wayland
    shm-pool payload, and named-stream connections ride the same upair
    channel, so rights now flow over them too. */
 int fdq_pair[2][8]; int fdq_end[2][8]; int fdq_nb[2][8]; int fdq_kind[2][8]; int fdqn[2]; } upair_t;
static upair_t upairs[UPAIR_MAX];
/* ux-family leaf lock (declared here, above its first users in the
   sbx host helpers): serializes uxs[]/upairs[] slot claim, init,
   release and refs mutation, the listener pend queue, and the ux
   datagram queue. The LX syscall path is not globally serialized
   (p6b1 hunt: uxs[] double-claim; ux-family step: upairs double-claim
   cross-talk, dg-queue dup/loss, netlink cross-talk - all reproduced
   under SMP stress). Leaf lock, same discipline as lx_map_lock
   (o113): held only for bounded table work (a dg queue copy is at
   most UX_DG_CAP bytes), never across a sleep. */
static spinlock_t ux_lock;
static long upair_read(upair_t* p, int end, u8* dst, u64 len){
 if(p->cnt[end] == 0) return (p->ends < 2 || p->shut_wr[1-end] || p->shut_rd[end]) ? 0 : -11;
 u64 n = len < p->cnt[end] ? len : p->cnt[end];
 for(u64 i = 0; i < n; i++){ dst[i] = p->buf[end][p->r[end]]; p->r[end] = (p->r[end] + 1) & 4095; }
 p->cnt[end] -= (u32)n;
 return (long)n;
}
static long upair_write(upair_t* p, int end, const u8* src, u64 len){
 int dst = 1 - end;
 if(p->ends < 2) return -32;
 if(p->shut_rd[dst]) return -32;
 if(p->cnt[dst] >= 4096) return -11;
 u64 avail = 4096 - p->cnt[dst]; u64 n = len < avail ? len : avail;
 for(u64 i = 0; i < n; i++){ p->buf[dst][p->w[dst]] = src[i]; p->w[dst] = (p->w[dst] + 1) & 4095; }
 p->cnt[dst] += (u32)n;
 return (long)n;
}
/* o111: blocking stream write over a named AF_UNIX connection. upair_write
   is single-shot (partial write / -11 when the 4K ring fills), but a
   blocking write/send/sendto must drain the whole buffer as the peer
   reads, exactly like sendmsg's EP_UNIX loop already does. Nonblocking
   (e->nb or MSG_DONTWAIT) keeps the single-shot result; a signal with
   partial progress returns the partial count (POSIX), with none returns
   -EINTR. */
/* Step 3 (sandbox-lx): initialise one upair slot (factored out of
   case 53 so the host can allocate a pair without a syscall). Both
   ends start with refs=1: pipe 0 is the host's hold, pipe 1 is the
   renderer's end, pre-counted so the spawn install does not bump it. */
static void upair_init_slot(int pi){
 upairs[pi].used = true; upairs[pi].ends = 2; upairs[pi].refs[0] = 1; upairs[pi].refs[1] = 1; upairs[pi].named = false;
 upairs[pi].fdqn[0] = 0; upairs[pi].fdqn[1] = 0;
 upairs[pi].shut_rd[0] = upairs[pi].shut_rd[1] = false; upairs[pi].shut_wr[0] = upairs[pi].shut_wr[1] = false;
 for(int d = 0; d < 2; d++){ upairs[pi].r[d] = 0; upairs[pi].w[d] = 0; upairs[pi].cnt[d] = 0; upairs[pi].own[d][0] = 0; upairs[pi].peer[d][0] = 0; }
}
/* Allocate a socketpair for the host session. Returns the pair index,
   or -1 when the pool is full. The host holds pipe 0 (refs[0]); the
   renderer end (pipe 1, refs[1] pre-counted) is installed at spawn. */
int sbx_upair_alloc(void){
 u64 lf = spin_lock(&ux_lock);
 int pi = -1; for(int k = 0; k < UPAIR_MAX; k++) if(!upairs[k].used){ pi = k; break; }
 if(pi >= 0) upair_init_slot(pi);
 spin_unlock(&ux_lock, lf);
 return pi;
}
/* Release the host's hold on pipe 0 (mirrors the EP_UNIX close path:
   refs[0]--, ends-- at zero, free the pair when both ends are gone). */
void sbx_upair_release(int pi){
 u64 lf = spin_lock(&ux_lock);
 if(pi >= 0 && pi < UPAIR_MAX && upairs[pi].used){
  upair_t* up = &upairs[pi];
  if(up->refs[0] > 0) up->refs[0]--;
  if(up->refs[0] == 0){ if(up->ends > 0) up->ends--; }
  if(up->ends == 0) up->used = false;
 }
 spin_unlock(&ux_lock, lf);
}
/* Free a pair that was never handed to a process (spawn failed after
   alloc). Must not be used once the renderer end is installed. */
void sbx_upair_destroy(int pi){
 if(pi < 0 || pi >= UPAIR_MAX) return;
 u64 lf = spin_lock(&ux_lock);
 upairs[pi].refs[0] = 0; upairs[pi].refs[1] = 0; upairs[pi].ends = 0; upairs[pi].used = false;
 spin_unlock(&ux_lock, lf);
}
/* Host-side byte-stream access to pipe 0. Semantics are upair_read /
   upair_write's: read returns 0 on EOF (renderer end gone), -11 when
   empty; write returns bytes written, -11 when full, -32 when the
   peer shut its read side. */
long sbx_upair_read(int pi, u8* dst, u64 len){
 if(pi < 0 || pi >= UPAIR_MAX || !upairs[pi].used) return -32;
 return upair_read(&upairs[pi], 0, dst, len);
}
long sbx_upair_write(int pi, const u8* src, u64 len){
 if(pi < 0 || pi >= UPAIR_MAX || !upairs[pi].used) return -32;
 return upair_write(&upairs[pi], 0, src, len);
}
/* Create a pixel memfd for the host session. Returns the slot index,
   or -1. The slot starts with refs=1 (the host's hold) and its size
   pre-set; the renderer ftruncates to the same size and mmaps it. */
int sbx_mfd_create(u64 size){
 if(size == 0 || size > MFD_MAX_BYTES) return -1;
 for(int i = 0; i < LX_MFD_MAX; i++){
  if(lx_mfds[i].inuse) continue;
  lxmfd_t* m = &lx_mfds[i];
  m->inuse = true; m->refs = 1; m->size = 0; m->pos = 0;
  if(!mfd_grow(m, size)){ m->inuse = false; m->refs = 0; return -1; }
  m->size = size;
  return i;
 }
 return -1;
}
/* Host-side read of a memfd slot (the pixel blit path). */
long sbx_mfd_read_at(int inst, u64 off, u8* dst, u64 len){
 if(inst < 0 || inst >= LX_MFD_MAX || !lx_mfds[inst].inuse) return -9;
 return mfd_read_at(&lx_mfds[inst], off, dst, len);
}
/* Release the host's hold on a memfd slot (same rule as lx_mfd_unref:
   free storage only when the last ref drops). */
void sbx_mfd_release(int inst){ lx_mfd_unref(inst); }

static long lx_upair_write_all(proc_t* pr, ep_t* e, const u8* src, u64 len, bool dontwait){
 u64 done = 0;
 if(!len) return 0;
 for(;;){
  long r = upair_write(&upairs[e->vfd], e->pipe & 1, src + done, len - done);
  if(r > 0){ done += (u64)r; if(done >= len) return (long)done; continue; }
  if(r == -11 && !e->nb && !dontwait){ if(lx_eintr_pending(pr)) return done ? (long)done : -4; net_poll(); thread_sleep_ticks(1); continue; }
  return done ? (long)done : r;
 }
}

/* A-9: synthetic /dev/null, /dev/zero, /proc/self/{stat,cmdline,maps}.
   Real Android userland reads these during startup (bionic
   pthread_getattr_np wants stat/maps, libc's crash path wants
   /dev/null); the guest has neither /proc nor a device layer, so the
   lx personality synthesizes them per-process. */
static bool str_eq(const char* a, const char* b){ while(*a && *a == *b){ a++; b++; } return *a == *b; }
static int sf_dec(char* b, u64 v){ char t[20]; int i = 0; if(!v) t[i++] = '0'; while(v){ t[i++] = (char)('0' + (v % 10)); v /= 10; } int n = 0; while(i) b[n++] = t[--i]; return n; }
static int sf_hexw(char* b, u64 v, int w){ const char* h = "0123456789abcdef"; int n = 0; for(int sh = (w - 1) * 4; sh >= 0; sh -= 4) b[n++] = h[(v >> sh) & 15]; return n; }
static int sf_str(char* b, const char* s){ int n = 0; while(s[n]){ b[n] = s[n]; n++; } return n; }
static int lx_lease_break_time = 45;   /* o128: /proc/sys/fs/lease-break-time backing store (writable sysctl) */
static int synth_content(proc_t* pr, int id, char* buf){
 if(id == 1){ int n = 0; const char* p = pr->lx_path[0] ? pr->lx_path : "prog"; while(p[n]){ buf[n] = p[n]; n++; } buf[n++] = 0; return n; }
 if(id == 2){
  int n = 0; u64 top = pr->lx_stack_top;
  u64 elo = pr->entry & ~0xFFFFFULL;
  n += sf_hexw(buf + n, elo, 12); buf[n++] = '-'; n += sf_hexw(buf + n, elo + 0x100000, 12); n += sf_str(buf + n, " r-xp 00000000 00:00 0 "); n += sf_str(buf + n, pr->lx_path[0] ? pr->lx_path : "prog"); buf[n++] = '\n';
  n += sf_hexw(buf + n, top - 0x1000000ULL, 12); buf[n++] = '-'; n += sf_hexw(buf + n, top, 12); n += sf_str(buf + n, " rw-p 00000000 00:00 0 [stack]\n");
  return n;
 }
 if(id == 4){                                    /* /proc/<pid>/status — P1 */
  int n = 0;
  const char* cm = pr->lx_path[0] ? pr->lx_path : "prog"; const char* bs = cm; for(const char* q = cm; *q; q++) if(*q == '/') bs = q + 1;
  n += sf_str(buf + n, "Name:\t"); n += sf_str(buf + n, bs); buf[n++] = '\n';
  { u32 st = sched_state_of(pr->tid); const char* sw = (pr->lx_zombie || st == 2) ? "Z (zombie)" : (st == 3 ? "S (sleeping)" : "R (running)"); n += sf_str(buf + n, "State:\t"); n += sf_str(buf + n, sw); buf[n++] = '\n'; }   /* o104: real state, as in stat */
  n += sf_str(buf + n, "Pid:\t"); n += sf_dec(buf + n, (u64)pr->tid); buf[n++] = '\n';
  n += sf_str(buf + n, "PPid:\t"); n += sf_dec(buf + n, (u64)pr->lx_ppid); buf[n++] = '\n';
  n += sf_str(buf + n, "Uid:\t"); n += sf_dec(buf + n, (u64)pr->lx_ruid); buf[n++] = '\t'; n += sf_dec(buf + n, (u64)pr->lx_euid); buf[n++] = '\t'; n += sf_dec(buf + n, (u64)pr->lx_suid); buf[n++] = '\t'; n += sf_dec(buf + n, (u64)pr->lx_euid); buf[n++] = '\n';
  n += sf_str(buf + n, "Gid:\t"); n += sf_dec(buf + n, (u64)pr->lx_rgid); buf[n++] = '\t'; n += sf_dec(buf + n, (u64)pr->lx_egid); buf[n++] = '\t'; n += sf_dec(buf + n, (u64)pr->lx_sgid); buf[n++] = '\t'; n += sf_dec(buf + n, (u64)pr->lx_egid); buf[n++] = '\n';
  u64 vm = (pr->lx_brk_cur > pr->lx_brk) ? (pr->lx_brk_cur - pr->lx_brk) / 1024 : 0;
  n += sf_str(buf + n, "VmSize:\t"); n += sf_dec(buf + n, 4096 + vm); n += sf_str(buf + n, " kB\n");
  n += sf_str(buf + n, "Threads:\t1\n");
  { lxthr_t* lt = lx_cur_thr();
    n += sf_str(buf + n, "SigPnd:\t"); n += sf_hexw(buf + n, lx_cur_pend(pr, lt), 16); buf[n++] = '\n';
    n += sf_str(buf + n, "SigBlk:\t"); n += sf_hexw(buf + n, lt ? lt->sigmask : 0, 16); buf[n++] = '\n'; }
  u64 cgt = 0; for(int sg = 1; sg < 65; sg++) if(pr->lx_sighand[sg] > 1) cgt |= (1ULL << (sg - 1));
  n += sf_str(buf + n, "SigCgt:\t"); n += sf_hexw(buf + n, cgt, 16); buf[n++] = '\n';
  return n;
 }
 if(id == 7){ static const u8 gz[176] = {31, 139, 8, 0, 0, 0, 0, 0, 2, 255, 109, 141, 177, 10, 194, 48, 20, 69, 247, 126, 197, 131, 46, 186, 180, 155, 32, 78, 213, 164, 37, 160, 9, 152, 170, 56, 133, 210, 190, 214, 96, 76, 164, 77, 193, 250, 245, 70, 28, 116, 112, 62, 231, 158, 27, 71, 49, 100, 163, 119, 183, 202, 235, 186, 50, 102, 130, 14, 45, 246, 149, 199, 6, 90, 109, 112, 5, 68, 0, 23, 37, 80, 194, 202, 228, 45, 27, 124, 128, 144, 176, 72, 150, 112, 197, 222, 162, 129, 218, 217, 86, 119, 99, 24, 105, 103, 97, 54, 76, 214, 95, 48, 228, 32, 189, 247, 174, 78, 63, 56, 233, 158, 243, 40, 14, 129, 141, 224, 57, 43, 84, 201, 118, 84, 113, 9, 122, 0, 235, 60, 12, 232, 191, 140, 132, 67, 150, 159, 255, 178, 195, 90, 102, 92, 73, 86, 112, 74, 148, 56, 210, 125, 190, 21, 167, 95, 243, 5, 68, 43, 117, 173, 210, 0, 0, 0}; for(int i = 0; i < 176; i++) buf[i] = (char)gz[i]; return 176; }   /* o104: /proc/config.gz (gzip of a minimal truthful config) */
 if(id == 6){ int n = 0; n += sf_str(buf + n, "/dev/root / ext2 rw,relatime 0 0\n"); n += sf_str(buf + n, "proc /proc proc rw,relatime 0 0\n");
  lx_mnt_init(); proc_t* cp = proc_by_tid(sched_current_tid());   /* o145: append the reader's bind mounts */
  if(cp && cp->linux){ lx_mnt_t* mt = &lx_mnt_pool[cp->lx_mnt]; for(int i = 0; i < mt->n && n < 700; i++){ n += sf_str(buf + n, mt->src[i]); buf[n++] = ' '; n += sf_str(buf + n, mt->dst[i]); n += sf_str(buf + n, " ext2 rw,bind 0 0\n"); } }
  return n; }   /* o104: /proc/mounts */
 if(id == 5){                                    /* /proc/meminfo (o103): PMM-derived, KiB. Must stay < 1024 bytes (synth buffer). */
  int n = 0; u64 tot = pmm_total_pages() * 4, fre = pmm_free_pages() * 4;
  n += sf_str(buf + n, "MemTotal:       "); n += sf_dec(buf + n, tot); n += sf_str(buf + n, " kB\n");
  n += sf_str(buf + n, "MemFree:        "); n += sf_dec(buf + n, fre); n += sf_str(buf + n, " kB\n");
  n += sf_str(buf + n, "MemAvailable:   "); n += sf_dec(buf + n, fre); n += sf_str(buf + n, " kB\n");
  n += sf_str(buf + n, "Buffers:             0 kB\nCached:              0 kB\nSwapCached:          0 kB\nActive:              0 kB\nInactive:            0 kB\nSwapTotal:           0 kB\nSwapFree:            0 kB\nDirty:               0 kB\nWriteback:           0 kB\nMapped:              0 kB\nShmem:               0 kB\nSlab:                0 kB\n");
  return n;
 }
 if(id == 8){                                    /* o122: /proc/cpuinfo - one compact stanza per online CPU (fits the 1024B synth buffer up to 8) */
  extern u32 acpi_cpu_count(void);
  int cpus = (int)acpi_cpu_count(); if(cpus < 1) cpus = 1; if(cpus > 8) cpus = 8;
  int n = 0;
  for(int c = 0; c < cpus; c++){
   n += sf_str(buf + n, "processor\t: "); n += sf_dec(buf + n, (u64)c);
   n += sf_str(buf + n, "\nmodel name\t: Alex OS Virtual CPU\ncpu MHz\t\t: 1000.000\ncache size\t: 512 KB\nbogomips\t: 2000.00\n\n");
   if(n > 880) break;
  }
  return n;
 }
 if(id == 9){ static const char t[] = "nodev\tproc\nnodev\tsysfs\nnodev\ttmpfs\nnodev\tdevpts\nnodev\tramfs\n\text2\n\tfat\n"; int n = 0; while(t[n]){ buf[n] = t[n]; n++; } return n; }   /* /proc/filesystems */
 if(id == 10){ int n = 0; n += sf_str(buf + n, "Linux version "); n += sf_str(buf + n, LONGOS_VERSION); n += sf_str(buf + n, " (alexos@build) (clang) #1 SMP Alex OS\n"); return n; }   /* /proc/version */
 if(id == 11){                                   /* /proc/uptime: seconds.idle, two decimals */
  u64 ticks = sched_ticks_count(); u64 secs = ticks / 100, hund = (ticks % 100);
  extern u32 acpi_cpu_count(void); int cpus = (int)acpi_cpu_count(); if(cpus < 1) cpus = 1;
  u64 idle = secs * (u64)cpus;
  int n = 0; n += sf_dec(buf + n, secs); buf[n++] = '.'; buf[n++] = (char)('0' + (hund / 10)); buf[n++] = (char)('0' + (hund % 10)); buf[n++] = ' ';
  n += sf_dec(buf + n, idle); buf[n++] = '.'; buf[n++] = '0'; buf[n++] = '0'; buf[n++] = '\n'; return n;
 }
 if(id == 12){                                   /* /proc/loadavg */
  int live = 0, last = 0; for(int i = 0; i < MAXPROCS; i++) if(procs[i].used && procs[i].linux){ live++; if(procs[i].tid > last) last = procs[i].tid; }
  int n = 0; n += sf_str(buf + n, "0.00 0.00 0.00 1/"); n += sf_dec(buf + n, (u64)(live + 1)); buf[n++] = ' '; n += sf_dec(buf + n, (u64)last); buf[n++] = '\n'; return n;
 }
 if(id == 13){ int n = 0; n += sf_str(buf + n, "32768\n"); return n; }   /* /proc/sys/kernel/pid_max (o120 gap list: getpid01) */
 if(id == 14){ lx_uts_init(); proc_t* cp = proc_by_tid(sched_current_tid()); int n = 0; n += sf_str(buf + n, (cp && cp->linux) ? lx_uts_pool[cp->lx_uts].nodename : lx_uts_pool[0].nodename); buf[n++] = '\n'; return n; }  /* o144: hostname = the reader's UTS nodename */
 if(id == 15){ int n = 0; n += sf_str(buf + n, LONGOS_VERSION); buf[n++] = '\n'; return n; }   /* osrelease = uname release */
 if(id == 16){                                   /* /proc/stat (global) */
  u64 ticks = sched_ticks_count();
  int n = 0; n += sf_str(buf + n, "cpu  0 0 0 "); n += sf_dec(buf + n, ticks); n += sf_str(buf + n, " 0 0 0 0 0 0\n");
  u64 bt = rtc_epoch_now() - ticks / 100;
  n += sf_str(buf + n, "btime "); n += sf_dec(buf + n, bt); buf[n++] = '\n';
  n += sf_str(buf + n, "processes 1\nprocs_running 1\nprocs_blocked 0\n"); return n;
 }
 if(id == 18){ int n = 0; n += sf_dec(buf + n, (u64)lx_lease_break_time); buf[n++] = '\n'; return n; }   /* o128: /proc/sys/fs/lease-break-time - kernel default 45; fcntl33 setup reads AND rewrites it (was ENOENT -> TBROK) */
 if(id == 17){                                   /* /proc/net/dev - format-true, counters zero (net layer keeps none) */
  int n = 0;
  n += sf_str(buf + n, "Inter-|   Receive                                                |  Transmit\n face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n");
  n += sf_str(buf + n, "    lo:       0       0    0    0    0     0          0         0       0       0    0    0    0     0       0          0\n  eth0:       0       0    0    0    0     0          0         0       0       0    0    0    0     0       0          0\n");
  return n;
 }
 if(id >= 40 && id <= 49){                       /* o122: /sys/class/net/<if>/<field> */
  bool lo = id >= 45; int fld = id - (lo ? 45 : 40);
  int n = 0;
  if(fld == 0){ if(lo){ n += sf_str(buf + n, "00:00:00:00:00:00\n"); } else { u8 mac[6]; net_my_mac(mac); const char* h = "0123456789abcdef"; for(int k = 0; k < 6; k++){ buf[n++] = h[mac[k] >> 4]; buf[n++] = h[mac[k] & 15]; buf[n++] = (k < 5) ? ':' : '\n'; } } return n; }
  if(fld == 1){ n += sf_str(buf + n, lo ? "65536\n" : "1500\n"); return n; }
  if(fld == 2){ n += sf_str(buf + n, lo ? "0x49\n" : "0x1043\n"); return n; }
  if(fld == 3){ n += sf_str(buf + n, lo ? "unknown\n" : "up\n"); return n; }
  n += sf_str(buf + n, lo ? "772\n" : "1\n"); return n;
 }
 if(id == 60){ extern u32 acpi_cpu_count(void); int cpus = (int)acpi_cpu_count(); if(cpus < 1) cpus = 1; int n = 0; buf[n++] = '0'; if(cpus > 1){ buf[n++] = '-'; n += sf_dec(buf + n, (u64)(cpus - 1)); } buf[n++] = '\n'; return n; }   /* /sys/devices/system/cpu/online */
 if(id == 61){ int n = 0; n += sf_dec(buf + n, fs_part_sectors()); buf[n++] = '\n'; return n; }   /* /sys/class/block/nvme0n1/size */
 if(id == 62){ int n = 0; n += sf_str(buf + n, "0\n"); return n; }
 if(id == 63){ int n = 0; n += sf_str(buf + n, "259:0\n"); return n; }
 /* stat: 52 fields; numbers below are fields 4..52, startstack at field 28 */
 u64 v[49]; for(int i = 0; i < 49; i++) v[i] = 0;
 { u64 uu = 0, kk = 0, a, b;                    /* fields 14/15: real per-thread run ticks (o104: clock_gettime01's setup spins on utime==0) */
   sched_tid_times(pr->tid, &a, &b); uu += a; kk += b;
   for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr && lx_thrs[i].tid != pr->tid){ sched_tid_times(lx_thrs[i].tid, &a, &b); uu += a; kk += b; }
   v[10] = uu; v[11] = kk; }
 v[0] = 1; v[1] = (u64)pr->tid; v[2] = (u64)pr->tid; v[5] = 4194304; v[14] = 20; v[16] = 1; v[24] = pr->lx_stack_top - 0x2000;
 int n = 0;
 n += sf_dec(buf + n, (u64)pr->tid); n += sf_str(buf + n, " (");
 const char* cm = pr->lx_path[0] ? pr->lx_path : "prog"; const char* bs = cm; for(const char* q = cm; *q; q++) if(*q == '/') bs = q + 1;
 n += sf_str(buf + n, bs); { u32 st = sched_state_of(pr->tid); char sc = (pr->lx_zombie || st == 2) ? 'Z' : (st == 3 ? 'S' : 'R'); n += sf_str(buf + n, ") "); buf[n++] = sc; }   /* o104: real state char (was hardwired R - tst_process_state_wait2 polls for 'S' and never saw it) */
 for(int i = 0; i < 49; i++){ buf[n++] = ' '; n += sf_dec(buf + n, v[i]); }
 buf[n++] = '\n';
 return n;
}
static proc_t* synth_target(proc_t* reader, int vfd);
static long synth_read(proc_t* pr, ep_t* e, u8* dst, u64 len){
 char buf[1024]; int total = synth_content(synth_target(pr, e->vfd), e->vfd & 0xFF, buf);
 int pos = e->pipe; if(pos >= total) return 0;
 u64 n = len; if(pos + (int)n > total) n = (u64)(total - pos);
 for(u64 i = 0; i < n; i++) dst[i] = (u8)buf[pos + (int)i];
 e->pipe = pos + (int)n; return (long)n;
}
static int synth_id_for_path(const char* a){
 if(str_eq(a, "/proc/self/stat")) return 0;
 if(str_eq(a, "/proc/self/cmdline")) return 1;
 if(str_eq(a, "/proc/self/maps")) return 2;
 if(str_eq(a, "/proc/self/status")) return 4;
 if(str_eq(a, "/proc/meminfo")) return 5;
 if(str_eq(a, "/proc/mounts")) return 6;
 if(str_eq(a, "/proc/config.gz")) return 7;
 if(str_eq(a, "/proc/cpuinfo")) return 8;          /* o122 */
 if(str_eq(a, "/proc/filesystems")) return 9;
 if(str_eq(a, "/proc/version")) return 10;
 if(str_eq(a, "/proc/uptime")) return 11;
 if(str_eq(a, "/proc/loadavg")) return 12;
 if(str_eq(a, "/proc/sys/kernel/pid_max")) return 13;
 if(str_eq(a, "/proc/sys/kernel/hostname")) return 14;
 if(str_eq(a, "/proc/sys/kernel/osrelease")) return 15;
 if(str_eq(a, "/proc/stat")) return 16;
 if(str_eq(a, "/proc/net/dev")) return 17;
 if(str_eq(a, "/proc/sys/fs/lease-break-time")) return 18;   /* o128 */
 if(str_eq(a, "/sys/class/net/eth0/address")) return 40;
 if(str_eq(a, "/sys/class/net/eth0/mtu")) return 41;
 if(str_eq(a, "/sys/class/net/eth0/flags")) return 42;
 if(str_eq(a, "/sys/class/net/eth0/operstate")) return 43;
 if(str_eq(a, "/sys/class/net/eth0/type")) return 44;
 if(str_eq(a, "/sys/class/net/lo/address")) return 45;
 if(str_eq(a, "/sys/class/net/lo/mtu")) return 46;
 if(str_eq(a, "/sys/class/net/lo/flags")) return 47;
 if(str_eq(a, "/sys/class/net/lo/operstate")) return 48;
 if(str_eq(a, "/sys/class/net/lo/type")) return 49;
 if(str_eq(a, "/sys/devices/system/cpu/online")) return 60;
 if(str_eq(a, "/sys/class/block/nvme0n1/size")) return 61;
 if(str_eq(a, "/sys/class/block/nvme0n1/removable")) return 62;
 if(str_eq(a, "/sys/class/block/nvme0n1/dev")) return 63;    /* o104: LTP's tst_kconfig BROKs the whole test when this is unreadable; the content is truthful - the listed features are genuinely absent */       /* o104: LTP's tst_path_has_mnt_flags opens it in setup (open11/12/14 BROK without it) */       /* o103: global file; LTP's tst_memutils reads it in every new-API test's setup - without it the whole subset BROKs before testing anything */
 return -1;
}
/* A-9: /proc/<pid>/{stat,cmdline,maps} and the /proc/<pid> directory
   itself (id 3) for OTHER processes too - crash_dump opens the crashed
   process's procfs entries. Returns the content id or -1; *tid_out is
   the target tid (0 = self). */
static int synth_fdnum;   /* o123b: fd number when synth_pid_for_path returns 25 */
static int synth_pid_for_path(const char* a, int* tid_out){
 *tid_out = 0; synth_fdnum = -1;
 int sid = synth_id_for_path(a);
 if(sid >= 0) return sid;
 if(str_eq(a, "/proc")) return 20;                 /* o122: synth dirs */
 if(str_eq(a, "/proc/self")) return 3;
 if(str_eq(a, "/proc/sys")) return 21;
 if(str_eq(a, "/proc/sys/kernel")) return 22;
 if(str_eq(a, "/proc/net")) return 23;
 if(str_eq(a, "/sys")) return 70;
 if(str_eq(a, "/sys/class")) return 71;
 if(str_eq(a, "/sys/class/net")) return 72;
 if(str_eq(a, "/sys/class/block")) return 73;
 if(str_eq(a, "/sys/class/block/nvme0n1")) return 74;
 if(str_eq(a, "/sys/class/net/eth0")) return 75;
 if(str_eq(a, "/sys/class/net/lo")) return 76;
 if(str_eq(a, "/sys/devices")) return 77;
 if(str_eq(a, "/sys/devices/system")) return 78;
 if(str_eq(a, "/sys/devices/system/cpu")) return 79;
 if(str_eq(a, "/proc/self/fd")) return 24;          /* o123b */
 if(str_eq(a, "/dev/fd")) return 24;
 { const char* p = 0;
   if(a[0] == '/' && a[1] == 'p' && a[2] == 'r' && a[3] == 'o' && a[4] == 'c' && a[5] == '/' && a[6] == 's' && a[7] == 'e' && a[8] == 'l' && a[9] == 'f' && a[10] == '/' && a[11] == 'f' && a[12] == 'd' && a[13] == '/') p = a + 14;
   if(a[0] == '/' && a[1] == 'd' && a[2] == 'e' && a[3] == 'v' && a[4] == '/' && a[5] == 'f' && a[6] == 'd' && a[7] == '/') p = a + 8;
   if(p && p[0] >= '0' && p[0] <= '9'){
    int n = 0, i = 0; while(p[i] >= '0' && p[i] <= '9'){ n = n * 10 + (p[i] - '0'); i++; }
    if(p[i] == 0){ synth_fdnum = n; return 25; }
   }
 }
 if(a[0] != '/' || a[1] != 'p' || a[2] != 'r' || a[3] != 'o' || a[4] != 'c' || a[5] != '/') return -1;
 int i = 6; int tid = 0; bool any = false;
 while(a[i] >= '0' && a[i] <= '9'){ tid = tid * 10 + (a[i] - '0'); i++; any = true; }
 if(!any) return -1;
 *tid_out = tid;
 if(a[i] == 0) return 3;
 if(a[i] != '/') return -1;
 const char* rest = a + i + 1;
 if(str_eq(rest, "stat")) return 0;
 if(str_eq(rest, "cmdline")) return 1;
 if(str_eq(rest, "maps")) return 2;
 if(str_eq(rest, "status")) return 4;
 if(str_eq(rest, "fd")) return 24;                  /* o123b: /proc/<pid>/fd dir */
 if(rest[0] == 'f' && rest[1] == 'd' && rest[2] == '/' && rest[3] >= '0' && rest[3] <= '9'){
  int n = 0, i = 3; while(rest[i] >= '0' && rest[i] <= '9'){ n = n * 10 + (rest[i] - '0'); i++; }
  if(rest[i] == 0){ synth_fdnum = n; return 25; }   /* /proc/<pid>/fd/<n> */
 }
 return -1;
}
static proc_t* synth_target(proc_t* reader, int vfd){
 int tid = vfd >> 8;
 if(!tid) return reader;
 proc_t* t = proc_by_tid(tid);
 return t ? t : reader;
}

/* o123b: readlink target for /proc/<pid>/fd/<n> (and ttyname, which
 * resolves through it in both musl and glibc). Returns length or -1. */
static int lx_fd_link_target(proc_t* tp, int fd, char* out){
 if(!tp || fd < 0 || fd > 1023 || !tp->ep[fd].kind) return -1;
 ep_t* e = &tp->ep[fd];
 int n = 0;
 switch(e->kind){
  case EP_VFS: { const char* p = vfs_fd_path(e->vfd); if(!p) return -1; while(p[n]){ out[n] = p[n]; n++; } break; }
  case EP_PTYS: n += sf_str(out + n, "/dev/pts/"); n += sf_dec(out + n, (u64)e->vfd); break;
  case EP_PTYM: n += sf_str(out + n, "/dev/ptmx"); break;
  case EP_TTY: case EP_KBD: n += sf_str(out + n, "/dev/tty"); break;
  case EP_NULL: n += sf_str(out + n, e->vfd == 1 ? "/dev/zero" : e->vfd == 2 ? "/dev/urandom" : "/dev/null"); break;
  case EP_PIPE_R: case EP_PIPE_W: n += sf_str(out + n, "pipe:["); n += sf_dec(out + n, (u64)(5000 + e->pipe)); out[n++] = ']'; break;
  case EP_SOCK_TCP: case EP_SOCK_UDP: case EP_UNIX: case EP_UX: case EP_NL:
   n += sf_str(out + n, "socket:["); n += sf_dec(out + n, (u64)(7000 + e->vfd)); out[n++] = ']'; break;
  case EP_MEMFD: n += sf_str(out + n, "/memfd: (deleted)"); break;
  case EP_EVENTFD: n += sf_str(out + n, "anon_inode:[eventfd]"); break;
  case EP_TIMERFD: n += sf_str(out + n, "anon_inode:[timerfd]"); break;
  case EP_EPOLL: n += sf_str(out + n, "anon_inode:[eventpoll]"); break;
  case EP_SIGNALFD: n += sf_str(out + n, "anon_inode:[signalfd]"); break;
  case EP_INOTIFY: n += sf_str(out + n, "anon_inode:inotify"); break;
  default: n += sf_str(out + n, "anon_inode:[unknown]"); break;
 }
 out[n] = 0;
 return n;
}

/* o122: synthetic directory machinery. Directory ids: 3 (per-pid),
 * 20-23 (/proc tree), 70-79 (/sys tree). Children are fixed tables,
 * except /proc which also lists live pids after its fixed names. */
static bool synth_is_dir(int id){ return id == 3 || id == 24 || (id >= 20 && id <= 23) || (id >= 70 && id <= 79); }
static int synth_dir_child(int id, proc_t* target, int idx, char* name, int* dtype){
 static const char* pid_kids[5] = { "stat", "cmdline", "maps", "status", "fd" };
 static const char* proc_kids[12] = { "self", "sys", "net", "cpuinfo", "filesystems", "version", "uptime", "loadavg", "stat", "meminfo", "mounts", "config.gz" };
 static const bool proc_kids_dir[12] = { true, true, true, false, false, false, false, false, false, false, false, false };
 static const char* sysk_kids[3] = { "pid_max", "hostname", "osrelease" };
 static const char* if_kids[5] = { "address", "mtu", "flags", "operstate", "type" };
 static const char* blk_kids[3] = { "size", "removable", "dev" };
 const char* nm = 0; bool d = false;
 switch(id){
  case 3: if(idx < 5){ nm = pid_kids[idx]; d = (idx == 4); } break;
  case 24: {                                          /* o123b: /proc/<pid>/fd - one symlink entry per open fd of the target */
   if(!target) return 0;
   int seen = 0;
   for(int fd = 0; fd < 1024; fd++) if(target->ep[fd].kind){
    if(seen == idx){ int n2 = 0; char t[8]; int m = 0; int v = fd; if(!v) t[m++] = '0'; while(v){ t[m++] = (char)('0' + (v % 10)); v /= 10; } while(m) name[n2++] = t[--m]; name[n2] = 0; *dtype = 10; return 1; }
    seen++;
   }
   return 0;
  }
  case 20:
   if(idx < 12){ nm = proc_kids[idx]; d = proc_kids_dir[idx]; }
   else { int k = idx - 12, seen = 0;
    for(int i = 0; i < MAXPROCS; i++) if(procs[i].used && procs[i].linux){
     if(seen == k){ int n = 0; u64 v = (u64)procs[i].tid; char t[12]; int m = 0; if(!v) t[m++] = '0'; while(v){ t[m++] = (char)('0' + (v % 10)); v /= 10; } while(m) name[n++] = t[--m]; name[n] = 0; return 1; }
     seen++;
    }
    return 0;
   }
   break;
  case 21: if(idx == 0){ nm = "kernel"; d = true; } break;
  case 22: if(idx < 3){ nm = sysk_kids[idx]; } break;
  case 23: if(idx == 0){ nm = "dev"; } break;
  case 70: if(idx == 0){ nm = "class"; d = true; } else if(idx == 1){ nm = "devices"; d = true; } break;
  case 71: if(idx == 0){ nm = "net"; d = true; } else if(idx == 1){ nm = "block"; d = true; } break;
  case 72: if(idx == 0){ nm = "eth0"; d = true; } else if(idx == 1){ nm = "lo"; d = true; } break;
  case 73: if(idx == 0){ nm = "nvme0n1"; d = true; } break;
  case 74: if(idx < 3){ nm = blk_kids[idx]; } break;
  case 75: case 76: if(idx < 5){ nm = if_kids[idx]; } break;
  case 77: if(idx == 0){ nm = "system"; d = true; } break;
  case 78: if(idx == 0){ nm = "cpu"; d = true; } break;
  case 79: if(idx == 0){ nm = "online"; } break;
  default: return 0;
 }
 if(!nm) return 0;
 int n = 0; while(nm[n]){ name[n] = nm[n]; n++; } name[n] = 0;
 *dtype = d ? 4 : 8;
 return 1;
}


static bool lx_range_ok(proc_t* pr, u64 va, u64 n);   /* defined with the lx syscall helpers below */

/* o93: named AF_UNIX sockets (filesystem nodes). A ux entry lives from
   bind until unlink (or until last close after unlink); closing a bound
   fd only marks it dead - the node stays, like Linux. Stream data flows
   through upairs (accept hands the server end out); datagrams queue here
   with sender addresses and message boundaries intact. Abstract addresses
   (sun_path[0]==0) are not supported in v1. Datagram payload cap 4096,
   queue depth 8; SCM_RIGHTS is P6 work. ux_scratch is used only inside a
   single syscall (gather/scatter), never held across calls. */
#define UX_MAX 16
#define UX_PEND 16
#define UX_DG_MAX 8
#define UX_DG_CAP 4096
typedef struct { u16 len; u8 slen; char sender[108]; u8 data[UX_DG_CAP]; } ux_dg_t;
typedef struct { bool used; bool dead; bool bound; bool path_valid; bool listening;
 int type; char path[108]; char peer_path[108]; int refs; int backlog;
 int pend[UX_PEND]; int ph, pt, pcnt; int peer_ux; bool sink;
 ux_dg_t dg[UX_DG_MAX]; int dh, dt, dcnt; } ux_t;
static ux_t uxs[UX_MAX];
/* p6b1hunt: uxs[] slot claim/free and refs mutation must be atomic
   across CPUs - the LX syscall path is not globally serialized, and
   two concurrent socket() calls could both claim slot 0 (check-then-
   act in ux_alloc), after which one process's close drove the shared
   entry dead under the other's bind, and its listen read dead ->
   EINVAL. Leaf lock, same discipline as lx_map_lock (o113); the
   lock itself is declared with upairs[] above (its first users are
   the sbx host helpers). */
static u8 ux_scratch[UX_DG_CAP];
static int ux_alloc(void){ u64 lf = spin_lock(&ux_lock); int r = -1; for(int i = 0; i < UX_MAX; i++) if(!uxs[i].used){ ux_t* u = &uxs[i]; u->used = true; u->dead = false; u->bound = false; u->path_valid = false; u->listening = false; u->type = 0; u->path[0] = 0; u->peer_path[0] = 0; u->refs = 0; u->backlog = 0; u->ph = 0; u->pt = 0; u->pcnt = 0; u->peer_ux = -1; u->sink = false; u->dh = 0; u->dt = 0; u->dcnt = 0; r = i; break; } spin_unlock(&ux_lock, lf); return r; }
static void ux_maybe_free_locked(int xi){ ux_t* u = &uxs[xi]; if(u->used && u->refs <= 0 && !u->path_valid) u->used = false; }
static ux_t* ux_by_path(const char* apath){ for(int i = 0; i < UX_MAX; i++) if(uxs[i].used && uxs[i].path_valid && str_eq(uxs[i].path, apath)) return &uxs[i]; return 0; }

/* o95: kernel syslog sink. A datagram to /dev/log with no userspace
 * socket bound there is appended to /var/log/syslog on the ext2
 * volume (payload as sent, one line) and echoed to serial. A bound
 * receiver always wins; a future syslogd takes over by unlinking the
 * node and binding its own socket, which is the normal stale-socket
 * dance. The node is created on first use so stat /dev/log works. */
static u8 sl_line[4100];
static void syslog_sink_write(const u8* data, u64 len){
 if(!fs_is_ext2()) return;
 bool isdir = false; u64 sz = 0;
 if(!fs_path_info64("/dev", &isdir, &sz)) fs_mkdir("/dev");
 if(!fs_path_info64("/dev/log", &isdir, &sz)) fs_create_sock("/dev/log");
 if(!fs_path_info64("/var/log", &isdir, &sz)) fs_mkdir("/var/log");
 u64 n = len > 4096 ? 4096 : len;
 for(u64 k = 0; k < n; k++) sl_line[k] = data[k];
 sl_line[n] = '\n'; sl_line[n + 1] = 0;
 if(!fs_path_info64("/var/log/syslog", &isdir, &sz)) fs_create_file("/var/log/syslog", sl_line, n + 1);
 else fs_write_range("/var/log/syslog", sz, sl_line, n + 1);
 serial_text("[SYSLOG] "); serial_text((const char*)sl_line);
}
static void ux_path_unlinked(const char* apath){ u64 lf = spin_lock(&ux_lock); ux_t* u = ux_by_path(apath); if(u){ u->path_valid = false; ux_maybe_free_locked((int)(u - uxs)); } spin_unlock(&ux_lock, lf); }
static long ux_dg_enqueue(ux_t* dst, const char* sender, u8 slen, const u8* data, u64 len){
 u64 lf = spin_lock(&ux_lock);
 if(dst->dcnt >= UX_DG_MAX){ spin_unlock(&ux_lock, lf); return -11; }
 if(len > UX_DG_CAP){ spin_unlock(&ux_lock, lf); return -90; }
 ux_dg_t* m = &dst->dg[dst->dt]; m->len = (u16)len; m->slen = slen;
 int i = 0; if(sender) while(sender[i] && i < 107){ m->sender[i] = sender[i]; i++; } m->sender[i] = 0;
 for(u64 k = 0; k < len; k++) m->data[k] = data[k];
 dst->dt = (dst->dt + 1) % UX_DG_MAX; dst->dcnt++;
 spin_unlock(&ux_lock, lf);
 return (long)len;
}
static long ux_dg_dequeue(ux_t* u, u8* dst, u64 cap, char* sender, u8* slen, bool* trunc){
 u64 lf = spin_lock(&ux_lock);
 if(u->dcnt == 0){ spin_unlock(&ux_lock, lf); return -11; }
 ux_dg_t* m = &u->dg[u->dh];
 u64 n = m->len < cap ? m->len : cap;
 for(u64 k = 0; k < n; k++) dst[k] = m->data[k];
 if(sender){ int i = 0; while(m->sender[i]){ sender[i] = m->sender[i]; i++; } sender[i] = 0; }
 if(slen) *slen = m->slen;
 if(trunc) *trunc = m->len > cap;
 u->dh = (u->dh + 1) % UX_DG_MAX; u->dcnt--;
 spin_unlock(&ux_lock, lf);
 return (long)n;
}
/* Parse a guest sockaddr_un: family must be 1, path NUL-terminated within
   addrlen. Abstract addresses fail (v1 unsupported). */
static bool ux_parse_addr(proc_t* pr, u64 addrva, u64 addrlen, char* path_out){
 if(!addrva || addrlen < 2 || addrlen > 110) return false;
 if(!lx_range_ok(pr, addrva, addrlen)) return false;
 const u8* sa = (const u8*)(uptr)addrva;
 if((sa[0] | (sa[1] << 8)) != 1) return false;
 if(sa[2] == 0) return false;
 u64 n = 0; while(n < addrlen - 2 && n < 107 && sa[2 + n]){ path_out[n] = (char)sa[2 + n]; n++; }
 path_out[n] = 0;
 return n > 0;
}
static int ux_slen(const char* p){ int n = 0; while(p[n]) n++; return 2 + n; }
static void ux_write_addr(u8* dst, const char* path){
 dst[0] = 1; dst[1] = 0; int n = 0; while(path[n]){ dst[2 + n] = (u8)path[n]; n++; }
}
/* Establish a stream connection from an EP_UX fd to listener `sv`: the fd
   becomes the client end (0) of a fresh upair, the server end (1) queues
   on the listener. Returns 0 or negative errno. */
static long ux_stream_connect(proc_t* pr, int fd, ux_t* sv){
 ep_t* e = &pr->ep[fd];
 if(e->kind != EP_UX) return -22;
 ux_t* cl = &uxs[e->vfd];
 if(cl->listening) return -22;
 if(sv->type != 1 && sv->type != 5) return -111;
 if(sv->dead || !sv->listening) return -111;
 u64 lf = spin_lock(&ux_lock);
 if(sv->dead || !sv->listening){ spin_unlock(&ux_lock, lf); return -111; }
 if(sv->pcnt >= UX_PEND){ spin_unlock(&ux_lock, lf); return -11; }
 int pi = -1; for(int k = 0; k < UPAIR_MAX; k++) if(!upairs[k].used){ pi = k; break; }
 if(pi < 0){ spin_unlock(&ux_lock, lf); return -24; }
 upair_t* up = &upairs[pi];
 up->used = true; up->ends = 2; up->refs[0] = 1; up->refs[1] = 1; up->named = true; up->fdqn[0] = 0; up->fdqn[1] = 0;
 up->shut_rd[0] = up->shut_rd[1] = false; up->shut_wr[0] = up->shut_wr[1] = false;
 for(int d = 0; d < 2; d++){ up->r[d] = 0; up->w[d] = 0; up->cnt[d] = 0; up->own[d][0] = 0; up->peer[d][0] = 0; }
 if(cl->bound && cl->path_valid){ int i = 0; while(cl->path[i]){ up->own[0][i] = cl->path[i]; i++; } up->own[0][i] = 0; }
 { int i = 0; while(sv->path[i]){ up->peer[0][i] = sv->path[i]; up->own[1][i] = sv->path[i]; i++; } up->peer[0][i] = 0; up->own[1][i] = 0; }
 if(cl->bound && cl->path_valid){ int i = 0; while(cl->path[i]){ up->peer[1][i] = cl->path[i]; i++; } up->peer[1][i] = 0; }
 sv->pend[sv->pt] = pi; sv->pt = (sv->pt + 1) % UX_PEND; sv->pcnt++;
 cl->refs--; if(cl->refs <= 0){ cl->dead = true; ux_maybe_free_locked((int)(cl - uxs)); }
 spin_unlock(&ux_lock, lf);
 e->kind = EP_UNIX; e->vfd = pi; e->pipe = 0;
 return 0;
}

/* o94: netlink — NETLINK_ROUTE read path (P4 step 2). An EP_NL fd
   indexes nls[]; a request (sendmsg/sendto/write) is answered
   synchronously into the entry's reply queue, which recvmsg/recvfrom/
   read drains (stream semantics across the queue; MSG_PEEK does not
   consume; MSG_TRUNC as an input flag reports the full pending size,
   which is the sizing call ip/pyroute2 make). v1: dumps for
   RTM_GETLINK / RTM_GETADDR / RTM_GETROUTE over the two interfaces
   the net stack has (lo + the one NIC, whose MAC/IP/mask come from
   net.c); every other message type gets NLMSG_ERROR -95. IPv6: the
   guest has no v6 stack, so dumps carry v4 only. No multicast
   delivery (bind groups are recorded, nothing is ever pushed). */
#define NL_MAX 8
#define NL_BUF 4096
typedef struct { bool used; int refs; u32 pid; u32 groups;
 u8 buf[NL_BUF]; int len; int off; } nl_t;
static nl_t nls[NL_MAX];
static u8 nl_req[NL_BUF];
/* nl_lock: same check-then-act family as uxs[]/upairs[] - nl_alloc's
   claim, the refs mutation in ep_release/dup/clone, and the nl_req
   gather + nl_handle sequence must be atomic across CPUs (ux-family
   step: concurrent netlink users received each other's replies -
   seq cross-talk - under SMP stress). Leaf lock; nl_handle is a
   bounded synchronous formatter and never sleeps. */
static spinlock_t nl_lock;
static int nl_alloc(u32 pid){ u64 lf = spin_lock(&nl_lock); int r = -1; for(int i = 0; i < NL_MAX; i++) if(!nls[i].used){ nl_t* n = &nls[i]; n->used = true; n->refs = 1; n->pid = pid; n->groups = 0; n->len = 0; n->off = 0; r = i; break; } spin_unlock(&nl_lock, lf); return r; }
static u16 nl_g16(const u8* b, int o){ return (u16)(b[o] | (b[o + 1] << 8)); }
static u32 nl_g32(const u8* b, int o){ return (u32)b[o] | ((u32)b[o + 1] << 8) | ((u32)b[o + 2] << 16) | ((u32)b[o + 3] << 24); }
static void nl_p16(u8* b, int o, u16 v){ b[o] = (u8)v; b[o + 1] = (u8)(v >> 8); }
static void nl_p32(u8* b, int o, u32 v){ b[o] = (u8)v; b[o + 1] = (u8)(v >> 8); b[o + 2] = (u8)(v >> 16); b[o + 3] = (u8)(v >> 24); }
static int nl_attr(u8* b, int pos, u16 type, const void* data, int dlen){
 int alen = 4 + dlen; const u8* d = (const u8*)data;
 nl_p16(b, pos, (u16)alen); nl_p16(b, pos + 2, type);
 for(int i = 0; i < dlen; i++) b[pos + 4 + i] = d[i];
 int tot = (alen + 3) & ~3;
 for(int i = alen; i < tot; i++) b[pos + i] = 0;
 return pos + tot;
}
static int nl_attr_u32(u8* b, int pos, u16 type, u32 v){ u8 t[4]; nl_p32(t, 0, v); return nl_attr(b, pos, type, t, 4); }
static int nl_attr_str(u8* b, int pos, u16 type, const char* s){ int n = 0; while(s[n]) n++; return nl_attr(b, pos, type, s, n + 1); }
static int nl_hdr(u8* b, int pos, u16 type, u16 flags, u32 seq, u32 pid){
 nl_p32(b, pos, 0); nl_p16(b, pos + 4, type); nl_p16(b, pos + 6, flags); nl_p32(b, pos + 8, seq); nl_p32(b, pos + 12, pid);
 return pos + 16;
}
static int nl_plen(u32 mask){ int n = 0; for(int i = 0; i < 32; i++) if(mask & (0x80000000u >> i)) n++; return n; }
static void nl_ipb(u32 ip, u8 out[4]){ out[0] = (u8)(ip >> 24); out[1] = (u8)(ip >> 16); out[2] = (u8)(ip >> 8); out[3] = (u8)ip; }
static void nl_link_one(nl_t* nl, u32 seq, int idx){
 u8* b = nl->buf; int pos = nl->len; if(pos + 640 > NL_BUF) return;
 int start = pos;
 const char* nm; u16 typ; u32 fl; u32 mtu; u8 mac[6]; u8 bc[6]; u8 oper;
 if(idx == 1){ nm = "lo"; typ = 772; fl = 0x10049; mtu = 65536; oper = 0; for(int i = 0; i < 6; i++){ mac[i] = 0; bc[i] = 0; } }
 else { nm = "eth0"; typ = 1; fl = 0x11043; mtu = 1500; oper = 6; net_my_mac(mac); for(int i = 0; i < 6; i++) bc[i] = 0xFF; }
 pos = nl_hdr(b, pos, 16, 2, seq, nl->pid);   /* RTM_NEWLINK, NLM_F_MULTI */
 b[pos] = 0; b[pos + 1] = 0; nl_p16(b, pos + 2, typ); nl_p32(b, pos + 4, (u32)idx); nl_p32(b, pos + 8, fl); nl_p32(b, pos + 12, 0); pos += 16;
 pos = nl_attr(b, pos, 1, mac, 6);              /* IFLA_ADDRESS */
 pos = nl_attr(b, pos, 2, bc, 6);               /* IFLA_BROADCAST */
 pos = nl_attr_str(b, pos, 3, nm);              /* IFLA_IFNAME */
 pos = nl_attr_u32(b, pos, 4, mtu);             /* IFLA_MTU */
 pos = nl_attr_u32(b, pos, 13, 1000);           /* IFLA_TXQLEN */
 { u8 v = oper; pos = nl_attr(b, pos, 16, &v, 1); }   /* IFLA_OPERSTATE */
 { u8 v = 0; pos = nl_attr(b, pos, 17, &v, 1); }      /* IFLA_LINKMODE */
 pos = nl_attr_u32(b, pos, 27, 0);              /* IFLA_GROUP */
 pos = nl_attr_u32(b, pos, 31, 1);              /* IFLA_NUM_TX_QUEUES */
 pos = nl_attr_u32(b, pos, 32, 1);              /* IFLA_NUM_RX_QUEUES */
 { u8 v = 1; pos = nl_attr(b, pos, 33, &v, 1); }      /* IFLA_CARRIER */
 { u8 st[96]; for(int i = 0; i < 96; i++) st[i] = 0; pos = nl_attr(b, pos, 7, st, 96); }    /* IFLA_STATS: zeros in v1 */
 { u8 st[200]; for(int i = 0; i < 200; i++) st[i] = 0; pos = nl_attr(b, pos, 23, st, 200); } /* IFLA_STATS64: zeros in v1 */
 nl_p32(b, start, (u32)(pos - start));
 nl->len = pos;
}
static void nl_addr_one(nl_t* nl, u32 seq, int idx){
 u8* b = nl->buf; int pos = nl->len; if(pos + 160 > NL_BUF) return;
 int start = pos;
 u32 ip = (idx == 1) ? ((127u << 24) | 1u) : net_my_ip();
 int plen = (idx == 1) ? 8 : nl_plen(net_netmask());
 u8 scope = (idx == 1) ? 254 : 0;
 const char* label = (idx == 1) ? "lo" : "eth0";
 u8 ipb[4]; nl_ipb(ip, ipb);
 pos = nl_hdr(b, pos, 20, 2, seq, nl->pid);   /* RTM_NEWADDR, NLM_F_MULTI */
 b[pos] = 2; b[pos + 1] = (u8)plen; b[pos + 2] = 0x80; b[pos + 3] = scope; nl_p32(b, pos + 4, (u32)idx); pos += 8;
 pos = nl_attr(b, pos, 1, ipb, 4);              /* IFA_ADDRESS */
 pos = nl_attr(b, pos, 2, ipb, 4);              /* IFA_LOCAL */
 pos = nl_attr_str(b, pos, 3, label);           /* IFA_LABEL */
 if(idx == 2){ u8 bb[4]; nl_ipb(ip | ~net_netmask(), bb); pos = nl_attr(b, pos, 4, bb, 4); }  /* IFA_BROADCAST */
 { u8 ci[16]; nl_p32(ci, 0, 0xFFFFFFFFu); nl_p32(ci, 4, 0xFFFFFFFFu); nl_p32(ci, 8, 0); nl_p32(ci, 12, 0); pos = nl_attr(b, pos, 6, ci, 16); }  /* IFA_CACHEINFO: forever */
 pos = nl_attr_u32(b, pos, 8, 0x80);            /* IFA_FLAGS = IFA_F_PERMANENT */
 nl_p32(b, start, (u32)(pos - start));
 nl->len = pos;
}
static void nl_route_one(nl_t* nl, u32 seq, bool def){
 u8* b = nl->buf; int pos = nl->len; if(pos + 128 > NL_BUF) return;
 int start = pos;
 u32 myip = net_my_ip(); u32 mask = net_netmask();
 pos = nl_hdr(b, pos, 24, 2, seq, nl->pid);   /* RTM_NEWROUTE, NLM_F_MULTI */
 b[pos] = 2; b[pos + 1] = def ? 0 : (u8)nl_plen(mask); b[pos + 2] = 0; b[pos + 3] = 0;
 b[pos + 4] = 254; b[pos + 5] = def ? 4 : 2; b[pos + 6] = def ? 0 : 253; b[pos + 7] = 1; nl_p32(b, pos + 8, 0); pos += 12;
 if(def){ u8 gb[4]; nl_ipb(net_gateway(), gb); pos = nl_attr(b, pos, 5, gb, 4); }         /* RTA_GATEWAY */
 else { u8 db[4]; nl_ipb(myip & mask, db); pos = nl_attr(b, pos, 1, db, 4);               /* RTA_DST */
        u8 pb[4]; nl_ipb(myip, pb); pos = nl_attr(b, pos, 7, pb, 4); }                    /* RTA_PREFSRC */
 pos = nl_attr_u32(b, pos, 4, 2);               /* RTA_OIF */
 pos = nl_attr_u32(b, pos, 15, 254);            /* RTA_TABLE = RT_TABLE_MAIN */
 nl_p32(b, start, (u32)(pos - start));
 nl->len = pos;
}
static void nl_done_msg(nl_t* nl, u32 seq){
 u8* b = nl->buf; int pos = nl->len; if(pos + 20 > NL_BUF) return;
 int start = pos;
 pos = nl_hdr(b, pos, 3, 2, seq, nl->pid);   /* NLMSG_DONE, NLM_F_MULTI */
 nl_p32(b, pos, 0); pos += 4;
 nl_p32(b, start, (u32)(pos - start));
 nl->len = pos;
}
static void nl_err_msg(nl_t* nl, const u8* orig, int origlen, int err, u32 seq){
 u8* b = nl->buf; int pos = nl->len;
 int cap = origlen; if(cap > 512) cap = 512;
 if(pos + 20 + cap > NL_BUF) return;
 int start = pos;
 pos = nl_hdr(b, pos, 2, 0, seq, nl->pid);   /* NLMSG_ERROR */
 nl_p32(b, pos, (u32)err); pos += 4;
 for(int i = 0; i < cap; i++) b[pos + i] = orig[i];
 pos += cap;
 nl_p32(b, start, (u32)(pos - start));
 nl->len = pos;
}
static void nl_handle(nl_t* nl, const u8* req, int len){
 nl->len = 0; nl->off = 0;
 int pos = 0;
 while(pos + 16 <= len){
  u32 mlen = nl_g32(req, pos); u16 type = nl_g16(req, pos + 4); u16 flags = nl_g16(req, pos + 6); u32 seq = nl_g32(req, pos + 8);
  if(mlen < 16) break;
  int avail = len - pos; int thislen = (int)mlen < avail ? (int)mlen : avail;
  if(type == 18 || type == 22 || type == 26){                    /* RTM_GETLINK / GETADDR / GETROUTE */
   int idxf = 0;
   if(thislen >= 24) idxf = (int)nl_g32(req, pos + 20);          /* ifinfomsg/ifaddrmsg index field (ends at byte 24) */
   if(type == 18){ if(idxf == 0 || idxf == 1) nl_link_one(nl, seq, 1); if(idxf == 0 || idxf == 2) nl_link_one(nl, seq, 2); }
   else if(type == 22){ if(idxf == 0 || idxf == 1) nl_addr_one(nl, seq, 1); if(idxf == 0 || idxf == 2) nl_addr_one(nl, seq, 2); }
   else { nl_route_one(nl, seq, false); nl_route_one(nl, seq, true); }
   if(flags & 0x300) nl_done_msg(nl, seq);                        /* NLM_F_DUMP */
  } else nl_err_msg(nl, req + pos, thislen, -95, seq);
  pos += (int)((mlen + 3) & ~3);
 }
}
/* Drain the reply queue into dst. Returns bytes copied, the full
   pending size when MSG_TRUNC is in flags, or -11 when empty. */
static long nl_read(nl_t* nl, u8* dst, u64 cap, int flags){
 int avail = nl->len - nl->off;
 if(avail <= 0) return -11;
 u64 n = (u64)avail < cap ? (u64)avail : cap;
 for(u64 k = 0; k < n; k++) dst[k] = nl->buf[nl->off + (int)k];
 if(!(flags & 0x2)){ nl->off += (int)n; if(nl->off >= nl->len){ nl->len = 0; nl->off = 0; } }   /* MSG_PEEK keeps the queue */
 if(flags & 0x20) return avail;   /* MSG_TRUNC: report the full pending size */
 return (long)n;
}


/* A-8: /dev/binder — minimal Android binder driver.
   Stage 1 scope: handle 0 (the context manager) plus FAILED_REPLY for
   other handles; synchronous transactions with reply; one outstanding
   delivered transaction per process; parcels must not embed binder
   objects (offsets_size == 0). Object-reference translation, thread
   pools and death notifications arrive with the servicemanager stage.
   All data copies happen either under the caller's own CR3 (its ioctl
   is running) or via proc_write_bytes into a sleeping peer's tables. */
#define BND_MAXREC 32
#define BND_MAXDATA 8192
#define BND_ST_QUEUED 1
#define BND_ST_DELIVERED 2
#define BND_ST_REPLIED 3
typedef struct { bool used; int from, to; u32 code, flags; u32 dlen; u8* data; u32 rlen; u8* reply; int state; bool tc_sent; int fail; u64 tgt; u64 cookie; u32 olen; u8* offs; u32 rolen; u8* roffs; int slot; int slot_owner; } bndrec_t;
static bndrec_t bnd_recs[BND_MAXREC];
static int bnd_mgr_tid = -1;
#define BND_NSLOT 4
#define BND_SLOT_SIZE 0x4000
static u64 bnd_stride(proc_t* pr){ return pr->bnd_len >= BND_SLOT_SIZE ? BND_SLOT_SIZE : pr->bnd_len; }
static int bnd_nslots(proc_t* pr){ if(!pr->bnd_va || !pr->bnd_len) return 0; u64 n = pr->bnd_len / bnd_stride(pr); return n > BND_NSLOT ? BND_NSLOT : (int)n; }
static int bnd_slot_alloc(proc_t* pr){ int ns = bnd_nslots(pr); for(int k = 0; k < ns; k++) if(!(pr->bnd_slotmask & (1 << k))){ pr->bnd_slotmask |= (u8)(1 << k); return k; } return -1; }

/* A-8 stage 2: global binder object identities. An object is an
   (owner proc, local pointer, cookie) triple; every process refers
   to it through its own handle numbering (proc_t.bnd_hobj). Parcels
   are rewritten in place as they cross between namespaces. */
#define BND_MAXOBJ 64
typedef struct { bool used; int owner; u64 ptr; u64 cookie; } bndobj_t;
static bndobj_t bnd_objs[BND_MAXOBJ];
static int bnd_obj_get(int owner, u64 ptr, u64 cookie){
 for(int i = 0; i < BND_MAXOBJ; i++) if(bnd_objs[i].used && bnd_objs[i].owner == owner && bnd_objs[i].ptr == ptr && bnd_objs[i].cookie == cookie) return i;
 for(int i = 0; i < BND_MAXOBJ; i++) if(!bnd_objs[i].used){ bnd_objs[i].used = true; bnd_objs[i].owner = owner; bnd_objs[i].ptr = ptr; bnd_objs[i].cookie = cookie; return i; }
 return -1;
}
static int bnd_handle_get(proc_t* pr, int obj){
 for(int i = 0; i < pr->bnd_nh; i++) if(pr->bnd_hobj[i] == obj) return i + 1;
 if(pr->bnd_nh >= 24) return -1;
 pr->bnd_hobj[pr->bnd_nh] = obj; pr->bnd_nh++;
 return pr->bnd_nh;
}
static int bnd_handle_obj(proc_t* pr, u32 h){
 if(h == 0 || (int)h > pr->bnd_nh) return -1;
 return pr->bnd_hobj[h - 1];
}
#define BND_T_BINDER  0x73622a85u
#define BND_T_WBINDER 0x73622a87u
#define BND_T_HANDLE  0x73682a85u
#define BND_T_WHANDLE 0x73682a87u
/* Rewrite a parcel copy's flat_binder_objects from the sender's
   namespace into the receiver's. flat_binder_object (24 bytes):
   {u32 type, u32 flags, u64 binder|handle, u64 cookie}. Returns
   false on anything untranslatable (FD/PTR objects, bad handles,
   table exhaustion). */
static bool bnd_translate(proc_t* from, proc_t* to, u8* data, u32 dlen, const u8* offs, u32 olen){
 for(u32 k = 0; k + 8 <= olen; k += 8){
  u64 off = *(const u64*)(offs + k);
  if(off + 24 > dlen) return false;
  u8* o = data + off;
  u32 type = *(u32*)(o + 0);
  if(type == BND_T_BINDER || type == BND_T_WBINDER){
   int obj = bnd_obj_get(from->tid, *(u64*)(o + 8), *(u64*)(o + 16));
   if(obj < 0) return false;
   int h = bnd_handle_get(to, obj);
   if(h < 0) return false;
   *(u32*)(o + 0) = (type == BND_T_BINDER) ? BND_T_HANDLE : BND_T_WHANDLE;
   *(u64*)(o + 8) = (u64)(u32)h;
   *(u64*)(o + 16) = 0;
  } else if(type == BND_T_HANDLE || type == BND_T_WHANDLE){
   int obj = bnd_handle_obj(from, *(u32*)(o + 8));
   if(obj < 0) return false;
   int nh = bnd_handle_get(to, obj);
   if(nh < 0) return false;
   *(u64*)(o + 8) = (u64)(u32)nh;
   *(u64*)(o + 16) = 0;
  } else return false;
 }
 return true;
}

static proc_t* bnd_proc(int tid){
 if(tid < 0) return 0;
 for(int i = 0; i < MAXPROCS; i++) if(procs[i].used && procs[i].tid == tid) return &procs[i];
 return 0;
}
static void bnd_rec_free(bndrec_t* r){
 if(r->data) kfree(r->data);
 if(r->reply) kfree(r->reply);
 if(r->offs) kfree(r->offs);
 if(r->roffs) kfree(r->roffs);
 r->data = 0; r->reply = 0; r->offs = 0; r->roffs = 0; r->used = false; r->fail = 0; r->slot = -1; r->slot_owner = -1;
}
/* Emit pending BR_ commands for pr into its read buffer. Returns the
   number of bytes written; *blocked is set when an event exists but
   the receive-buffer slot is busy. */
static u64 bnd_emit(proc_t* pr, u8* out, u64 cap, bool* blocked){
 u64 n = 0; *blocked = false;
 for(int i = 0; i < BND_MAXREC; i++){
  bndrec_t* r = &bnd_recs[i];
  if(!r->used) continue;
  if(r->from == pr->tid && r->to == pr->tid && r->fail){          /* self-addressed failure notice */
   if(cap - n < 4) break;
   *(u32*)(out + n) = (r->fail == 2) ? 0x7205 : 0x7211;           /* BR_DEAD_REPLY / BR_FAILED_REPLY */
   n += 4; bnd_rec_free(r); continue;
  }
  if(r->from == pr->tid){
   if(r->fail){
    if(cap - n < 4) break;
    *(u32*)(out + n) = (r->fail == 2) ? 0x7205 : 0x7211;
    n += 4; bnd_rec_free(r); continue;
   }
   if(!r->tc_sent && !(r->flags & 1)){
    if(cap - n < 4) break;
    *(u32*)(out + n) = 0x7206; n += 4; r->tc_sent = true;         /* BR_TRANSACTION_COMPLETE */
    continue;
   }
   if(r->state == BND_ST_REPLIED){
    int s = bnd_slot_alloc(pr); if(s < 0){ *blocked = true; break; }
    if(cap - n < 68){ pr->bnd_slotmask &= (u8)~(1 << s); break; }
    u64 base = pr->bnd_va + (u64)s * bnd_stride(pr);
    if(r->rlen) for(u32 k = 0; k < r->rlen; k++) ((u8*)(uptr)base)[k] = r->reply[k];
    if(r->rolen) for(u32 k = 0; k < r->rolen; k++) ((u8*)(uptr)(base + ((r->rlen + 7) & ~7ULL)))[k] = r->roffs[k];
    r->slot = s; r->slot_owner = pr->tid;
    *(u32*)(out + n) = 0x80407203;                                /* BR_REPLY */
    u64* t = (u64*)(out + n + 4);
    t[0] = 0; t[1] = 0;                                           /* target, cookie */
    *(u32*)(out + n + 4 + 16) = 0; *(u32*)(out + n + 4 + 20) = 0;  /* code, flags */
    *(u32*)(out + n + 4 + 24) = (u32)r->to;                       /* sender pid */
    *(u32*)(out + n + 4 + 28) = 1000;
    t[4] = r->rlen; t[5] = r->rolen;
    t[6] = base; t[7] = base + ((r->rlen + 7) & ~7ULL);
    n += 68; { int sv = r->slot; bnd_rec_free(r); bnd_recs[i].slot = sv; bnd_recs[i].slot_owner = pr->tid; } continue;   /* slot outlives the rec: released only by the guest's BC_FREE_BUFFER */
   }
   continue;
  }
  if(r->to == pr->tid && r->state == BND_ST_QUEUED){
   int s = bnd_slot_alloc(pr); if(s < 0){ *blocked = true; break; }
   if(cap - n < 68){ pr->bnd_slotmask &= (u8)~(1 << s); break; }
   if(!pr->bnd_va){ pr->bnd_slotmask &= (u8)~(1 << s); continue; }   /* no receive buffer mapped yet */
   u64 base = pr->bnd_va + (u64)s * bnd_stride(pr);
   if(r->dlen) for(u32 k = 0; k < r->dlen; k++) ((u8*)(uptr)base)[k] = r->data[k];
   if(r->olen) for(u32 k = 0; k < r->olen; k++) ((u8*)(uptr)(base + ((r->dlen + 7) & ~7ULL)))[k] = r->offs[k];
   r->slot = s; r->slot_owner = pr->tid; if(pr->bnd_cur < 0) pr->bnd_cur = i; r->state = BND_ST_DELIVERED;
   *(u32*)(out + n) = 0x80407202;                                  /* BR_TRANSACTION */
   u64* t = (u64*)(out + n + 4);
   t[0] = r->tgt; t[1] = r->cookie;                                /* A-8 stage 2: local-object target for handle-routed txns (0/0 for the manager) */
   *(u32*)(out + n + 4 + 16) = r->code; *(u32*)(out + n + 4 + 20) = r->flags;
   *(u32*)(out + n + 4 + 24) = (u32)r->from;
   *(u32*)(out + n + 4 + 28) = 1000;
   t[4] = r->dlen; t[5] = r->olen;
   t[6] = base; t[7] = base + ((r->dlen + 7) & ~7ULL);
   n += 68; continue;
  }
 }
 return n;
}
static bool bnd_has_event(proc_t* pr){
 /* direct scan: bnd_emit with cap 0 cannot signal the 68-byte record
    cases (it breaks on the size check before setting *blocked), so a
    queued transaction was invisible to epoll - probe the table */
 for(int i = 0; i < BND_MAXREC; i++){
  bndrec_t* r = &bnd_recs[i];
  if(!r->used) continue;
  if(r->to == pr->tid && r->state == BND_ST_QUEUED) return true;
  if(r->from == pr->tid && (r->fail || !r->tc_sent || r->state == BND_ST_REPLIED)) return true;
 }
 return false;
}
/* Process pr's BC_ write stream. Returns 0 or a negative errno. */
static long bnd_write_cmds(proc_t* pr, const u8* w, u64 n){
 u64 off = 0;
 while(off + 4 <= n){
  u32 cmd = *(const u32*)(w + off);
  if(cmd == 0x40406300 || cmd == 0x40406301){                     /* BC_TRANSACTION / BC_REPLY */
   if(off + 68 > n) return -22;
   const u8* t = w + off + 4;
   u32 code = *(const u32*)(t + 16), flags = *(const u32*)(t + 20);
   u64 dsz = *(const u64*)(t + 32), osz = *(const u64*)(t + 40);
   u64 buf = *(const u64*)(t + 48);
   u64 obuf = *(const u64*)(t + 56);
   if(cmd == 0x40406301){                                         /* BC_REPLY: completes the txn delivered to me */
    int ri = pr->bnd_cur;
    if(ri >= 0 && ri < BND_MAXREC && bnd_recs[ri].used && bnd_recs[ri].state == BND_ST_DELIVERED){
     bndrec_t* r = &bnd_recs[ri];
     proc_t* back = bnd_proc(r->from);
     if(dsz > BND_MAXDATA || osz > BND_MAXDATA || !back){ bnd_rec_free(r); }
     else {
      r->reply = (u8*)kmalloc(dsz ? dsz : 1);
      u8* roffs = 0;
      if(osz){ roffs = (u8*)kmalloc(osz); if(roffs){ for(u64 k = 0; k < osz; k++) roffs[k] = ((const u8*)(uptr)obuf)[k]; } }
      bool ok = r->reply && (!osz || roffs);
      if(ok && dsz) for(u64 k = 0; k < dsz; k++) r->reply[k] = ((const u8*)(uptr)buf)[k];
      if(ok && osz && !bnd_translate(pr, back, r->reply, (u32)dsz, roffs, (u32)osz)) ok = false;
      if(ok){ r->rlen = (u32)dsz; r->roffs = roffs; r->rolen = (u32)osz; r->state = BND_ST_REPLIED; }
      else { if(r->reply) kfree(r->reply); if(roffs) kfree(roffs); bnd_rec_free(r); }
     }
    }
    pr->bnd_cur = -1;
    for(int j = 0; j < BND_MAXREC; j++){ bndrec_t* q = &bnd_recs[j]; if(q->used && q->to == pr->tid && q->state == BND_ST_DELIVERED){ pr->bnd_cur = j; break; } }
   } else {                                                       /* BC_TRANSACTION */
    u32 handle = *(const u32*)(t + 0);
    bndrec_t* r = 0;
    for(int i = 0; i < BND_MAXREC; i++) if(!bnd_recs[i].used){ r = &bnd_recs[i]; break; }
    if(!r) return -11;
    r->used = true; r->from = pr->tid; r->code = code; r->flags = flags;
    r->dlen = 0; r->data = 0; r->rlen = 0; r->reply = 0; r->state = BND_ST_QUEUED; r->tc_sent = false; r->fail = 0;
    r->tgt = 0; r->cookie = 0; r->olen = 0; r->offs = 0; r->rolen = 0; r->roffs = 0; r->slot = -1; r->slot_owner = -1;
    proc_t* dst = 0;
    if(handle == 0) dst = bnd_proc(bnd_mgr_tid);
    else { int obj = bnd_handle_obj(pr, handle); if(obj >= 0){ dst = bnd_proc(bnd_objs[obj].owner); r->tgt = bnd_objs[obj].ptr; r->cookie = bnd_objs[obj].cookie; } }
    if(!dst || dst == pr || dsz > BND_MAXDATA || osz > BND_MAXDATA){
     r->to = pr->tid; r->fail = 1;                                /* FAILED_REPLY back to sender */
     if(handle == 0 && !dst) bnd_mgr_tid = -1;
    } else {
     r->to = dst->tid;
     bool ok = true;
     if(dsz){ r->data = (u8*)kmalloc(dsz); if(r->data){ for(u64 k = 0; k < dsz; k++) r->data[k] = ((const u8*)(uptr)buf)[k]; r->dlen = (u32)dsz; } else ok = false; }
     if(ok && osz){
      r->offs = (u8*)kmalloc(osz);
      if(r->offs){ for(u64 k = 0; k < osz; k++) r->offs[k] = ((const u8*)(uptr)obuf)[k]; r->olen = (u32)osz; }
      else ok = false;
     }
     if(ok && osz && !bnd_translate(pr, dst, r->data, (u32)dsz, r->offs, (u32)osz)) ok = false;
     if(!ok){ if(r->data){ kfree(r->data); r->data = 0; r->dlen = 0; } if(r->offs){ kfree(r->offs); r->offs = 0; r->olen = 0; } r->to = pr->tid; r->fail = 1; }

    }
   }
   off += 68; continue;
  }
  if(cmd == 0x40086303){                                          /* BC_FREE_BUFFER */
   if(off + 12 > n) return -22;
   u64 ptr = *(const u64*)(w + off + 4);
   if(pr->bnd_va && pr->bnd_len && ptr >= pr->bnd_va && ptr < pr->bnd_va + pr->bnd_len){
    int s = (int)((ptr - pr->bnd_va) / bnd_stride(pr));
    pr->bnd_slotmask &= (u8)~(1 << s);
    for(int j = 0; j < BND_MAXREC; j++){ bndrec_t* q = &bnd_recs[j]; if(q->used && q->slot_owner == pr->tid && q->slot == s){ q->slot = -1; if(q->state == BND_ST_DELIVERED && (q->flags & 1)) bnd_rec_free(q); } }
    if(pr->bnd_cur >= 0){ bndrec_t* q = &bnd_recs[pr->bnd_cur]; if(!q->used || q->state != BND_ST_DELIVERED || q->to != pr->tid) pr->bnd_cur = -1; }
    if(pr->bnd_cur < 0) for(int j = 0; j < BND_MAXREC; j++){ bndrec_t* q = &bnd_recs[j]; if(q->used && q->to == pr->tid && q->state == BND_ST_DELIVERED){ pr->bnd_cur = j; break; } }
   }
   off += 12; continue;
  }
  if(cmd == 0x40046304 || cmd == 0x40046305 || cmd == 0x40046306 || cmd == 0x40046307){ off += 8; continue; }   /* INCREFS/ACQUIRE/RELEASE/DECREFS: accepted, no ref graph in stage 1 */
  if(cmd == 0x40106308 || cmd == 0x40106309){ off += 20; continue; }                                          /* INCREFS_DONE / ACQUIRE_DONE */
  if(cmd == 0x40086310){ off += 12; continue; }                                                                /* DEAD_BINDER_DONE */
  if(cmd == 0x400C630E || cmd == 0x400C630F){ off += 16; continue; }                                           /* death notification req/clear (handle u32 + cookie u64): accepted, not delivered in stage 1 */
  if(cmd == 0x630C){ pr->bnd_looper = true; off += 4; continue; }
  if(cmd == 0x630B){ off += 4; continue; }   /* REGISTER_LOOPER */
  if(cmd == 0x630D){ off += 4; continue; }                                                    /* EXIT_LOOPER */
  return -22;
 }
 return 0;
}
static long lx_binder_ioctl(proc_t* pr, u32 req, u64 arg){
 if(req == 0xC0046209){                                          /* BINDER_VERSION */
  if(!lx_range_ok(pr, arg, 4)) return -14;
  *(u32*)(uptr)arg = 8;
  return 0;
 }
 if(req == 0x40046205) return 0;                                 /* SET_MAX_THREADS */
 if(req == 0x40046210) return 0;                                 /* ENABLE_ONEWAY_SPAM_DETECTION (libbinder probes it at ProcessState init; failure is only logged there, accepting is the faithful reply) */
 if(req == 0x40046208) return 0;                                 /* THREAD_EXIT */
 if(req == 0x6207 || req == 0x40046207){                        /* SET_CONTEXT_MGR: plain _IO form, and the _IOW(flags) form this libbinder build uses as its only becomeContextManager call */
  proc_t* cur = bnd_proc(bnd_mgr_tid);
  if(cur && cur != pr) return -16;
  bnd_mgr_tid = pr->tid;
  return 0;
 }
 if(req != 0xC0306201) return -22;
 if(!lx_range_ok(pr, arg, 48)) return -14;
 u64* bwr = (u64*)(uptr)arg;
 u64 wsz = bwr[0], rsz = bwr[3];
 const u8* wbuf = (const u8*)(uptr)bwr[2];
 u8* rbuf = (u8*)(uptr)bwr[5];
 if(wsz && !lx_range_ok(pr, bwr[2], wsz)) return -14;
 if(rsz && !lx_range_ok(pr, bwr[5], rsz)) return -14;
 long rc = 0;
 if(wsz){ rc = bnd_write_cmds(pr, wbuf, wsz); if(rc) return rc; bwr[1] = wsz; }
 if(rsz){
  bool blocked;
  u64 got = bnd_emit(pr, rbuf, rsz, &blocked);
  if(!got){
   /* Block while: I am a looper, or I have an outstanding sync
      transaction awaiting events. Mirrors the real driver's read. */
   bool mine = pr->bnd_looper;
   if(!mine) for(int i = 0; i < BND_MAXREC; i++) if(bnd_recs[i].used && bnd_recs[i].from == pr->tid) mine = true;
   while(mine && !got && !wsz){   /* never block a call that carried writes (e.g. sendReply): the caller's queued BC_FREE_BUFFER can only be flushed after this call returns - blocking here deadlocks epoll-driven managers */
    /* a dead peer turns my outstanding transactions into DEAD_REPLY */
    for(int i = 0; i < BND_MAXREC; i++){
     bndrec_t* r = &bnd_recs[i];
     if(r->used && r->from == pr->tid && r->to != pr->tid && !r->fail && !bnd_proc(r->to)) r->fail = 2;
    }
    got = bnd_emit(pr, rbuf, rsz, &blocked);
    if(got) break;
    net_poll(); thread_sleep_ticks(1);
    mine = pr->bnd_looper;
    if(!mine) for(int i = 0; i < BND_MAXREC; i++) if(bnd_recs[i].used && bnd_recs[i].from == pr->tid) mine = true;
   }
  }
  bwr[4] = got;
 }
 return 0;
}
/* o123: pseudo-terminals. A slot pairs one master with any number of
 * slave fds over two 4 KiB rings. v1 limits (documented in the step
 * report): no line discipline - bytes pass verbatim both ways (no
 * echo, no canonical buffering, no ISIG translation, no ONLCR); the
 * termios blob and winsize are stored per slot and read back, which
 * is what mode-setting programs (sshd, script, editors) verify. */
#define LX_PTY_MAX 8
#define PTY_CAP 4096
typedef struct { u8 buf[PTY_CAP]; u32 r, w, cnt; } pty_ring_t;
typedef struct { bool used, unlocked; int mrefs, srefs;
 pty_ring_t m2s, s2m;                       /* master->slave, slave->master */
 u8 termios[36]; bool termios_set; u16 ws_row, ws_col; } lxpty_t;
static lxpty_t lx_ptys[LX_PTY_MAX];
/* o123c: musl/glibc ttyname() verifies its readlink result by stat()ing
 * the node path and comparing st_dev/st_ino with fstat() on the fd.
 * st_dev is 0 on both sides here (lx_fill_statbuf never writes it), so
 * agreement only needs canonical inodes: slave slot -> LX_PTY_INO_BASE+slot,
 * /dev/ptmx -> LX_PTY_INO_BASE+0x1000. /dev/ptmx exists unconditionally;
 * /dev/pts/<n> only while the slot is in use. */
#define LX_PTY_INO_BASE 0x50540000ULL
static bool lx_pty_stat_for_path(const char* apath, u64* ino_out){
 if(str_eq(apath, "/dev/ptmx")){ *ino_out = LX_PTY_INO_BASE + 0x1000; return true; }
 if(apath[0] == '/' && apath[1] == 'd' && apath[2] == 'e' && apath[3] == 'v' && apath[4] == '/' && apath[5] == 'p' && apath[6] == 't' && apath[7] == 's' && apath[8] == '/' && apath[9] >= '0' && apath[9] <= '9'){
  int idx = 0, i = 9; while(apath[i] >= '0' && apath[i] <= '9'){ idx = idx * 10 + (apath[i] - '0'); i++; }
  if(apath[i] == 0 && idx < LX_PTY_MAX && lx_ptys[idx].used){ *ino_out = LX_PTY_INO_BASE + (u64)idx; return true; }
 }
 return false;
}
static long pty_ring_read(pty_ring_t* g, u8* dst, u64 len, bool peer_gone_eio){
 if(g->cnt == 0) return peer_gone_eio ? -5 : -3;   /* -3 would-block; EOF handled by caller via refs */
 u64 n = len < g->cnt ? len : g->cnt;
 for(u64 i = 0; i < n; i++){ dst[i] = g->buf[g->r]; g->r = (g->r + 1) & (PTY_CAP - 1); }
 g->cnt -= (u32)n;
 return (long)n;
}
static long pty_ring_write(pty_ring_t* g, const u8* src, u64 len){
 if(g->cnt >= PTY_CAP) return -3;
 u64 avail = PTY_CAP - g->cnt; u64 n = len < avail ? len : avail;
 for(u64 i = 0; i < n; i++){ g->buf[g->w] = src[i]; g->w = (g->w + 1) & (PTY_CAP - 1); }
 g->cnt += (u32)n;
 return (long)n;
}
static long lx_pty_read(proc_t* pr, ep_t* e, u8* dst, u64 len){
 lxpty_t* P = &lx_ptys[e->vfd];
 bool master = (e->kind == EP_PTYM);
 pty_ring_t* g = master ? &P->s2m : &P->m2s;
 for(;;){
  if(g->cnt > 0) return pty_ring_read(g, dst, len, false);
  int peer = master ? P->srefs : P->mrefs;
  if(peer == 0) return master ? -5 : 0;            /* master read after last slave close: EIO; slave read after master close: EOF */
  if(e->nb) return -11;
  if(lx_eintr_pending(pr)) return -4;
  net_poll(); thread_sleep_ticks(1);
 }
}
static long lx_pty_write(proc_t* pr, ep_t* e, const u8* src, u64 len){
 lxpty_t* P = &lx_ptys[e->vfd];
 bool master = (e->kind == EP_PTYM);
 pty_ring_t* g = master ? &P->m2s : &P->s2m;
 u64 done = 0;
 for(;;){
  int peer = master ? P->srefs : P->mrefs;
  if(peer == 0) return done ? (long)done : -5;    /* EIO: no peer */
  if(g->cnt < PTY_CAP){
   long n = pty_ring_write(g, src + done, len - done);
   if(n > 0){ done += (u64)n; if(done >= len) return (long)done; continue; }
  }
  if(done) return (long)done;
  if(e->nb) return -11;
  if(lx_eintr_pending(pr)) return -4;
  net_poll(); thread_sleep_ticks(1);
 }
}
static void lx_pty_release(ep_t* e){
 if(e->vfd < 0 || e->vfd >= LX_PTY_MAX) return;
 lxpty_t* P = &lx_ptys[e->vfd];
 if(e->kind == EP_PTYM){ if(P->mrefs > 0) P->mrefs--; } else { if(P->srefs > 0) P->srefs--; }
 if(P->mrefs == 0 && P->srefs == 0){ P->used = false; P->unlocked = false; P->m2s.cnt = 0; P->s2m.cnt = 0; P->termios_set = false; P->ws_row = 0; P->ws_col = 0; }
}
static bool lx_fd_readable(proc_t* pr, int fd){
 if(fd < 0 || fd > 1023 || !pr->ep[fd].kind) return false;
 ep_t* e = &pr->ep[fd];
 switch(e->kind){
  case EP_SOCK_TCP: return net_tcp_conn_readable(e->vfd) || net_tcp_slot_acceptable(e->vfd);
  case EP_SOCK_UDP: return net_udp_sock_readable(e->vfd);
  case EP_EVENTFD: return e->vfd >= 0 && e->vfd < 4 && lx_efds[e->vfd].counter > 0;
  case EP_MEMFD: return e->vfd >= 0 && e->vfd < LX_MFD_MAX && lx_mfds[e->vfd].pos < lx_mfds[e->vfd].size;
  case EP_SIGNALFD: { lxthr_t* lt = lx_cur_thr(); return e->vfd >= 0 && e->vfd < 4 && (lx_cur_pend(pr, lt) & lx_sfds[e->vfd].mask & (lt ? lt->sigmask : 0)) != 0; }
  case EP_INOTIFY: return e->vfd >= 0 && e->vfd < 3 && (lx_inos[e->vfd].qh != lx_inos[e->vfd].qt || lx_inos[e->vfd].ovf);
  case EP_TIMERFD: return e->vfd >= 0 && e->vfd < 4 && lx_tfds[e->vfd].expiry && sched_ticks_count() >= lx_tfds[e->vfd].expiry;
  case EP_PIPE_R: return pipes[e->pipe].cnt > 0 || pipes[e->pipe].writers == 0;
  case EP_PTYM: return e->vfd >= 0 && e->vfd < LX_PTY_MAX && (lx_ptys[e->vfd].s2m.cnt > 0 || lx_ptys[e->vfd].srefs == 0);
  case EP_PTYS: return e->vfd >= 0 && e->vfd < LX_PTY_MAX && (lx_ptys[e->vfd].m2s.cnt > 0 || lx_ptys[e->vfd].mrefs == 0);   /* o84: a pipe read end is readable at EOF too (all writers closed) - select/poll must wake the reader so it can read 0 and proceed; without this apt spins on pselect forever after its dpkg child exits */
  case EP_UNIX: { if(e->vfd < 0 || e->vfd >= UPAIR_MAX) return false;
   upair_t* up = &upairs[e->vfd]; int ue = e->pipe & 1;
   /* o113: EOF is readable too - when the peer end is gone (or shut),
      upair_read returns 0, so poll/select/epoll must report the fd
      readable or poll-driven peers (wlcomp) never learn of the
      disconnect and spin forever. Same class as the o84 pipe fix. */
   return up->cnt[ue] > 0 || up->ends < 2 || up->shut_wr[1 - ue] || up->shut_rd[ue]; }
  case EP_UX: { ux_t* u = (e->vfd >= 0 && e->vfd < UX_MAX) ? &uxs[e->vfd] : 0; if(!u || u->dead) return false; if(u->listening) return u->pcnt > 0; if(u->type == 2) return u->dcnt > 0; return false; }
  case EP_NL: return e->vfd >= 0 && e->vfd < NL_MAX && nls[e->vfd].len > nls[e->vfd].off;   /* o94 */
  case EP_KBD: case EP_TTY: return input_dev_keyboard_press_pending() > 0;   /* o90: was unconditional true - a TTY with no keys pending is NOT readable; the lie made bash's read -t skip its timeout and block forever in read */
  case EP_SYNTH: case EP_NULL: case EP_VFS: return true;   /* EP_VFS: regular files never block (P1 select) */
  case EP_BINDER: return bnd_has_event(pr);   /* A-8 stage 2: servicemanager's Looper epolls the binder fd; readable when a txn/reply/failure is pending for this proc (bnd_emit with cap 0 is side-effect free) */
  default: return false;
 }
}
static bool lx_fd_writable(proc_t* pr, int fd){
 if(fd < 0 || fd > 1023 || !pr->ep[fd].kind) return false;
 ep_t* e = &pr->ep[fd];
 switch(e->kind){
  case EP_SOCK_TCP: return net_tcp_conn_established(e->vfd);
  case EP_SOCK_UDP: case EP_EVENTFD: case EP_TTY: case EP_UNIX: case EP_NL: case EP_NULL: case EP_MEMFD: case EP_VFS: return true;
  case EP_PIPE_W: return pipes[e->pipe].cnt < PIPE_CAP;   /* o228: was unconditionally true - select/poll reported a full pipe writable */
  case EP_PTYM: return e->vfd >= 0 && e->vfd < LX_PTY_MAX && lx_ptys[e->vfd].srefs > 0 && lx_ptys[e->vfd].m2s.cnt < PTY_CAP;
  case EP_PTYS: return e->vfd >= 0 && e->vfd < LX_PTY_MAX && lx_ptys[e->vfd].mrefs > 0 && lx_ptys[e->vfd].s2m.cnt < PTY_CAP;
  case EP_UX: { ux_t* u = (e->vfd >= 0 && e->vfd < UX_MAX) ? &uxs[e->vfd] : 0; return u && !u->dead && !u->listening; }
  default: return false;
 }
}

static void pipe_release(pipe_t* p, bool is_write){
 if(is_write){ if(p->writers>0)p->writers--; } else { if(p->readers>0)p->readers--; }
 if(p->readers==0&&p->writers==0){ p->used=false; if(p->buf){ kfree(p->buf); p->buf=0; } }
}
static long pipe_read(pipe_t* p, u8* dst, u64 len){
 if(p->cnt==0) return p->writers? -3 : 0;      /* -3 = would block, 0 = EOF */
 u64 n=len<p->cnt?len:p->cnt;
 for(u64 i=0;i<n;i++){ dst[i]=p->buf[p->r]; p->r=(p->r+1)&(PIPE_CAP-1); }
 p->cnt-=(u32)n;
 return (long)n;
}
static long pipe_write(pipe_t* p, const u8* src, u64 len){
 if(p->readers==0)return -1;                   /* EPIPE */
 if(p->cnt>=PIPE_CAP)return -3;
 u64 avail=PIPE_CAP-p->cnt; u64 n=len<avail?len:avail;
 for(u64 i=0;i<n;i++){ p->buf[p->w]=src[i]; p->w=(p->w+1)&(PIPE_CAP-1); }
 p->cnt+=(u32)n;
 return (long)n;
}
static void lx_locks_close_file(proc_t* pr, const char* path, int vfd);   /* o104: defined with the fcntl lock block below */
static void lx_leases_close_file(proc_t* pr, const char* path, int vfd);   /* o104: same */
static void ep_release(proc_t* pr, int fd){
 ep_t* e=&pr->ep[fd];
 if(e->kind==EP_VFS){ const char* pth = vfs_fd_path(e->vfd); if(pth){ lx_locks_close_file(pr, pth, e->vfd); lx_leases_close_file(pr, pth, e->vfd); } if(e->owned)vfs_close(e->vfd); }
 else if(e->kind==EP_PIPE_R){ pipe_release(&pipes[e->pipe],false); if(e->ownt==3) pipe_release(&pipes[e->pipe],true); }   /* o120: ownt==3 marks a FIFO opened O_RDWR (counts as both ends) */
 else if(e->kind==EP_PIPE_W)pipe_release(&pipes[e->pipe],true);
 else if(e->kind==EP_SOCK_TCP)net_tcp_slot_free(e->vfd);
 else if(e->kind==EP_SOCK_UDP)net_udp_sock_free(e->vfd);
 else if(e->kind==EP_EPOLL && e->vfd >= 0 && e->vfd < 3){ if(lx_epolls[e->vfd].refs > 0) lx_epolls[e->vfd].refs--; if(lx_epolls[e->vfd].refs == 0) lx_epolls[e->vfd].inuse = false; }
 else if(e->kind==EP_EVENTFD && e->vfd >= 0 && e->vfd < 4){ if(lx_efds[e->vfd].refs > 0) lx_efds[e->vfd].refs--; if(lx_efds[e->vfd].refs == 0) lx_efds[e->vfd].inuse = false; }
 else if(e->kind==EP_MEMFD && e->vfd >= 0 && e->vfd < LX_MFD_MAX){ lxmfd_t* m = &lx_mfds[e->vfd]; if(m->refs > 0) m->refs--; if(m->refs == 0){ mfd_free_storage(m); m->buf = 0; m->size = 0; m->pos = 0; m->inuse = false; } }
 else if(e->kind==EP_SIGNALFD && e->vfd >= 0 && e->vfd < 4){ if(lx_sfds[e->vfd].refs > 0) lx_sfds[e->vfd].refs--; if(lx_sfds[e->vfd].refs == 0) lx_sfds[e->vfd].inuse = false; }
 else if(e->kind==EP_INOTIFY && e->vfd >= 0 && e->vfd < 3){ if(lx_inos[e->vfd].refs > 0) lx_inos[e->vfd].refs--; if(lx_inos[e->vfd].refs == 0) lx_inos[e->vfd].inuse = false; }
 else if(e->kind==EP_TIMERFD && e->vfd >= 0 && e->vfd < 4){ if(lx_tfds[e->vfd].refs > 0) lx_tfds[e->vfd].refs--; if(lx_tfds[e->vfd].refs == 0) lx_tfds[e->vfd].inuse = false; }
 else if(e->kind==EP_UX && e->vfd >= 0 && e->vfd < UX_MAX){ u64 lf = spin_lock(&ux_lock); ux_t* u = &uxs[e->vfd]; if(u->refs > 0) u->refs--; if(u->refs <= 0){ u->dead = true; if(u->listening){ for(int k = 0; k < u->pcnt; k++){ int pi = u->pend[(u->ph + k) % UX_PEND]; upair_t* up = &upairs[pi]; if(up->ends > 0) up->ends--; up->refs[1] = 0; } u->pcnt = 0; u->listening = false; } u->dcnt = 0; u->dh = 0; u->dt = 0; ux_maybe_free_locked(e->vfd); } spin_unlock(&ux_lock, lf); }
 else if(e->kind==EP_NL && e->vfd >= 0 && e->vfd < NL_MAX){ u64 lf = spin_lock(&nl_lock); nl_t* n = &nls[e->vfd]; if(n->refs > 0) n->refs--; if(n->refs == 0){ n->used = false; n->len = 0; n->off = 0; } spin_unlock(&nl_lock, lf); }
 else if(e->kind==EP_PTYM || e->kind==EP_PTYS) lx_pty_release(e);
 else if(e->kind==EP_UNIX && e->vfd >= 0 && e->vfd < UPAIR_MAX){ u64 lf = spin_lock(&ux_lock); upair_t* up = &upairs[e->vfd]; int en = e->pipe & 1; if(up->refs[en] > 0) up->refs[en]--; if(up->refs[en] == 0){ if(up->ends > 0) up->ends--; } if(up->ends == 0) up->used = false; spin_unlock(&ux_lock, lf); }
 e->kind=EP_EMPTY; e->vfd=-1; e->owned=0; e->nb=0; e->cx=0;
}
static void proc_close_all(proc_t* pr){
 lx_shm_flush_all(pr); lx_shm_clear(pr);   /* o90: flush shared mappings BEFORE ep_release closes their vfds - the first version hooked proc_free_frames, which runs after close_all on the exit path, so every write hit a dead fd and the file stayed zeros */
 tty_proc_gone(pr);
 for(int i=0;i<1024;i++)if(pr->ep[i].kind)ep_release(pr,i);
 wm_gui_close_owner(pr->tid);
}
static void ep_clear(ep_t* e){ e->kind = 0; e->vfd = 0; e->pipe = 0; e->owned = 0; e->nb = 0; e->cx = 0; e->opath = 0; }
static int ep_alloc(proc_t* pr){
 for(int i=0;i<1024;i++)if(!pr->ep[i].kind){ ep_clear(&pr->ep[i]); return i; }   /* A-9: scan from 0 (see git-era note: debuggerd pseudothread closes 0..1023 then requires open("/dev/null") == 0). P1: the slot is fully cleared - a recycled slot previously kept the last fd's pipe field, which P1's getdents64 reads as the directory cursor (second opendir in a process started mid-listing). */
 return -1;
}
static int ep_alloc_from(proc_t* pr, int minfd){
 if(minfd < 0) minfd = 0;
 for(int i=minfd;i<1024;i++)if(!pr->ep[i].kind){ ep_clear(&pr->ep[i]); return i; }
 return -1;
}
/* O51: real fd duplication for the lx personality (dup/dup2/dup3 and
   fcntl F_DUPFD[_CLOEXEC]). Rust std / mio try_clone paths call fcntl
   F_DUPFD_CLOEXEC on epoll and eventfd objects and believe the return
   value is the new fd; a fake 0 there turns later epoll_ctl calls
   into EBADF and kills tokio runtime construction. Resource kinds
   with global tables are ref-counted; VFS goes through vfs_dup_fd. */
static int lx_dup_to(proc_t* pr, int ofd, int nfd){
 ep_t* oe = &pr->ep[ofd];
 ep_t save = *oe;
 if(save.kind == EP_SOCK_TCP || save.kind == EP_SOCK_UDP) return -22;  /* o98: slots are refcounted, but dup is still refused in v1 (single-owner close semantics) */
 if(pr->ep[nfd].kind) ep_release(pr, nfd);
 pr->ep[nfd] = save;
 pr->ep[nfd].cx = 0;   /* A-7: dup clears FD_CLOEXEC (dup3/F_DUPFD_CLOEXEC re-set it) */
 ep_t* ne = &pr->ep[nfd];
 if(ne->kind == EP_VFS){
  int nv = vfs_dup_fd(ne->vfd);
  if(nv >= 0){ ne->vfd = nv; ne->owned = 1; } else ne->owned = 0;
 }
 else if(ne->kind == EP_PIPE_R) pipes[ne->pipe].readers++;
 else if(ne->kind == EP_PIPE_W) pipes[ne->pipe].writers++;
 else if(ne->kind == EP_EPOLL && ne->vfd >= 0 && ne->vfd < 3) lx_epolls[ne->vfd].refs++;
 else if(ne->kind == EP_EVENTFD && ne->vfd >= 0 && ne->vfd < 4) lx_efds[ne->vfd].refs++;
 else if(ne->kind == EP_MEMFD && ne->vfd >= 0 && ne->vfd < LX_MFD_MAX) lx_mfds[ne->vfd].refs++;
 else if(ne->kind == EP_SIGNALFD && ne->vfd >= 0 && ne->vfd < 4) lx_sfds[ne->vfd].refs++;
 else if(ne->kind == EP_INOTIFY && ne->vfd >= 0 && ne->vfd < 3) lx_inos[ne->vfd].refs++;
 else if(ne->kind == EP_TIMERFD && ne->vfd >= 0 && ne->vfd < 4) lx_tfds[ne->vfd].refs++;
 else if(ne->kind == EP_UNIX && ne->vfd >= 0 && ne->vfd < UPAIR_MAX){ u64 lf = spin_lock(&ux_lock); upairs[ne->vfd].refs[ne->pipe & 1]++; spin_unlock(&ux_lock, lf); }
 else if(ne->kind == EP_UX && ne->vfd >= 0 && ne->vfd < UX_MAX){ u64 lf = spin_lock(&ux_lock); uxs[ne->vfd].refs++; spin_unlock(&ux_lock, lf); }
 else if(ne->kind == EP_NL && ne->vfd >= 0 && ne->vfd < NL_MAX){ u64 lf = spin_lock(&nl_lock); nls[ne->vfd].refs++; spin_unlock(&nl_lock, lf); }
 else if(ne->kind == EP_PTYM && ne->vfd >= 0 && ne->vfd < LX_PTY_MAX) lx_ptys[ne->vfd].mrefs++;
 else if(ne->kind == EP_PTYS && ne->vfd >= 0 && ne->vfd < LX_PTY_MAX) lx_ptys[ne->vfd].srefs++;
 return nfd;
}
static int lx_dup(proc_t* pr, int ofd, int minfd){
 if(ofd < 0 || ofd > 1023 || !pr->ep[ofd].kind) return -9;
 int nfd = ep_alloc_from(pr, minfd);
 if(nfd < 0) return -24;
 return lx_dup_to(pr, ofd, nfd);
}

/* ELF image source (O15): a memory image, or streamed from disk via
   fs_read_range, so executables are no longer bounded by a whole-file
   kernel buffer (the old kimg[262144] spawn path). */
typedef struct { const u8 *mem; const char *path; u64 len; } elf_src_t;
static bool elf_rd(const elf_src_t *s, u64 off, void *dst, u64 n){
 if(off + n > s->len) return false;
 if(s->mem){ const u8 *p = s->mem + off; u8 *q = (u8 *)dst; for(u64 i = 0; i < n; i++) q[i] = p[i]; return true; }
 u64 got = 0;
 return fs_read_range(s->path, off, dst, n, &got) && got == n;
}
/* O38-4: build a private slot-0 for a low-address Linux process.
   PDPT[1..] share the kernel's (read-only after boot); PDPT[0] gets a
   fresh PD copying the kernel's 2 MiB supervisor leaves, except the
   reserved band's chunks, which get fresh PTs pre-filled with identity
   supervisor PTEs - the loader's map_user then replaces exactly the
   image's pages with user pages. Everything an interrupt/fault path
   touches (IDT/GDT/TSS/stacks/driver state, all below 4 MiB, plus
   MMIO leaves) stays reachable under this CR3. */
static bool lx_build_low_pml4(proc_t* pr){
 const u64* kpml4 = (const u64*)(uptr)paging_cr3();
 u64* upml4 = (u64*)(uptr)pr->pml4;
 const u64* kpdpt = (const u64*)(uptr)(kpml4[0] & ~0xFFFULL);
 u64 pdpt_f = proc_new_frame(pr); if(!pdpt_f) return false;
 u64* pdpt = (u64*)(uptr)pdpt_f;
 for(int i = 1; i < 512; i++) pdpt[i] = kpdpt[i];
 u64 pd_f = proc_new_frame(pr); if(!pd_f) return false;
 u64* pd = (u64*)(uptr)pd_f;
 const u64* kpd = (const u64*)(uptr)(kpdpt[0] & ~0xFFFULL);
 for(int i = 0; i < 512; i++) pd[i] = kpd[i];
 pdpt[0] = pd_f | PG_P | PG_RW | PG_U;   /* U on intermediates: leaves still decide (identity leaves keep U=0) */
 upml4[0] = pdpt_f | PG_P | PG_RW | PG_U;
 for(u64 va = LX_BAND_LO; va < LX_BAND_HI; va += 0x200000ULL){
  u64 pt_f = proc_new_frame(pr); if(!pt_f) return false;
  u64* pt = (u64*)(uptr)pt_f;
  for(int i = 0; i < 512; i++) pt[i] = (va + (u64)i * 4096ULL) | PG_P | PG_RW;
  pd[(va >> 21) & 0x1FF] = pt_f | PG_P | PG_RW | PG_U;
 }
 return true;
}

static int load_interp(proc_t* pr, const char* path, u64 base, u64* entry_out, u64* span_out);
static void resolve_into(proc_t* pr, const char* in, char* out);
static int load_elf_src(proc_t* pr, const elf_src_t* src){
 if(src->len < sizeof(elf64_hdr)) return -1;
 elf64_hdr eh;
 if(!elf_rd(src, 0, &eh, sizeof(eh))) return -1;
 if(eh.ident[0] != 0x7F || eh.ident[1] != 'E' || eh.ident[2] != 'L' || eh.ident[3] != 'F') return -2;
 if(eh.ident[4] != 2 || eh.machine != 0x3E) return -3;
 if(eh.type != 2 && !(pr->linux && eh.type == 3) && !(!pr->linux && eh.type == 3)) return -3;   /* O38-3: static PIE ok for Linux; N6/D2: native ET_DYN admitted too (the form gate below requires its PT_INTERP) */
 if(eh.phoff > src->len || eh.phnum > 32) return -4;
 u64 lx_bias = (pr->linux && eh.type == 3) ? (USER_BASE + 0x400000ULL) : 0;   /* O38-3 load bias */
 u64 nv_bias = (!pr->linux && eh.type == 3) ? USER_BASE : 0;   /* N6/D2: native ET_DYN loads at USER_BASE, same base as ET_EXEC */
 pr->pml4 = proc_new_frame(pr); if(!pr->pml4) return -5;
 const u64* kpml4 = (const u64*)(uptr)paging_cr3();
 u64* upml4 = (u64*)(uptr)pr->pml4;
 for(int i = 0; i < 512; i++) upml4[i] = kpml4[i];
 upml4[(USER_BASE >> 39) & 0x1FF] = 0;               /* user slot starts empty */
 bool lx_low = false;
 if(pr->linux){ pr->lx_low = false; pr->lx_brk = 0; pr->lx_brk_cur = 0; pr->lx_brk_cap = 0; }   /* P1: the segment loop below only RAISES lx_brk (max) - without a per-image reset, execve inherits the parent's break (mksh's low-band end sat 0x50000 past ghello's real image end, so glibc ld.so based its sbrk heap in unmapped space and died on first heap write). RACE-FIX2 2026-10-26: always re-derive from THIS image. On execve the field used to survive from the previous image: a low-band parent (musl ET_EXEC) left it true, the ET_DYN branch below never cleared it, and the execve reset then computed lx_mmap_next with the low formula against the new stack top - landing the bump allocator just under the interpreter image, whose pages the linker's own reservations then overwrote. The ET_EXEC-low branch below sets it true again when this image really is low. */
 if(pr->linux && eh.type == 2){
  bool any = false, all_low = true;
  for(u32 pi = 0; pi < eh.phnum; pi++){
   elf64_phdr ph;
   if(!elf_rd(src, eh.phoff + (u64)pi * eh.phentsize, &ph, sizeof(ph))) return -4;
   if(ph.type != 1) continue;
   any = true;
   if(ph.vaddr < 0x10000ULL || ph.vaddr + ph.memsz > LX_BAND_HI) all_low = false;
  }
  lx_low = any && all_low;
  if(lx_low){
   pr->lx_low = true; pr->lx_stack_top = LX_LOW_STACK_TOP; pr->lx_brk_cap = LX_BAND_HI;
   if(!lx_build_low_pml4(pr)) return -5;
  }
 }
 u64 interp_off = 0, interp_len = 0;
 u64 nv_img_end = 0;   /* N6/D2: native ET_DYN span tracking for the span gate */
 for(u32 pi = 0; pi < eh.phnum; pi++){
  elf64_phdr ph;
  if(!elf_rd(src, eh.phoff + (u64)pi * eh.phentsize, &ph, sizeof(ph))) return -4;
  if(ph.type == 3){ interp_off = ph.offset; interp_len = ph.filesz; continue; }  /* PT_INTERP: loaded below (N6/D2: recorded for native too; the LX evaluation is unchanged) */
  if(ph.type != 1) continue;                          /* PT_LOAD only */
  ph.vaddr += lx_bias + nv_bias;                      /* at most one bias is ever nonzero */
  if(pr->linux){
    if(lx_low){ if(ph.vaddr < 0x10000ULL || ph.vaddr + ph.memsz > LX_BAND_HI || ph.memsz < ph.filesz) return -6; }
    else if(ph.vaddr < USER_BASE || ph.vaddr + ph.memsz > USER_LIMIT || ph.memsz < ph.filesz) return -6;
    if(ph.vaddr + ph.memsz > pr->lx_brk) pr->lx_brk = ph.vaddr + ph.memsz;
    if(eh.phoff >= ph.offset && eh.phoff < ph.offset + ph.filesz) pr->lx_phdr = ph.vaddr + (eh.phoff - ph.offset);
    pr->lx_phnum = eh.phnum;
   } else {
    if(ph.vaddr < USER_BASE || ph.vaddr + ph.memsz > USER_LIMIT || ph.memsz < ph.filesz) return -6;
    if(eh.phoff >= ph.offset && eh.phoff < ph.offset + ph.filesz) pr->lx_phdr = ph.vaddr + (eh.phoff - ph.offset);   /* N6/D2: native phdr bookkeeping (AT_PHDR source; no native consumer existed before) */
    pr->lx_phnum = eh.phnum;
    if(ph.vaddr + ph.memsz > nv_img_end) nv_img_end = ph.vaddr + ph.memsz;
   }
  if(ph.offset + ph.filesz > src->len) return -7;
  u64 va0 = ph.vaddr & ~0xFFFULL, va1 = (ph.vaddr + ph.memsz + 0xFFF) & ~0xFFFULL;
  for(u64 va = va0; va < va1; va += 4096){
   u64 phys = proc_new_frame(pr); if(!phys) return -5;
   u8* dst = (u8*)(uptr)phys;
   u64 seg_end = ph.vaddr + ph.filesz;
   u64 lo = va > ph.vaddr ? va : ph.vaddr;
   u64 hi = va + 4096 < seg_end ? va + 4096 : seg_end;
   if(lo < hi && !elf_rd(src, ph.offset + (lo - ph.vaddr), dst + (lo - va), hi - lo)) return -7;
   if(!map_user(pr, va, phys)) return -5;
  }
 }
 if(lx_bias) pr->lx_stack_top = USER_LIMIT - 0x100000ULL;   /* O50: PIE stack above the image span (was USER_BASE+16MiB, inside a large PIE) */
 u32 nsp = USER_STACK_PAGES; if(pr->linux && pr->lx_stack_pages){ nsp = pr->lx_stack_pages; if(nsp > LX_STACK_PHYS_MAX) nsp = LX_STACK_PHYS_MAX; }
 for(u32 i = 0; i < nsp; i++){
  u64 phys = proc_new_frame(pr); if(!phys) return -5;
  if(pr->linux){ pr->lx_stack_phys[i] = phys; if(!map_user(pr, pr->lx_stack_top - (u64)(i + 1) * 4096ULL, phys)) return -5; }
   else if(!map_user(pr, USER_STACK_TOP - (i + 1) * 4096ULL, phys)) return -5;
 }
 pr->entry = eh.entry + lx_bias + nv_bias;
 if(pr->linux){ if(lx_low){ if(pr->entry < 0x10000ULL || pr->entry >= LX_BAND_HI) return -8; } else if(pr->entry < USER_BASE || pr->entry >= USER_LIMIT) return -8; }
 else if(pr->entry < USER_BASE || pr->entry >= USER_LIMIT) return -8;
 /* O58: dynamic linking - map the interpreter and hand control to it.
    The executable's own entry moves to AT_ENTRY; the process starts
    in the interpreter with AT_BASE pointing at its load bias. o85:
    low-address (ET_EXEC) dynamic binaries take the same path - the
    image already sits mapped in LX_BAND, the interpreter loads at the
    high bias, and lx_range_ok covers both regions, so the old
    low+interp refusal is gone. */
 /* N6/D2 form gates (native only): a native ET_DYN must carry its
    interpreter (self-relocating static PIE is out of v1 scope - fail
    loudly at spawn instead of running with an unrelocated GOT), a
    native ET_EXEC must not carry one (dynamic main images are PIE;
    ET_EXEC + interp would need COPY relocations, which ld-alexos
    refuses), and a native ET_DYN image must not reach the stack band.
    All failures ride the spawn_src cleanup path: no half-built
    process, no halt. */
 if(!pr->linux && eh.type == 3 && !interp_len) return -9;
 if(!pr->linux && eh.type == 2 && interp_len) return -9;
 if(!pr->linux && eh.type == 3 && nv_img_end > USER_STACK_TOP - (u64)USER_STACK_PAGES * 4096ULL) return -9;
 if(interp_len){
  char ipath[128];
  if(interp_len >= sizeof(ipath)) return -10;
  if(!elf_rd(src, interp_off, ipath, interp_len)) return -10;
  ipath[interp_len] = 0;
  if(ipath[0] != '/') return -10;
  char ripath[128]; resolve_into(pr, ipath, ripath);   /* o83: the interpreter path is a GUEST path - under chroot it must load from inside the root, not the outer volume's identical copy */
  u64 ientry = 0; u64 ispan = 0;
  int irc = load_interp(pr, ripath, USER_BASE + 0x8000000ULL, &ientry, pr->linux ? (u64*)0 : &ispan);
  if(irc) return irc;
  serial_text("[LX] interp loaded: "); serial_text(ipath); serial_text("\r\n");
  pr->lx_exe_entry = pr->entry;
  pr->entry = ientry;
  pr->lx_interp_base = USER_BASE + 0x8000000ULL;
  if(!pr->linux && ispan && pr->nv_nmap < NV_NREG){
   /* N6/D6: the interpreter base (+128 MiB) sits INSIDE the native
      mmap arena, and the bump allocator does not consult live
      records - an application mmap'ing cumulatively past it would
      eventually be handed the interpreter's own pages. A sentinel
      record (prot 0xFF: real prot values only use &7) reserves the
      span: nv_va_alloc's bump path skips records, and cases 47/48
      refuse to touch it. Its frames ride the proc frame registry
      like any other loader frame, so teardown is unchanged. */
   int ri = pr->nv_nmap++;
   pr->nv_map_va[ri] = USER_BASE + 0x8000000ULL;
   pr->nv_map_len[ri] = ispan;
   pr->nv_map_prot[ri] = 0xFF;
  }
 }
 return 0;
}
static int load_elf(proc_t* pr, const u8* img, u64 len){
 elf_src_t s; s.mem = img; s.path = 0; s.len = len;
 return load_elf_src(pr, &s);
}
static bool elf_src_for_path(const char* apath, elf_src_t* out){
 bool isdir = false; u32 sz = 0;
 if(!fs_path_info(apath, &isdir, &sz) || isdir) return false;
 out->mem = 0; out->path = apath; out->len = sz;
 return true;
}

/* O58 (Android route A-1): load a PT_INTERP interpreter at a fixed
   bias in the user window. The interpreter is an ordinary ET_DYN
   shared object on the guest fs (musl ld.so now, bionic linker64
   later); its segments are page-filled exactly like the main image
   and its frames join the process teardown list. */
static int load_interp(proc_t* pr, const char* path, u64 base, u64* entry_out, u64* span_out){
 elf_src_t s; if(!elf_src_for_path(path, &s)) return -20;
 if(s.len < sizeof(elf64_hdr)) return -21;
 elf64_hdr eh; if(!elf_rd(&s, 0, &eh, sizeof(eh))) return -21;
 if(eh.ident[0] != 0x7F || eh.ident[1] != 'E' || eh.ident[2] != 'L' || eh.ident[3] != 'F') return -22;
 if(eh.ident[4] != 2 || eh.machine != 0x3E) return -22;
 if(eh.type != 3) return -22;                       /* interpreters are shared objects */
 if(eh.phoff > s.len || eh.phnum > 32) return -22;
 u64 span_top = base;
 for(u32 pi = 0; pi < eh.phnum; pi++){
  elf64_phdr ph;
  if(!elf_rd(&s, eh.phoff + (u64)pi * eh.phentsize, &ph, sizeof(ph))) return -22;
  if(ph.type != 1) continue;
  if(ph.memsz < ph.filesz) return -23;
  u64 va = base + ph.vaddr;
  if(va + ph.memsz > span_top) span_top = va + ph.memsz;   /* N6/D6: mapped span (for the native sentinel record) */
  if(va < USER_BASE || va + ph.memsz > USER_LIMIT || va + ph.memsz < va) return -23;
  if(ph.offset + ph.filesz > s.len) return -23;
  u64 va0 = va & ~0xFFFULL, va1 = (va + ph.memsz + 0xFFF) & ~0xFFFULL;
  for(u64 p = va0; p < va1; p += 4096){
   u64 phys = proc_new_frame(pr); if(!phys) return -5;
   u8* dst = (u8*)(uptr)phys;
   u64 seg_end = va + ph.filesz;
   u64 lo = p > va ? p : va;
   u64 hi = p + 4096 < seg_end ? p + 4096 : seg_end;
   if(lo < hi && !elf_rd(&s, ph.offset + (lo - va), dst + (lo - p), hi - lo)) return -23;
   if(!map_user(pr, p, phys)) return -5;
  }
 }
 *entry_out = base + eh.entry;
 if(span_out) *span_out = (span_top - base + 0xFFFULL) & ~0xFFFULL;
 return 0;
}

/* ---- user tty: framebuffer panel + serial mirror, backed by a
   real scrollback grid (the G-era version wrapped to the top and
   lost everything). Panel geometry is unchanged: text at x=24,
   y=430..690 in 16 px lines (17 visible rows). ---- */
extern void console_text(u64,u64,const char*,u32);
extern void console_fill_rect(u64,u64,u64,u64,u32);
extern u32 console_bg(void);
extern void keyboard_irq(void);   /* WM batch: 8042 keyboard drain (keyboard.c); LX input waits pump it - see lx_kbd_fill */
#define TTY_ROWS_VIS 17
#define TTY_COLS_MAX 240
#define TTY_LINES 200
/* Text geometry follows the actual framebuffer (was fixed for 1280x800:
   origin y=430, 148 columns; identical at that size). */
static int tv_x=24,tv_y=-1,tv_w=0,tv_rows=TTY_ROWS_VIS; static bool tv_vis=true;
void tty_set_view(int x,int y,int w,int rows){tv_x=x;tv_y=y;tv_w=w;if(rows<4)rows=4;if(rows>40)rows=40;tv_rows=rows;}
void tty_set_visible(bool v){tv_vis=v;}
static int tty_cols(void){extern u64 console_width(void);int c=(int)((console_width()-96)/8);if(tv_w>0){int wc=(tv_w-20)/8;if(wc<c)c=wc;}if(c<40)c=40;if(c>TTY_COLS_MAX)c=TTY_COLS_MAX;return c;}
static int tty_y0(void){if(tv_y>=0)return tv_y;extern u64 console_height(void);return (int)console_height()-370;}
static char tty_grid[TTY_LINES][TTY_COLS_MAX + 1];
static int tty_total;        /* logical index of the current line */
static int tty_cx;           /* cursor column on the current line */
static int tty_view;         /* lines scrolled back (0 = live) */
static char *tty_line(int logical) { return tty_grid[logical % TTY_LINES]; }
static int tty_first(void) { int f = tty_total - (TTY_LINES - 1); return f > 0 ? f : 0; }
static void tty_draw_row(int vis_row, int logical) {
    if (!tv_vis) return;
    int y = tty_y0() + vis_row * 16;
    console_fill_rect(tv_x, (u64)y, (u64)tty_cols() * 8, 16, console_bg());
    const char *s = tty_line(logical);
    if (s[0]) console_text(tv_x, (u64)y, s, 0x00ffff);
}
void tty_render_full(void) {
    if (!tv_vis) return;
    int rows = tv_rows;
    int bottom = tty_total - tty_view;
    int top = bottom - (rows - 1);
    for (int r = 0; r < rows; r++) {
        int lg = top + r;
        if (lg < tty_first() || lg > tty_total) {
            console_fill_rect(tv_x, (u64)(tty_y0() + r * 16), (u64)tty_cols() * 8, 16, console_bg());
            continue;
        }
        tty_draw_row(r, lg);
    }
}
void tty_scroll(int delta) {
    tty_view += delta;
    int maxv = (tty_total - (tv_rows - 1)) - tty_first();
    if (maxv < 0) maxv = 0;
    if (tty_view > maxv) tty_view = maxv;
    if (tty_view < 0) tty_view = 0;
    tty_render_full();
}
static void tty_newline(void) {
    tty_total++;
    tty_cx = 0;
    char *nl = tty_line(tty_total);
    for (int i = 0; i <= TTY_COLS_MAX; i++) nl[i] = 0;
}
static void tty_putc(char c){
 char s[2]; s[0]=c; s[1]=0;
 serial_text(s);
 if(c=='\n'){ tty_newline(); tty_view=0; if(tv_vis){extern void console_scroll_up(u64,u64,u64,u64,u64);console_scroll_up((u64)tv_x,(u64)tty_y0(),(u64)tty_cols()*8,(u64)tv_rows*16,16);tty_draw_row(tv_rows-1,tty_total);} return; }
 if(c=='\r'){ tty_cx=0; return; }
 if(c=='\b'){ if(tty_cx>0){ tty_cx--; tty_line(tty_total)[tty_cx]=0; if(!tty_view)tty_draw_row(tv_rows-1,tty_total); } return; }
 if(c<0x20||c>0x7E)c='?';
 if(tty_cx>=tty_cols())tty_newline();
 tty_line(tty_total)[tty_cx++]=c;
 tty_line(tty_total)[tty_cx]=0;
 if(!tty_view)tty_draw_row(tv_rows-1,tty_total);
}
/* ---- tty line ownership (N1) ----
   A process owns the output line from its first char until it emits
   '\n'. Output from other processes meanwhile is held in their
   per-process pending buffer and flushed whole-line when the line
   frees up. Before this, every write() hit the grid immediately, so
   preemption between spin's per-digit write calls shredded its line
   into the ush prompt character-wise. Kernel messages (fault/kill
   notices) still use tty_putc directly and may cut in — intended.
   Interactive echo is unaffected: the owner types on its own line. */
static int tty_owner = -1;
#define TTY_FLUSHING (-2)   /* a flush is emitting: everyone else buffers */
/* The tty state machine (owner, pending buffers, flush) is only safe
   if each operation runs to completion: the timer can preempt a
   writer between ANY two chars, and three successive probes caught
   foreign output inside lines at three different seams (mid-write,
   backlog-dump-before-claim, flush-vs-append on the same pbuf). So
   the three entry points below run with interrupts masked, flags
   restored on exit. None of them sleeps, and the work is bounded
   (a line dump is ~150 grid+serial chars). */
static inline u64 irq_save(void){ u64 fl; __asm__ volatile("pushfq; popq %0; cli":"=r"(fl)::"memory"); return fl; }
static inline void irq_restore(u64 fl){ __asm__ volatile("pushq %0; popfq"::"r"(fl):"memory"); }
/* Emit every complete pending line, whole. The caller must hold the
   line via the TTY_FLUSHING sentinel: a flush runs char by char and
   CAN be preempted, and while the first version flushed with the
   owner simply cleared, a preempting writer saw a free line and
   sprayed its chars straight into the middle of the flushed line
   (the mix probe caught "echo fg-" inside a spin line this way). */
static void tty_flush_pending_locked(void){
 bool again=true;
 while(again){
  again=false;
  for(int i=0;i<MAXPROCS;i++){
   proc_t* q=&procs[i];
   if(!q->used||q->plen<=0)continue;
   int nl=-1;
   for(int k=0;k<q->plen;k++)if(q->pbuf[k]=='\n'){nl=k;break;}
   if(nl<0)continue;
   for(int k=0;k<=nl;k++)tty_putc(q->pbuf[k]);
   int rem=q->plen-(nl+1);
   for(int k=0;k<rem;k++)q->pbuf[k]=q->pbuf[nl+1+k];
   q->plen=rem;
   again=true;
  }
 }
}
static void tty_flush_pending(void){
 if(tty_owner==TTY_FLUSHING)return;         /* re-entrant call: the outer flush rescans anyway */
 u64 fl=irq_save();
 tty_owner=TTY_FLUSHING;
 tty_flush_pending_locked();
 tty_owner=-1;
 irq_restore(fl);
}
static void tty_write_proc(proc_t* pr, const u8* b, u64 n){
 /* Process the write in line-sized segments, each inside one
    critical section (see the note at irq_save): preemption may only
    land between segments, where the owner/pbuf state is consistent.
    This also bounds interrupt-off time to about a line, even for a
    16 KB cat dump. */
 u64 i2=0;
 while(i2<n){
  u64 seg=i2;
  while(seg<n && b[seg]!='\n' && seg-i2<200) seg++;
  if(seg<n && b[seg]=='\n') seg++;
  u64 fl=irq_save();
  serial_hold();   /* P6b1: hold across the whole segment - tty_putc emits serial_text per byte, so without this two CPUs' user prints shred each other byte-wise (compositor + client in P6b1); kernel lines already hold it per line via serial_text */
  for(u64 k=i2;k<seg;k++){
   char c=(char)b[k];
   if(tty_owner==-1||tty_owner==pr->tid){
    tty_owner=pr->tid;                  /* claim BEFORE dumping the pending backlog: dumping first left the line unowned for the whole dump, and a preempting writer emitted straight into the gap between the backlog tail and this char (mix2 caught cat output inside a spin line exactly there) */
    if(pr->plen>0){                     /* earlier partial line goes first */
     for(int j=0;j<pr->plen;j++)tty_putc(pr->pbuf[j]);
     pr->plen=0;
    }
    tty_putc(c);
    if(c=='\n'){ tty_owner=-1; tty_flush_pending(); }
   }else{
    if(pr->plen<148)pr->pbuf[pr->plen++]=c;
    if(pr->plen>=148){                  /* backlog full (the line owner is sitting on an unterminated prompt, say): spill COMPLETE lines only, keep the partial tail buffered - spilling the tail too was the last interleave source (mix probes) */
     int m=-1;
     for(int j=0;j<pr->plen;j++)if(pr->pbuf[j]=='\n')m=j;
     if(m>=0){
      for(int j=0;j<=m;j++)tty_putc(pr->pbuf[j]);
      int rem=pr->plen-(m+1);
      for(int j=0;j<rem;j++)pr->pbuf[j]=pr->pbuf[m+1+j];
      pr->plen=rem;
     }else{                              /* one single line longer than the buffer: nothing sane to do but emit it */
      for(int j=0;j<pr->plen;j++)tty_putc(pr->pbuf[j]);
      pr->plen=0;
     }
    }
   }
  }
  serial_release();
  irq_restore(fl);
  i2=seg;
 }
}
static void tty_proc_gone(proc_t* pr){
 u64 fl=irq_save();
 if(tty_owner==TTY_FLUSHING){ irq_restore(fl); return; }   /* an outer flush is mid-line; it rescans all procs and will take this one's complete lines */
 if(pr->plen>0){                       /* a dying process keeps its last words */
  int prev=tty_owner;
  tty_owner=TTY_FLUSHING;              /* the raw emit below must not interleave either */
  for(int k=0;k<pr->plen;k++)tty_putc(pr->pbuf[k]);
  pr->plen=0;
  tty_owner=prev;
 }
 if(tty_owner==pr->tid){ tty_owner=-1; tty_flush_pending(); }
 irq_restore(fl);
}
static bool user_range_ok(u64 va, u64 n){ return va>=USER_BASE && va+n<=USER_LIMIT && va+n>=va; }
static u64 key_ascii(longos_keycode_t k, u8 m){
 bool sh=(m&0x22)!=0;
 bool ctrl=(m&0x11)!=0;                    /* A-4: Ctrl was never mapped - ^C arrived as plain 'c' */
 if(ctrl && k>=KEY_A && k<=KEY_Z) return (u64)(k - KEY_A + 1);   /* ^A..^Z = 1..26 */
 if(ctrl && k==KEY_LBRACKET) return 27;
 if(ctrl && k==KEY_BACKSLASH) return 0x1C;
 if(ctrl && k==KEY_RBRACKET) return 0x1D;
 if(k>=KEY_A&&k<=KEY_Z){ u64 c='a'+(k-KEY_A); if(sh)c-=32; return c; }
 if(k>=KEY_1&&k<=KEY_9){ if(sh){ const char* sym="!@#$%^&*("; return (u64)sym[k-KEY_1]; } return '1'+(k-KEY_1); }
 if(k==KEY_0)return sh?')':'0';
 if(k==KEY_SPACE)return ' ';
 if(k==KEY_ENTER)return '\n';
 if(k==KEY_MINUS)return sh?'_':'-';
 if(k==KEY_EQUAL)return sh?'+':'=';
 if(k==KEY_LBRACKET)return sh?'{':'[';
 if(k==KEY_RBRACKET)return sh?'}':']';
 if(k==KEY_BACKSLASH)return sh?'|':'\\';
 if(k==KEY_SEMICOLON)return sh?':':';';
 if(k==KEY_APOSTROPHE)return sh?'\"':'\'';
 if(k==KEY_GRAVE)return sh?'~':'`';
 if(k==KEY_COMMA)return sh?'<':',';
 if(k==KEY_DOT)return sh?'>':'.';
 if(k==KEY_SLASH)return sh?'?':'/';
 if(k==KEY_BACKSPACE)return 8;
 return 0;
}

/* Split args (a kernel-space, space-separated string such as
   "/CAT.ELF /T1.TXT") into tokens and build argc/argv on the user
   stack: strings just below USER_STACK_TOP, the pointer array under
   them. Returns the argv address; argc via out-param. */
/* Lay out the child's initial stack: env strings and arg strings grow
   down from USER_STACK_TOP, then the argv pointer array, then the envp
   pointer array below it. Returns the initial user rsp (the lowest
   array, 16-aligned); argv/envp array addresses go to the out-params.
   env is one string of '\n'-separated "K=V" entries (may be NULL). */
/* N6/D1: dynamic-spawn stack variant. The layout is build_stack's,
   plus, below the envp array: the AT_EXECFN string, 16 AT_RANDOM
   bytes, and the auxv array itself. rsp = the auxv base (16-aligned),
   which is also handed to the entry frame as r8. The interpreter
   consumes the auxv; when it jumps to the main image it passes
   rdi/rsi/rdx through untouched, so the main image sees exactly the
   register view of a static spawn. Static spawns never come here:
   their stack bytes and r8 (=0) are unchanged. */
static u64 build_stack_dyn(proc_t* pr, const char* args, const char* env,
                           int* argc_out, u64* argv_out, u64* envp_out, u64* auxv_out);
static u64 build_stack(proc_t* pr, const char* args, const char* env,
                       int* argc_out, u64* argv_out, u64* envp_out){
 char toks[8][64]; int nt=0;
 if(args){
  const char* p=args;
  while(*p&&nt<8){
   while(*p==' ')p++;
   if(!*p)break;
   int n=0; while(p[n]&&p[n]!=' '&&n<63)n++;
   for(int i=0;i<n;i++)toks[nt][i]=p[i];
   toks[nt][n]=0; nt++; p+=n;
  }
 }
 if(!nt){ const char* d="user"; int n=0; while(d[n]){toks[0][n]=d[n];n++;} toks[0][n]=0; nt=1; }
 char etoks[16][128]; int ne=0;
 if(env){
  const char* p=env;
  while(*p&&ne<16){
   while(*p=='\n')p++;
   if(!*p)break;
   int n=0; while(p[n]&&p[n]!='\n'&&n<127)n++;
   for(int i=0;i<n;i++)etoks[ne][i]=p[i];
   etoks[ne][n]=0; ne++; p+=n;
  }
 }
 u64 sp=USER_STACK_TOP;
 u64 eaddrs[16];
 for(int i=ne-1;i>=0;i--){
  u32 n=0; while(etoks[i][n])n++;
  sp-=n+1;
  proc_write_bytes(pr,sp,etoks[i],n+1);
  eaddrs[i]=sp;
 }
 u64 addrs[8];
 for(int i=nt-1;i>=0;i--){
  u32 n=0; while(toks[i][n])n++;
  sp-=n+1;
  proc_write_bytes(pr,sp,toks[i],n+1);
  addrs[i]=sp;
 }
 sp&=~7ULL;
 sp-=(u64)(nt+1)*8;
 u64 argv_base=sp;
 for(int i=0;i<nt;i++){ u64 v=addrs[i]; proc_write_bytes(pr,sp+(u64)i*8,&v,8); }
 { u64 z=0; proc_write_bytes(pr,sp+(u64)nt*8,&z,8); }
 sp-=(u64)(ne+1)*8;
 u64 envp_base=sp;
 for(int i=0;i<ne;i++){ u64 v=eaddrs[i]; proc_write_bytes(pr,sp+(u64)i*8,&v,8); }
 { u64 z=0; proc_write_bytes(pr,sp+(u64)ne*8,&z,8); }
 *argc_out=nt;
 *argv_out=argv_base;
 *envp_out=envp_base;
 return envp_base&~0xFULL;
}

static u64 build_stack_dyn(proc_t* pr, const char* args, const char* env,
                           int* argc_out, u64* argv_out, u64* envp_out, u64* auxv_out){
 u64 sp = build_stack(pr, args, env, argc_out, argv_out, envp_out);
 const char* fn = pr->lx_path;   /* spawn path, filled for every spawn */
 /* ush `run` spawns from a memory image with the placeholder name
    "user" in lx_path; the real path is then the first token of the
    command line (args), which is exactly what ush opened. File
    spawns (syscall 10) already carry the true path in lx_path. */
 char tok0[128];
 { int hs = 0; for(const char* q = fn; *q; q++) if(*q == '/') hs = 1;
   if(!hs && args && args[0]){ int ti = 0; while(args[ti] && args[ti] != ' ' && ti < 127){ tok0[ti] = args[ti]; ti++; } tok0[ti] = 0; if(tok0[0]) fn = tok0; } }
 u32 fl = 0; while(fn[fl]) fl++;
 sp -= (u64)fl + 1;
 u64 execfn = sp;
 proc_write_bytes(pr, sp, fn, fl + 1);
 sp -= 16;
 u64 rnd = sp;
 u8 rb[16];
 for(int i = 0; i < 16; i++) rb[i] = (u8)(pr->entry >> ((i % 8) * 8)) ^ (u8)(i * 37);   /* LX idiom: bytes derived from the entry address */
 proc_write_bytes(pr, sp, rb, 16);
 sp = (sp - 9 * 16) & ~0xFULL;
 u64 pairs[18];
 pairs[0] = 3;  pairs[1] = pr->lx_phdr;        /* AT_PHDR */
 pairs[2] = 4;  pairs[3] = 56;                 /* AT_PHENT */
 pairs[4] = 5;  pairs[5] = pr->lx_phnum;       /* AT_PHNUM */
 pairs[6] = 6;  pairs[7] = 4096;               /* AT_PAGESZ */
 pairs[8] = 7;  pairs[9] = pr->lx_interp_base; /* AT_BASE */
 pairs[10] = 9; pairs[11] = pr->lx_exe_entry;  /* AT_ENTRY */
 pairs[12] = 25; pairs[13] = rnd;              /* AT_RANDOM */
 pairs[14] = 31; pairs[15] = execfn;           /* AT_EXECFN */
 pairs[16] = 0; pairs[17] = 0;                 /* AT_NULL */
 proc_write_bytes(pr, sp, pairs, sizeof(pairs));
 *auxv_out = sp;
 return sp;
}

int process_spawn(const u8* img, u64 len, const char* name, const char* args){
 return process_spawn_env(img,len,name,args,0);
}
/* o147: wait-ownership. A supervisor that spawns a process and
   collects it with process_wait registers ownership at spawn
   time (inside spawn_src, before the child is released), and
   process_reap_detached then leaves that zombie alone. Without
   this the orphan sweep - which runs on the shell thread -
   collects any parentless zombie first and the owner's
   process_wait returns -1 with no exit code. lxrun never hit
   it because the shell thread waits on its own children and
   the sweep cannot run meanwhile; a separate waiter thread
   loses the race deterministically. Single-spawner contract:
   the flag is consumed synchronously inside the spawn call,
   so the owned entry point must only be used from one thread
   (the svc manager). Owners MUST process_wait_disown after
   collecting, or a reused tid would inherit the veto. */
static int lx_owned_tids[16];
static bool lx_spawn_own_next;
/* Step 3 (sandbox-lx): spawn-time fd install for the renderer.
   The host prepares a socketpair + two pixel memfds, then spawns
   /sbxrend; spawn_src installs them as fd 3 (socketpair, pipe 1)
   and fd 4/5 (pixel memfds) before the thread is released. Same
   consume-once pattern as lx_spawn_own_next: sbx_spawn_clear() runs
   on every spawn_src exit path, so a failed spawn never leaks the
   install into an unrelated later spawn. */
static int sbx_spawn_pi = -1;      /* upair index, or -1 */
static int sbx_spawn_mfd_a = -1;   /* pixel memfd inst, or -1 */
static int sbx_spawn_mfd_b = -1;
static u64 sbx_spawn_brk_cap = 0;  /* bytes added to lx_brk; 0 = default 8MB */
static u32 sbx_spawn_stack_pages = 0;  /* main-stack pages for the spawned proc; 0 = default USER_STACK_PAGES (renderer: 256 = 1 MiB, JS-stack step) */
void sbx_spawn_prepare(int pi, int mfd_a, int mfd_b, u64 brk_cap, u32 stack_pages) {
    sbx_spawn_pi = pi; sbx_spawn_mfd_a = mfd_a; sbx_spawn_mfd_b = mfd_b;
    sbx_spawn_brk_cap = brk_cap; sbx_spawn_stack_pages = stack_pages;
}
static void sbx_spawn_clear(void) {
    sbx_spawn_pi = -1; sbx_spawn_mfd_a = -1; sbx_spawn_mfd_b = -1;
    sbx_spawn_brk_cap = 0; sbx_spawn_stack_pages = 0;
}
static bool lx_is_wait_owned(int tid){ for(int i = 0; i < 16; i++) if(lx_owned_tids[i] == tid) return true; return false; }
static void lx_wait_own(int tid){ for(int i = 0; i < 16; i++) if(!lx_owned_tids[i]){ lx_owned_tids[i] = tid; return; } }
void process_wait_disown(int tid){ for(int i = 0; i < 16; i++) if(lx_owned_tids[i] == tid) lx_owned_tids[i] = 0; }

static int spawn_src(const elf_src_t* src, const char* name, const char* args, const char* env, bool linux){
 proc_t* pr=0;
 for(int i=0;i<MAXPROCS;i++)if(!procs[i].used){pr=&procs[i];break;}
 if(!pr)return -10;
 pr->nframes=0; pr->pml4=0;
 pr->tid=-1; pr->used=true;          /* register the slot BEFORE the thread exists, so proc_by_tid() works from the thread's first instruction */
 pr->plen=0;
 pr->cwd[0]='/'; pr->cwd[1]=0;
 pr->lx_root[0]='/'; pr->lx_root[1]=0;
 for(int i=0;i<1024;i++){ pr->ep[i].kind=EP_EMPTY; pr->ep[i].vfd=-1; pr->ep[i].pipe=0; pr->ep[i].owned=0; pr->ep[i].cx=0; }
 pr->ep[0].kind=EP_KBD; pr->ep[1].kind=EP_TTY; pr->ep[2].kind=EP_TTY;
 pr->linux=linux; pr->lx_phdr=0; pr->lx_phnum=0; pr->lx_brk=0; pr->lx_kstack=0; pr->nv_kstack=0; pr->lx_uts=0; pr->lx_mnt=0;   /* o144/o145: spawn starts in the initial UTS + mount namespaces */
 pr->lx_interp_base=0; pr->lx_exe_entry=0;
 { const char* xp = src->path ? src->path : (name ? name : "lxprog"); u32 xi = 0; while(xp[xi] && xi < (u32)sizeof(pr->lx_path) - 1){ pr->lx_path[xi] = xp[xi]; xi++; } pr->lx_path[xi] = 0; }   /* o228 */
 pr->lx_nrsv = 0; pr->lx_nvma = 0; pr->lx_nshm = 0; pr->lx_nmshm = 0; pr->lx_nfva = 0; pr->lx_umask = 0022; pr->lx_rlim_fsize = 0xFFFFFFFFFFFFFFFFULL; pr->nv_nmap = 0; pr->nv_nfva = 0; pr->nv_map_next = USER_BASE + 0x2000000ULL;   /* N2: native mmap arena starts at +32 MiB */   /* o90: lx_nshm reset alongside (a recycled slot must never flush a previous image's records); o107: lx_nmshm likewise; o108: lx_nfva likewise */
 pr->lx_sigpend = 0; pr->lx_pgid = 0; pr->lx_sid = 0;
 pr->lx_ruid = pr->lx_euid = pr->lx_suid = 0; pr->lx_rgid = pr->lx_egid = pr->lx_sgid = 0;   /* o104: lx persona starts as root */
 pr->lx_ppid = 0; pr->lx_wstatus = 0; pr->lx_zombie = false;
 for(int si2 = 0; si2 < 65; si2++){ pr->lx_sighand[si2] = 0; pr->lx_sigact_flags[si2] = 0; pr->lx_sigact_restorer[si2] = 0; pr->lx_sigact_mask[si2] = 0; }
 if(linux){ pr->lx_kstack=kmalloc(LX_KSTACK_BYTES); } else { pr->nv_kstack=kmalloc(LX_KSTACK_BYTES); }   /* N3: native procs get a private syscall stack too (see nv_kstack_invoke) */
 pr->lx_low=false; pr->lx_stack_top=USER_STACK_TOP; pr->lx_brk_cap=0; pr->lx_stack_pages = (linux && sbx_spawn_stack_pages) ? sbx_spawn_stack_pages : 0;
 int rc=load_elf_src(pr,src);
 if(rc){ sbx_spawn_clear(); proc_free_frames(pr); if(pr->lx_kstack){kfree(pr->lx_kstack);pr->lx_kstack=0;} if(pr->nv_kstack){kfree(pr->nv_kstack);pr->nv_kstack=0;} pr->used=false; return rc; }
 if(linux){ { u32 en = 0; const char* nm = name ? name : "lxprog"; while(nm[en] && en < 63){ pr->lx_exe[en] = nm[en]; en++; } pr->lx_exe[en] = 0; } pr->lx_brk_cur = pr->lx_brk; pr->lx_mmap_next = pr->lx_low ? (pr->lx_stack_top - LX_LOW_MMAP_SPAN) : LX_ARENA_BASE; pr->lx_fs = 0; pr->lx_tid_addr = 0; pr->bnd_va = 0; pr->bnd_len = 0; pr->bnd_cur = -1; pr->bnd_looper = false; pr->bnd_slotmask = 0; pr->bnd_nh = 0; if(!pr->lx_brk_cap) pr->lx_brk_cap = pr->lx_brk + (sbx_spawn_brk_cap ? sbx_spawn_brk_cap : 0x800000ULL); }
 int argc=0; u64 argv=0, envp=0; u64 auxv_addr=0;
 u64 rsp;
 if(linux) rsp=build_stack_linux(pr,args,name);
 else if(pr->lx_interp_base) rsp=build_stack_dyn(pr,args,env,&argc,&argv,&envp,&auxv_addr);   /* N6/D1: native + interpreter loaded -> auxv stack */
 else rsp=build_stack(pr,args,env,&argc,&argv,&envp);
 u64 uf[22];
 for(int i=0;i<22;i++)uf[i]=0;
 uf[17]=pr->entry; uf[18]=0x1B; uf[19]=0x202; uf[20]=rsp; uf[21]=0x23;
 if(auxv_addr) uf[7]=auxv_addr;   /* N6/D1: r8 = auxv array (dynamic spawns only; static keeps 0) */
 uf[8]=(u64)argc;                      /* rdi = argc (SysV entry ABI) */
 uf[9]=argv;                           /* rsi = argv */
 uf[11]=envp;                          /* rdx = envp */
 void* t=thread_create_frame(name?name:"proc",uf,pr->pml4);
 if(!t){ sbx_spawn_clear(); proc_free_frames(pr); if(pr->lx_kstack){kfree(pr->lx_kstack);pr->lx_kstack=0;} if(pr->nv_kstack){kfree(pr->nv_kstack);pr->nv_kstack=0;} pr->used=false; return -11; }
 pr->tid=thread_index(t); pr->lx_pgid = pr->tid; pr->lx_sid = pr->tid;
 { lx_thr_claim(pr, pr->tid); }   /* o90: main thread gets an lxthr slot so per-thread signal state exists for it too (kstack stays proc-owned: 0 here, never freed from the slot). N5/D1: open-coded claim loop replaced by lx_thr_claim - identical fields, identical silent-failure behavior */
 if(pr->lx_kstack) sched_set_lx_sp(pr->tid, (u64)(uptr)pr->lx_kstack + LX_KSTACK_BYTES);
 if(pr->nv_kstack) sched_set_lx_sp(pr->tid, (u64)(uptr)pr->nv_kstack + LX_KSTACK_BYTES);   /* N3: scheduler frame-home checks accept the native kstack via the same slot */
 if(lx_spawn_own_next){ lx_wait_own(pr->tid); lx_spawn_own_next = false; }   /* o147: supervisor-owned spawn (see registry above) */
 if(sbx_spawn_pi >= 0 || sbx_spawn_mfd_a >= 0 || sbx_spawn_mfd_b >= 0){
  /* step 3: install the renderer channel + pixel memfds (fd 3/4/5
     are EP_EMPTY here: spawn_src only ever sets 0/1/2 above).
     The upair's refs[1] was pre-counted at sbx_upair_alloc, so the
     socket end is not bumped again; each memfd ref is bumped for
     the new fd (host hold + renderer fd = 2). */
  if(sbx_spawn_pi >= 0 && sbx_spawn_pi < UPAIR_MAX && upairs[sbx_spawn_pi].used){
   pr->ep[3].kind = EP_UNIX; pr->ep[3].vfd = sbx_spawn_pi; pr->ep[3].pipe = 1; pr->ep[3].owned = 1;
  }
  if(sbx_spawn_mfd_a >= 0 && sbx_spawn_mfd_a < LX_MFD_MAX && lx_mfds[sbx_spawn_mfd_a].inuse){
   pr->ep[4].kind = EP_MEMFD; pr->ep[4].vfd = sbx_spawn_mfd_a; pr->ep[4].owned = 1; lx_mfds[sbx_spawn_mfd_a].refs++;
  }
  if(sbx_spawn_mfd_b >= 0 && sbx_spawn_mfd_b < LX_MFD_MAX && lx_mfds[sbx_spawn_mfd_b].inuse){
   pr->ep[5].kind = EP_MEMFD; pr->ep[5].vfd = sbx_spawn_mfd_b; pr->ep[5].owned = 1; lx_mfds[sbx_spawn_mfd_b].refs++;
  }
  sbx_spawn_clear();
 }
 sched_thread_release(pr->tid);      /* runnable only now: proc fully registered */
 return pr->tid;
}

int process_spawn_env(const u8* img, u64 len, const char* name, const char* args, const char* env){
 elf_src_t s; s.mem = img; s.path = 0; s.len = len;
 return spawn_src(&s, name, args, env, false);
}

int process_wait(int tid, int* code_out){
 proc_t* pr=proc_by_tid(tid);
 if(!pr)return -1;
 while(true){
  u32 st=sched_state_of(tid);
  if(st==2)break;
  if(st==0)return -1;               /* already collected */
  thread_yield();
 }
 int code=0;
 if(!sched_collect(tid,&code))return -1;
 for(int i = 0; i < LX_THR_MAX; i++){
  if(lx_thrs[i].used && lx_thrs[i].pr == pr){
   int tries = 0;
   while(sched_state_of(lx_thrs[i].tid) != 2 && sched_state_of(lx_thrs[i].tid) != 0 && tries++ < 300000) thread_yield();   /* o90: same already-collected (state 0) rule as wait4's loop 2 */
   int cc = 0; sched_collect(lx_thrs[i].tid, &cc);
   if(lx_thrs[i].kstack){ kfree(lx_thrs[i].kstack); lx_thrs[i].kstack = 0; }
   nv_thr_stack_release(pr, &lx_thrs[i]);   /* N5: unjoined threads' kernel stacks are reclaimed here */
   lx_thrs[i].used = false;
  }
 }
 proc_close_all(pr);
 proc_free_frames(pr);
 if(pr->lx_kstack){ kfree(pr->lx_kstack); pr->lx_kstack=0; }
 if(pr->nv_kstack){ kfree(pr->nv_kstack); pr->nv_kstack=0; }
 pr->used=false;
 if(code_out)*code_out=code;
 return 0;
}

/* WM batch: keyboard foreground-run marker. While one of the
   synchronous console-run wrappers below waits on its child, that
   child owns process-side keyboard reads (see kbd_entitled): the
   shell thread is parked inside the wait and cannot consume the
   shared queue itself, so the foreground child is the only possible
   reader. Save/restore keeps nested runs stacked correctly. */
static volatile int kbd_fg_tid = -1;

/* WM batch: single-owner keyboard focus, process side. The shared
   keyboard queue has exactly one consumer class at a time:
   - user session (kbd_focus_user): process readers own it (ush and
     its session processes share the tty discipline); the kernel
     shell's poll does not drain the queue (input_dev.c).
   - kernel shell: only the synchronous foreground run child (and
     its LX descendants, via the lx_ppid chain) may read; every
     other process reader sees an empty queue.
   Before this gate, ush's read_key loop raced the kernel shell for
   the same queue after focus returned to the terminal, splitting
   typed lines across both shells (real-machine report). */
static bool kbd_entitled(proc_t* pr){
 if(kbd_user_focus()) return true;
 int fg = kbd_fg_tid;
 if(fg < 0) return false;
 if(pr->tid == fg) return true;
 if(pr->linux){
  int t = pr->lx_ppid;
  for(int g = 0; t > 0 && g < 32; g++){
   if(t == fg) return true;
   proc_t* p = proc_by_tid(t);
   if(!p || !p->linux) break;
   t = p->lx_ppid;
  }
 }
 return false;
}

/* Synchronous convenience used by the shell's `run`: spawn + wait. */
int process_run_ex(const u8* img, u64 len, const char* args, int* exit_out){
 int tid=process_spawn(img,len,"user",args);
 if(tid<0)return tid;
 int prev = kbd_fg_tid; kbd_fg_tid = tid;
 int rc = process_wait(tid,exit_out);
 kbd_fg_tid = prev;
 return rc;
}

/* Detached spawn for GUI launchers (the App Store): the process runs
   on its own; process_reap_detached() (called from shell_poll)
   collects it when it exits so proc slots never leak. */
static int detached_tids[4];
static int detached_register(int tid){
 if(tid<0)return tid;
 for(int i=0;i<4;i++)if(detached_tids[i]==0){detached_tids[i]=tid;return tid;}
 return tid;   /* list full: process still runs; worst case its slot is reaped by a later ush wait of the same tid namespace */
}
int process_spawn_detached(const u8* img, u64 len, const char* name, const char* args){
 return detached_register(process_spawn(img,len,name,args));
}
/* Store path (O15): spawn straight from disk, no whole-file buffer. */
int process_spawn_detached_path(const char* path, const char* name, const char* args){
 elf_src_t s;
 if(!elf_src_for_path(path,&s))return -1;
 return detached_register(spawn_src(&s,name,args,0,false));
}
/* N8 (app registry): lx_path is filled for every spawn (see
 * spawn_src), so it serves as the process's image identity for all
 * personalities. Copy it out for a live tid; find a live process by
 * exact spawn path. Used by the WM to map registry apps to their
 * windows for `gui close <app>`. */
bool process_path_of_tid(int tid, char* out, u32 cap){
 proc_t* pr = proc_by_tid(tid);
 if(!pr || !pr->lx_path[0] || cap < 2) return false;
 u32 i = 0; while(pr->lx_path[i] && i + 1 < cap){ out[i] = pr->lx_path[i]; i++; }
 out[i] = 0; return i > 0;
}
int process_tid_by_path(const char* path){
 for(int i = 0; i < MAXPROCS; i++){
  if(!procs[i].used || !procs[i].lx_path[0]) continue;
  u32 k = 0; while(path[k] && procs[i].lx_path[k] == path[k]) k++;
  if(path[k] == 0 && procs[i].lx_path[k] == 0) return procs[i].tid;
 }
 return -1;
}
/* A-7: forked children whose lx parent died before reaping them (or
   before they exited) land here; shell_poll's reaper collects them with
   the ordinary supervisor path so proc slots and frames never leak. */
static int lx_orphan_tids[64];
static void lx_orphan_register(int tid){
 if(tid <= 0) return;
 for(int i = 0; i < 64; i++) if(lx_orphan_tids[i] == tid) return;
 for(int i = 0; i < 64; i++) if(!lx_orphan_tids[i]){ lx_orphan_tids[i] = tid; return; }
}
/* o104: release a parentless lx zombie. Its frames and slot are held
 * by design for a wait4 that can now never come (the parent is gone),
 * and its threads are already dead (state 2) or scheduler-collected
 * (state 0) - the old reaper required state 2 AND process_wait, whose
 * state-0 early return skipped the release entirely, so orphaned
 * zombies leaked their proc slots permanently (probe113: fork
 * capacity 14 -> 1 after a process abandoned 14 zombies). Mirrors
 * wait4's release tail. */
static void lx_release_zombie(proc_t* zc){
 { int code = 0; sched_collect(zc->tid, &code); }
 for(int i = 0; i < LX_THR_MAX; i++){
  if(lx_thrs[i].used && lx_thrs[i].pr == zc){
   int tr = 0;
   while(sched_state_of(lx_thrs[i].tid) != 2 && sched_state_of(lx_thrs[i].tid) != 0 && tr++ < 10000) thread_yield();
   if(tr >= 10000) return;   /* a thread is somehow still alive: leave the zombie for a later sweep */
   int cc = 0; sched_collect(lx_thrs[i].tid, &cc);
   if(lx_thrs[i].kstack){ kfree(lx_thrs[i].kstack); lx_thrs[i].kstack = 0; }
   nv_thr_stack_release(zc, &lx_thrs[i]);   /* N5 */
   lx_thrs[i].used = false;
  }
 }
 proc_close_all(zc);
 proc_free_frames(zc);
 if(zc->lx_kstack){ kfree(zc->lx_kstack); zc->lx_kstack = 0; }
 if(zc->nv_kstack){ kfree(zc->nv_kstack); zc->nv_kstack = 0; }
 lx_uts_put(zc); lx_mnt_put(zc);   /* o144/o145: drop the UTS + mount ns references */
 zc->used = false; zc->lx_zombie = false;
}
void process_reap_detached(void){
 for(int i = 0; i < 64; i++){
  int tid = lx_orphan_tids[i];
  if(!tid) continue;
  proc_t* zp = proc_by_tid(tid);
  if(!zp || !zp->linux){ lx_orphan_tids[i] = 0; continue; }   /* gone: its own exit path collected it */
  if(lx_is_wait_owned(tid)) continue;                        /* o147: a supervisor waiter owns this zombie's collection */
  if(!zp->lx_zombie) continue;                               /* still alive: an orphan registered by reparenting; lx_child_exited marks it zombie when it exits (o104) */
  int st = sched_state_of(tid);
  if(st != 2 && st != 0) continue;
  lx_release_zombie(zp);
  if(!zp->used) lx_orphan_tids[i] = 0;
 }
 for(int i=0;i<4;i++){
  int tid=detached_tids[i];
  if(tid&&sched_state_of(tid)==2){ int code=0; process_wait(tid,&code); detached_tids[i]=0; }
 }
}
int process_run(const u8* img, u64 len, int* exit_out){
 return process_run_ex(img,len,0,exit_out);
}

static bool copy_user_str(char* dst, u64 va, u32 max){
 for(u32 i=0;i<max;i++){
  if(!user_range_ok(va+i,1))return false;
  char c=*(const char*)(uptr)(va+i);
  dst[i]=c;
  if(!c)return true;
 }
 return false;                        /* no NUL within max */
}

/* Resolve a user path against the process cwd into a canonical
   absolute path (handles ".", "..", duplicate slashes). */
static void normalize_abs(const char* cwd, const char* in, char* out){
 char parts[16][128]; int np=0;
 const char* srcs[2]={cwd,in};
 for(int s2=0;s2<2;s2++){
  if(s2==1&&in[0]=='/')np=0;              /* absolute path resets */
  const char* p=srcs[s2];
  while(*p){
   while(*p=='/')p++;
   if(!*p)break;
   char comp[128]; int n=0;
   while(*p&&*p!='/'&&n<127)comp[n++]=*p++;
   comp[n]=0;
   if(n==1&&comp[0]=='.')continue;
   if(n==2&&comp[0]=='.'&&comp[1]=='.'){ if(np>0)np--; continue; }
   if(np<16){ for(int k=0;k<=n;k++)parts[np][k]=comp[k]; np++; }
  }
 }
 int o=0; out[o++]='/';
 for(int i2=0;i2<np;i2++){
  if(i2)out[o++]='/';
  for(int k=0;parts[i2][k]&&o<120;k++)out[o++]=parts[i2][k];
 }
 out[o]=0;
}
static void resolve_into(proc_t* pr, const char* in, char* out){
 char g[128]; normalize_abs(pr->cwd, in, g);
 { /* o145: mount-ns binds - longest guest-prefix match wins,
      latest entry breaks ties (stacked mounts); a hit substitutes
      the stored VOLUME path directly and skips the root prefix. */
   lx_mnt_t* mt = lx_mnt_of(pr); int best = -1, bl = -1;
   for(int i = 0; i < mt->n; i++){
    const char* d = mt->dst[i]; int dl = 0; while(d[dl]) dl++;
    bool hit;
    if(dl == 1) hit = true;                       /* dst "/" matches everything */
    else { int k = 0; while(k < dl && g[k] == d[k]) k++; hit = (k == dl) && (g[dl] == 0 || g[dl] == '/'); }
    if(hit && dl >= bl){ best = i; bl = dl; }
   }
   if(best >= 0){
    const char* sp = mt->src[best]; int n = 0;
    while(sp[n] && n < 126){ out[n] = sp[n]; n++; }
    const char* rem = (bl == 1) ? g : g + bl;
    while(*rem && n < 126) out[n++] = *rem++;
    out[n] = 0; return;
   }
 }
 if(pr->lx_root[1] == 0){ int i = 0; while(g[i]){ out[i] = g[i]; i++; } out[i] = 0; return; }
 /* o83 chroot: guest-absolute g lives under the volume path lx_root */
 int n = 0; while(pr->lx_root[n] && n < 100){ out[n] = pr->lx_root[n]; n++; }
 int i = 0; while(g[i] && n < 126){ out[n++] = g[i++]; }
 out[n] = 0;
}
/* P1: dirfd-relative resolution for the *at family. Absolute paths and
 * AT_FDCWD take the usual cwd route; a VFS dir fd contributes its stored
 * path as the base directory. Other fd kinds have no path base. */
static bool lx_at_resolve(proc_t* pr, int dfd, const char* path, char* out){
 if(path[0] == '/' || dfd == -100){ resolve_into(pr, path, out); return true; }
 if(dfd < 0 || dfd > 1023 || pr->ep[dfd].kind != EP_VFS) return false;
 const char* base = vfs_fd_path(pr->ep[dfd].vfd);
 if(!base) return false;
 char joined[128]; int n = 0;
 while(base[n] && n < 120){ joined[n] = base[n]; n++; }
 if(n && joined[n - 1] != '/') joined[n++] = '/';
 int k = 0; while(path[k]){ if(n >= 120) return false; joined[n++] = path[k++]; }
 joined[n] = 0;
 normalize_abs("/", joined, out);
 return true;
}

/* o104hunt: path copy that can tell EFAULT (bad address) from ENAMETOOLONG
 * (user string over PATH_MAX, a single component over NAME_MAX 255, or a
 * string that cannot fit the caller's buffer). lx_copy_str collapses all
 * of these into failure -> EFAULT, which is how stat03's long paths and
 * symlink03's long linkpath got the wrong errno. Returns 0 or a negative
 * Linux errno. */
static int lx_copy_path(proc_t* pr, char* dst, u64 va, u32 cap){
 u32 len = 0, comp = 0;
 for(;;){
  if(len >= 4096) return -36;                       /* ENAMETOOLONG */
  if(!lx_range_ok(pr, va + len, 1) || lx_buf_denied(pr, va + len, 1, false)) return -14;   /* EFAULT */
  char c = *(const char*)(uptr)(va + len);
  if(c == 0) break;
  if(c == '/'){ if(comp > 255) return -36; comp = 0; }
  else { comp++; if(comp > 255) return -36; }
  if(len < cap - 1) dst[len] = c;
  len++;
 }
 if(len >= cap) return -36;
 dst[len] = 0;
 return 0;
}

/* o104hunt: big-buffer twins of normalize_abs/resolve_into/lx_at_resolve.
 * The stock trio caps paths at ~120 chars in three places (parts table,
 * output bound, join buffer); stat03's ELOOP path is ~520 chars and must
 * resolve for real so the ext2 walk can raise ELOOP itself. Only the stat
 * family uses the big path; every other caller keeps the 128-char form. */
/* o228: streaming wide normalizer. The parts-table form capped the
 * path at 64 segments x 255 and silently truncated at 1020; this one
 * walks both sources once, keeping only a stack of segment END
 * offsets (u16 x 2048 - a 4096-char path has at most 2048 segments),
 * so '..' pops in O(1) and nothing is silently dropped: a result
 * over PATH_MAX fails -36 (ENAMETOOLONG) instead. Returns 0 or -36.
 * out must have LX_PATH_BUF bytes. */
static int normalize_abs_wide(const char* cwd, const char* in, char* out){
 u16 segs[2048]; int nseg = 0; int olen = 0;
 const char* srcs[2] = { cwd, in };
 for(int s = 0; s < 2; s++){
  const char* p = srcs[s];
  if(!p) continue;
  if(s == 1 && p[0] == '/'){ nseg = 0; olen = 0; }
  while(*p){
   while(*p == '/') p++;
   if(!*p) break;
   const char* st = p;
   while(*p && *p != '/') p++;
   int len = (int)(p - st);
   if(len == 1 && st[0] == '.') continue;
   if(len == 2 && st[0] == '.' && st[1] == '.'){ if(nseg > 0){ nseg--; olen = nseg ? segs[nseg - 1] : 0; } continue; }
   if(olen + 1 + len > 4096) return -36;
   out[olen++] = '/';
   for(int i = 0; i < len; i++) out[olen++] = st[i];
   segs[nseg++] = (u16)olen;
  }
 }
 if(olen == 0){ out[0] = '/'; out[1] = 0; return 0; }
 out[olen] = 0;
 return 0;
}
static int normalize_abs_big(const char* cwd, const char* in, char* out){
 return normalize_abs_wide(cwd, in, out);   /* o228: was the 64-segment/1020-cap parts table */
}
static int resolve_into_big(proc_t* pr, const char* in, char* out){
 char g[LX_PATH_BUF];
 int nr = normalize_abs_big(pr->cwd, in, g);
 if(nr) return nr;
 { /* o145 mount-ns binds, mirrored from resolve_into; o228: caps raised to PATH_MAX */
   lx_mnt_t* mt = lx_mnt_of(pr); int best = -1, bl = -1;
   for(int i = 0; i < mt->n; i++){
    const char* d = mt->dst[i]; int dl = 0; while(d[dl]) dl++;
    bool hit;
    if(dl == 1) hit = true;
    else { int k = 0; while(k < dl && g[k] == d[k]) k++; hit = (k == dl) && (g[dl] == 0 || g[dl] == '/'); }
    if(hit && dl >= bl){ best = i; bl = dl; }
   }
   if(best >= 0){
    const char* sp = mt->src[best]; int n = 0;
    while(sp[n]){ if(n >= 4096) return -36; out[n] = sp[n]; n++; }
    const char* rem = (bl == 1) ? g : g + bl;
    while(*rem){ if(n >= 4096) return -36; out[n++] = *rem++; }
    out[n] = 0; return 0;
   }
 }
 if(pr->lx_root[1] == 0){ int i = 0; while(g[i]){ out[i] = g[i]; i++; } out[i] = 0; return 0; }
 int n = 0; while(pr->lx_root[n]){ if(n >= 4096) return -36; out[n] = pr->lx_root[n]; n++; }
 int i = 0; while(g[i]){ if(n >= 4096) return -36; out[n++] = g[i++]; }
 out[n] = 0; return 0;
}
/* o228: returns 0, -9 (bad dirfd) or -36 (joined path over PATH_MAX).
 * The join runs through the two-source streaming normalizer, which is
 * exactly join+normalize for a relative tail. */
/* o228b: canonicalize a VOLUME path - resolve every symlink component
 * (the ext2 walk follows them for file operations, but the LX layer also
 * keeps path STRINGS: pr->cwd above all. Linux getcwd reports the real
 * directory, so chdir through a symlink must land on the target's name -
 * getcwd03's whole point). Iterative prefix scan: the first prefix whose
 * final component is a symlink gets spliced with its target and the scan
 * restarts; when no component is a symlink the path is real, and a final
 * lexical pass collapses "." / ".." (sound then: every ".." follows a
 * verified real directory). Work buffers are pscratch slots 2/3; `in` may
 * alias slot 2 (self-copy is a no-op) and `out` may alias slot 1. */
static bool lx_canon_path(proc_t* pr, const char* in, char* out){
 char* cur = lx_pscratch(pr, 2);
 char* nxt = lx_pscratch(pr, 3);
 { u32 k = 0; while(in[k] && k < LX_PATH_BUF - 1){ cur[k] = in[k]; k++; } cur[k] = 0; }
 for(int depth = 0; depth < 40; depth++){
  u32 len = 0; while(cur[len]) len++;
  bool spliced = false;
  for(u32 i = 1; i <= len; i++){
   if(cur[i] != '/' && cur[i] != 0) continue;
   char save = cur[i]; cur[i] = 0;
   vfs_stat_t st; int src = vfs_stat_nofollow(cur, &st);
   bool islink = (src == 0 && (st.mode & 0170000u) == 0120000u);
   if(islink){
    char tb[1025]; u32 tn = 0;
    bool ok = fs_readlink(cur, tb, sizeof(tb) - 1, &tn);
    cur[i] = save;
    if(!ok) return false;
    tb[tn] = 0;
    const char* rest = cur + i;   /* "" or "/..." */
    u32 o = 0;
    if(tb[0] == '/'){
     for(u32 k = 0; tb[k] && o < LX_PATH_BUF - 1; k++) nxt[o++] = tb[k];
    } else {
     u32 j = i; while(j > 0 && cur[j - 1] != '/') j--;   /* j sits just past the prefix's last '/' */
     u32 dl = (j <= 1) ? 1 : j - 1;                      /* dirname chars ("/" for a root-level link) */
     for(u32 k = 0; k < dl && o < LX_PATH_BUF - 1; k++) nxt[o++] = cur[k];
     if(o == 0 || nxt[o - 1] != '/'){ if(o < LX_PATH_BUF - 1) nxt[o++] = '/'; }
     for(u32 k = 0; tb[k] && o < LX_PATH_BUF - 1; k++) nxt[o++] = tb[k];
    }
    for(u32 k = 0; rest[k] && o < LX_PATH_BUF - 1; k++) nxt[o++] = rest[k];
    nxt[o] = 0;
    if(o >= LX_PATH_BUF - 1) return false;
    char* tmp = cur; cur = nxt; nxt = tmp;
    spliced = true;
    break;
   }
   cur[i] = save;
   if(src != 0) return false;
  }
  if(spliced) continue;
  /* no symlink anywhere: lexical collapse of "." / ".." into out */
  u32 segs[2048]; u32 nseg = 0; u32 o = 0; out[o++] = '/';
  const char* p = cur;
  while(*p){
   while(*p == '/') p++;
   if(!*p) break;
   const char* st = p; while(*p && *p != '/') p++;
   u32 cl = (u32)(p - st);
   if(cl == 1 && st[0] == '.') continue;
   if(cl == 2 && st[0] == '.' && st[1] == '.'){ if(nseg){ nseg--; o = segs[nseg]; } continue; }
   if(nseg >= 2048) return false;
   segs[nseg++] = o;
   if(o > 1) out[o++] = '/';
   for(u32 k = 0; k < cl; k++){ if(o >= LX_PATH_BUF - 1) return false; out[o++] = st[k]; }
  }
  out[o] = 0;
  return true;
 }
 return false;
}

static int lx_at_resolve_big(proc_t* pr, int dfd, const char* path, char* out){
 if(path[0] == '/' || dfd == -100) return resolve_into_big(pr, path, out);
 if(dfd < 0 || dfd > 1023 || pr->ep[dfd].kind != EP_VFS) return -9;
 const char* base = vfs_fd_path(pr->ep[dfd].vfd);
 if(!base) return -9;
 return normalize_abs_big(base, path, out);
}

/* o104hunt: may this process create entries in the directory apath points
 * INTO (its parent)? Class selected by euid/egid against the parent's
 * owner, write AND search bits required (creating or removing a name
 * needs both on Linux). Root bypasses; an unstatable parent defers to
 * the operation's own error. Used by symlink creation (symlink03: EACCES
 * in a 0444 directory as nobody), unlink (unlink08: unwritable 0555 and
 * unsearchable 0666 directories) and mkdir (mkdir04: 0700 foreign dir). */
/* o104hunt: parse a guest "/proc/self/fd/<n>" path (musl's fchmod/fchown
 * fallback form) to its fd number, or -1 when the path is not exactly
 * that shape. */
static int lx_proc_fd_num(const char* path){
 const char* pre = "/proc/self/fd/";
 int i = 0; while(pre[i]){ if(path[i] != pre[i]) return -1; i++; }
 if(!path[i]) return -1;
 int n = 0;
 while(path[i]){ if(path[i] < '0' || path[i] > '9') return -1; n = n * 10 + (path[i] - '0'); i++; }
 return n;
}

/* o104hunt: every ancestor directory of apath must grant the caller
 * search (execute) permission in its class, or path resolution itself
 * fails EACCES on Linux (stat03's file inside a 0666 directory, process
 * running as the directory's owner). Unstatable or non-dir prefixes are
 * left to the main call's own error. */
/* o104hunt: CLOCK_REALTIME at tick resolution. The RTC only gives
 * whole seconds; anchor it to the tick clock once and interpolate, so
 * successive readings differ by at most the caller's own elapsed ticks
 * (was: exactly 1000 ms across a second boundary, nsec always 0). */
static u32 g_rt_magic;
static u64 g_rt_epoch_base, g_rt_mono_base;
/* o104hunt: nanoseconds on the monotonic base at the finest resolution
 * the platform offers - the HPET main counter when it drives the tick
 * (hpet_per10() != 0), else the 10 ms tick itself. */
static u64 lx_mono_ns(void){
 u64 pt = hpet_per10();
 if(pt){ u64 c = hpet_counter(); return (c / pt) * 10000000ULL + ((c % pt) * 10000000ULL) / pt; }
 return sched_ticks_count() * 10000000ULL;
}
static void lx_realtime_now(u64* sec, u64* nsec){
 if(g_rt_magic != 0x52544241){ g_rt_epoch_base = rtc_epoch_now(); g_rt_mono_base = lx_mono_ns(); g_rt_magic = 0x52544241; }
 u64 d = lx_mono_ns() - g_rt_mono_base;
 *sec = g_rt_epoch_base + d / 1000000000ULL;
 *nsec = d % 1000000000ULL;
}

/* o120perm: the caller's permission triplet (rwx, 4/2/1) on st, class
 * selected by uid/gid against the node's owner/group (owner class wins
 * even when it is the most restrictive, as on Linux; supplementary
 * groups do not exist in the guest group model). */
static u32 lx_class_bits_as(const vfs_stat_t* st, int uid, int gid){
 u32 m = st->mode & 0777;
 if(uid == (int)st->uid) return (m >> 6) & 7;
 if(gid == (int)st->gid) return (m >> 3) & 7;
 return m & 7;
}
static u32 lx_class_bits(proc_t* pr, const vfs_stat_t* st){
 return lx_class_bits_as(st, pr->lx_euid, pr->lx_egid);
}

static bool lx_ancestors_searchable_as(proc_t* pr, const char* apath, int uid, int gid){
 if(uid == 0) return true;
 char pre[1024];
 for(int i = 1; apath[i]; i++){
  if(apath[i] != '/') continue;
  int n = 0; while(n < i){ pre[n] = apath[n]; n++; } pre[n] = 0;
  vfs_stat_t st; if(vfs_stat(pre, &st) != 0) continue;
  if(!st.is_dir) continue;
  if(!(lx_class_bits_as(&st, uid, gid) & 1)) return false;
 }
 return true;
}
static bool lx_ancestors_searchable(proc_t* pr, const char* apath){
 return lx_ancestors_searchable_as(pr, apath, pr->lx_euid, pr->lx_egid);
}

/* o120perm: stat the directory that contains apath ("/" for a top-level
 * name). Returns false when the parent cannot be stated; callers treat
 * that as "defer to the operation's own error", like lx_parent_writable. */
static bool lx_parent_stat(proc_t* pr, const char* apath, vfs_stat_t* out){
 (void)pr;
 char par[1024]; int n = 0; while(apath[n] && n < 1020){ par[n] = apath[n]; n++; } par[n] = 0;
 int last = -1; for(int i = 0; par[i]; i++) if(par[i] == '/') last = i;
 if(last <= 0){ par[0] = '/'; par[1] = 0; } else par[last] = 0;
 return vfs_stat(par, out) == 0;
}

/* o120perm: BSD/Linux setgid-directory inheritance - a node created in
 * a setgid directory takes the directory's group, not the creator's
 * egid (mkdir02, creat08). Applied after the creator stamp so the
 * parent rule wins. */
static void lx_inherit_gid(proc_t* pr, const char* apath, bool follow){
 (void)pr;
 vfs_stat_t pst;
 if(!lx_parent_stat(pr, apath, &pst)) return;
 if(!(pst.mode & 02000)) return;   /* S_ISGID */
 vfs_chown(apath, follow, (u32)-1, pst.gid);
}

/* o120perm: is apath the live image of any Linux process (ETXTBSY)?
 * lx_path is refreshed by execve and inherited across fork (a fork
 * child still holds the image, as on Linux); zombies hold nothing. */
static bool lx_file_busy_exec(const char* apath){
 for(int i = 0; i < MAXPROCS; i++){
  proc_t* p = &procs[i];
  if(!p->used || !p->linux || p->lx_zombie || !p->lx_path[0]) continue;
  if(str_eq(p->lx_path, apath)) return true;
 }
 return false;
}

/* o120perm: chown with Linux caller rules + killpriv, shared by the
 * chown family (the fs layer itself stays credential-free):
 * - a non-root caller must own the file, may not change the uid, and
 *   may change the gid only to their own egid (the guest has no
 *   supplementary-group model); violations are EPERM;
 * - a successful chown of a non-directory clears the setuid bit, and
 *   the setgid bit too when the group-execute bit is set (chown02/03:
 *   mode 0106770 must land as 0100770, while 0102700 keeps setgid). */
static long lx_do_chown(proc_t* pr, const char* apath, bool follow, u32 uid, u32 gid){
 vfs_stat_t st;
 int src = follow ? vfs_stat(apath, &st) : vfs_stat_nofollow(apath, &st);
 if(src != 0) return -2;
 if(pr->lx_euid != 0){
  if(pr->lx_euid != (int)st.uid) return -1;   /* EPERM */
  if(uid != (u32)-1 && uid != (u32)pr->lx_euid) return -1;
  if(gid != (u32)-1 && gid != (u32)pr->lx_egid) return -1;
 }
 if(vfs_chown(apath, follow, uid, gid) != 0) return -2;
 if(fs_is_ext2() && !st.is_dir){
  u32 nmode = st.mode & 07777;
  u32 cleared = nmode & ~04000u;
  if(nmode & 0010) cleared &= ~02000u;   /* S_IXGRP gates the setgid clear */
  if(cleared != nmode) vfs_chmod(apath, cleared);
 }
 return 0;
}

static bool lx_parent_writable(proc_t* pr, const char* apath){
 if(pr->lx_euid == 0) return true;
 char par[1024]; int n = 0; while(apath[n] && n < 1020){ par[n] = apath[n]; n++; } par[n] = 0;
 int last = -1; for(int i = 0; par[i]; i++) if(par[i] == '/') last = i;
 if(last <= 0){ par[0] = '/'; par[1] = 0; } else par[last] = 0;
 vfs_stat_t st; if(vfs_stat(par, &st) != 0) return true;
 u32 m = st.mode & 0777;
 u32 bits = (pr->lx_euid == (int)st.uid) ? (m >> 6) : (pr->lx_egid == (int)st.gid) ? (m >> 3) : m;
 return (bits & 3) == 3;   /* w(2) + x(1) within the caller's class triplet */
}

static bool user_mem_ok(u64 va, u64 n){ return user_range_ok(va,n); }

static long sys_chmod(proc_t* pr, frame* f){
 char path[128];
 if(!copy_user_str(path,f->rdx,sizeof(path)))return -1;
 char apath[128]; resolve_into(pr,path,apath);
 return vfs_chmod(apath,(u32)f->rsi);
}
static long sys_getrandom(frame* f){
 /* Kernel CSPRNG (HMAC-DRBG, src/rng.c). Was a private xorshift64*
  * seeded from ticks ^ TSC ^ RTC seconds — predictable; the native
  * face now shares the one kernel DRBG with the LX face. The old
  * 4096 length cap is gone (served in chunks); native ABI otherwise
  * unchanged (bad range -> -1). */
 if(!user_range_ok(f->rdx,f->rsi))return -1;
 u8 kb[512];
 u8* o=(u8*)(uptr)f->rdx;
 u64 done=0;
 while(done<f->rsi){
  u64 chunk=f->rsi-done; if(chunk>sizeof(kb))chunk=sizeof(kb);
  rng_bytes(kb,(u32)chunk);
  for(u64 i=0;i<chunk;i++)o[done+i]=kb[i];
  done+=chunk;
 }
 return (long)f->rsi;
}
static long sys_fstat(proc_t* pr, frame* f){
 int fd=(int)f->rcx;
 if(fd<0||fd>1023||!user_mem_ok(f->rsi,24))return -1;   /* N3/G11: fd bound unified to the ep table capacity */
 ep_t* e=&pr->ep[fd];
 if(e->kind!=EP_VFS)return -1;
 vfs_stat_t st;
 if(vfs_fstat(e->vfd,&st)!=0)return -1;
 u64* o=(u64*)(uptr)f->rsi;
 o[0]=st.size; o[1]=st.is_dir?1:0; o[2]=st.mode;
 return 0;
}
/* Shared spawn path for syscall 31 (spawn2) and 34 (spawn3): reads the
   ELF from the caller's filesystem view, spawns it (with env when the
   caller supplied one), then applies cwd inheritance and the packed
   std-fd spec from rcx. */
static void spawn_with_fds(frame* f, proc_t* pr, u64 env_user_ptr){
   char envbuf[1024];
   const char* env=0;
   if(env_user_ptr){
    if(!copy_user_str(envbuf,env_user_ptr,sizeof(envbuf))){ f->rax=(u64)-1; return; }
    env=envbuf;
   }
   char path[128], args[192];
   if(!copy_user_str(path,f->rdx,sizeof(path))||!copy_user_str(args,f->rsi,sizeof(args))){ f->rax=(u64)-1; return; }
   char apath[128]; resolve_into(pr,path,apath);
   elf_src_t es; if(!elf_src_for_path(apath,&es)){ f->rax=(u64)-1; return; }
   int tid=spawn_src(&es,apath,args,env,false);
   if(tid<0){ f->rax=(u64)(long)tid; return; }
   proc_t* ch=proc_by_tid(tid);
   if(ch){
    int k=0; while(pr->cwd[k]&&k<(int)sizeof(ch->cwd)-1){ch->cwd[k]=pr->cwd[k];k++;} ch->cwd[k]=0;
    for(int s2=0;s2<3;s2++){
     int packed=(int)((f->rcx>>(s2*8))&0xFF);
     if(!packed)continue;               /* 0 = keep console default */
     int pfd=packed-1;
     if(pfd<0||pfd>31||!pr->ep[pfd].kind)continue;
     ep_t* ce=&ch->ep[s2];
     ce->kind=EP_EMPTY;                  /* console defaults hold no resource */
     *ce=pr->ep[pfd];
     if(ce->kind==EP_VFS){              /* vfs fds are global: dup one for the child so it owns an independent entry - the parent closing its own fd (ush does, right after spawn) must not break the child's endpoint */
      int nv=vfs_dup_fd(ce->vfd);
      if(nv>=0){ce->vfd=nv;ce->owned=1;}
      else ce->owned=0;
     }
     if(ce->kind==EP_PIPE_R)pipes[ce->pipe].readers++;
     if(ce->kind==EP_PIPE_W)pipes[ce->pipe].writers++;
     if(ce->kind==EP_PTYM)lx_ptys[ce->vfd].mrefs++;
     if(ce->kind==EP_PTYS)lx_ptys[ce->vfd].srefs++;
    }
   }
   f->rax=(u64)(long)tid;
   return;
}
/* Dev-platform N3: native socket calls (API 60-68). Native socket fds
   live in the same per-process ep table as file fds, tagged EP_SOCK_TCP /
   EP_SOCK_UDP with the net slot index in vfd, so ep_release (close, exit
   teardown) frees the slot with no extra bookkeeping. All blocking goes
   through the net.c per-connection API, whose wait loops are the N0 S4
   idiom (poll + sleep 1 tick, never holding net_rx_lock); the native
   layer only validates and ferries arguments. TCP slots (1..7) and UDP
   slots (4) are shared with LX processes and the browser by design. */
/* N3: chunked blocking TCP read. net.c's per-op waits hold net_busy
   for the whole wait, and every other op's lock deadline is 500 ticks -
   so a single wait must stay <= 300 ticks (the LX idiom) or a peer
   waiting for OUR next action deadlocks into lock-timeout -1s. Longer
   caller budgets are served by re-entering the wait in <=300-tick
   chunks (releasing net_busy between chunks); 0 (no data / FIN) and
   -1 (reset / persistent contention) are only reported once the
   caller's budget is spent. */
static int nv_tcp_read_wait(int slot, u8* buf, u32 cap, u32 budget){
 if(!budget) return net_tcp_conn_read(slot, buf, cap, 0);
 u64 dl=sched_ticks_count()+budget;
 int last=0;
 for(;;){
  u64 now=sched_ticks_count();
  u32 chunk=now>=dl?0:(u32)((dl-now)>300?300:(dl-now));
  int n=net_tcp_conn_read(slot, buf, cap, chunk);
  if(n>0) return n;
  last=n;
  if(chunk==0||now>=dl) return last;
  thread_sleep_ticks(1);
 }
}
/* o225: Linux receive semantics for LX inet sockets. net_tcp_read
 * reports a spent wait and a peer FIN with the same 0 (the o222
 * hang: a blocking recv returned a fake EOF after 3 s of silence),
 * and net.c's per-op waits must stay <= 300 ticks (net_busy
 * discipline, see nv_tcp_read_wait), so the syscall layer re-enters
 * the wait in chunks and tells FIN apart via net_tcp_conn_fin().
 * Blocking fds wait until data / FIN / reset / signal, or the
 * SO_RCVTIMEO deadline (-11 EAGAIN); a 0 is returned only for a
 * true EOF. Non-blocking fds (O_NONBLOCK or MSG_DONTWAIT) get one
 * zero-budget probe. Returns bytes > 0, 0 on EOF, negative errno. */
static long lx_tcp_recv_wait(proc_t* pr, ep_t* e, u8* buf, u32 cap, bool dontwait){
 bool nb = e->nb || dontwait;
 u32 tmo = net_tcp_conn_rcvtimeo(e->vfd);
 u64 dl = tmo ? sched_ticks_count() + tmo : 0;
 for(;;){
  u32 chunk = 300;
  if(!nb && tmo){
   u64 now = sched_ticks_count();
   if(now >= dl) return -11;
   if(dl - now < chunk) chunk = (u32)(dl - now);
  }
  int n = net_tcp_conn_read(e->vfd, buf, cap, nb ? 0 : chunk);
  if(n > 0) return n;
  if(n < 0) return nb ? -11 : -104;
  /* n == 0: peer FIN (true EOF) or a spent chunk */
  if(net_tcp_conn_fin(e->vfd)) return 0;
  if(nb) return -11;
  if(lx_eintr_pending(pr)) return -4;
  if(tmo && sched_ticks_count() >= dl) return -11;
  thread_sleep_ticks(1);
 }
}
/* o225: UDP twin of the above. net_udp_sock_recv's -1 is an
 * unambiguous timeout (UDP has no EOF), and a 0-length datagram is
 * a valid n == 0 return, so only the wait needs re-entering. */
static long lx_udp_recv_wait(proc_t* pr, ep_t* e, u8* buf, u32 cap, u32* sip, u16* sport, bool dontwait){
 bool nb = e->nb || dontwait;
 u32 tmo = net_udp_sock_rcvtimeo(e->vfd);
 u64 dl = tmo ? sched_ticks_count() + tmo : 0;
 for(;;){
  u32 chunk = 300;
  if(!nb && tmo){
   u64 now = sched_ticks_count();
   if(now >= dl) return -11;
   if(dl - now < chunk) chunk = (u32)(dl - now);
  }
  int n = net_udp_sock_recv(e->vfd, buf, cap, sip, sport, nb ? 0 : chunk);
  if(n >= 0) return n;
  if(nb) return -11;
  if(lx_eintr_pending(pr)) return -4;
  if(tmo && sched_ticks_count() >= dl) return -11;
  thread_sleep_ticks(1);
 }
}
static ep_t* nv_sock_ep(proc_t* pr, int fd, u8 kind){
 if(fd<0||fd>1023) return 0;
 ep_t* e=&pr->ep[fd];
 if(e->kind!=EP_SOCK_TCP&&e->kind!=EP_SOCK_UDP) return 0;
 if(kind&&e->kind!=kind) return 0;
 return e;
}

static void syscall_dispatch_body(frame* f);
/* N3: a native process's int 0x80 dispatch normally runs on the shared
   per-CPU RSP0 stack. A blocking in-kernel wait (net.c's accept/connect/
   read loops) parks the thread with thread_sleep_ticks, whose ring-0
   frame must replay IN PLACE on the stack it parked from - the shared
   RSP0 stack is overwritten by the next trap on that CPU, corrupting
   the parked frame (deterministic park-offstack + #GP on the first
   blocking native socket call; diag evidence in results/n3-sock-fail*).
   The LX path solved this with a per-process syscall stack (O44);
   native processes now get the same (nv_kstack, lx_sp slot pointed at
   its top). The body runs on that stack via this trampoline: the trap
   frame is copied to a reserved slot below the stack top first and
   copied back by the asm tail. The saved RSP and both frame pointers
   travel only in r12/r13/r14 (count in r15): callee-saved across the
   body and preserved by every trap frame, so a park/resume cycle
   inside the body cannot lose them to RSP0 reuse - a C local on the
   RSP0 stack could be overwritten while the thread is parked. */
static void nv_kstack_invoke(u64 top, frame* f){
 frame* nf=(frame*)((top-512)&~15ULL);
 *nf=*f;
 u64 newsp=(u64)nf-128;
 u64 cnt=(u64)(sizeof(frame)/8);
 void* fn=(void*)syscall_dispatch_body;
 extern void isr_epilogue(void);
 void* epi=(void*)isr_epilogue;
 __asm__ volatile(
  "cli\n\t"
  "movq %1, %%r13\n\t"
  "movq %2, %%r14\n\t"
  "movq %3, %%r15\n\t"
  "movq %4, %%rax\n\t"
  "movq %5, %%r12\n\t"
  "movq %0, %%rsp\n\t"
  "movq %%r13, %%rcx\n\t"
  "call *%%rax\n\t"
  "cli\n\t"
  "movq %%r13, %%rsi\n\t"
  "movq %%r14, %%rdi\n\t"
  "movq %%r15, %%rcx\n\t"
  "rep movsq\n\t"
  /* N3 fix: do NOT return through the C chain. The isr stub's epilogue
     pops the trap frame rsp-relative, and after a park the RSP0 slots
     holding this chain's return addresses have been overwritten by
     other (differently shaped) handler chains - unwinding through them
     eventually rets into the wild (the t2 wedge: ring-0 slide through
     user VA with IF=0). Jump straight into the stub epilogue with
     rsp = f - 32 (its addq $32 lands back on f); the kstack frames are
     simply abandoned, the next syscall rebuilds newsp from scratch.
     NOTE: epi must be loaded into r12 (a CALLEE-SAVED register - r10 is
     volatile and the body clobbers it; the first version died exactly
     there, jmp'ing into the kstack) BEFORE the stack switch - an
     "m" operand read after the switch would use a stale rsp base. */
  "movq %%r14, %%rsp\n\t"
  "subq $32, %%rsp\n\t"
  "jmp *%%r12\n\t"
  :
  : "m"(newsp), "m"(nf), "m"(f), "m"(cnt), "m"(fn), "m"(epi)
  : "memory","cc","rax","rcx","rdx","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15");
 __builtin_unreachable();
}
void syscall_dispatch(frame* f){
 proc_t* pr=proc_by_tid(sched_current_tid());
 if(pr&&!pr->linux&&(f->cs&3)==3){
  /* N5/D2: the trampoline stack is PER-THREAD now. The sched lx_sp
     slot holds each native thread's own syscall-stack top: the main
     thread's is the proc nv_kstack top (set in spawn_src - the same
     value this code used pre-N5, so single-thread behavior is
     unchanged), a created thread's is its own 64 KiB stack top (set
     by thread_create). Two threads of one proc no longer share a
     stack (N3 root cause 1). lx_sp == 0 (the spawn-time stack
     allocation failed) keeps the pre-N3 fallback: the body runs on
     RSP0. LX procs are excluded; their int 0x80 path is unchanged. */
  u64 top=sched_thread_lx_sp(sched_current_tid());
  if(top){ nv_kstack_invoke(top, f); return; }
 }
 syscall_dispatch_body(f);
}
/* N5/D3: whole-process exit for a NATIVE proc (syscall 0 from any
   thread, or the main thread's thread_exit): kill every OTHER thread
   of the proc first (they may be parked in futex waits, sleeps or
   net polls - sched_kill marks them zombie so the parent's wait and
   the teardown sweeps can collect them), then release the per-proc
   resources, then exit the caller's frame. Mirrors the LX exit_group
   shape minus the signal bookkeeping. On a single-thread proc the
   kill loop is a no-op and this reduces to exactly the pre-N5 exit
   path (proc_close_all + sched_exit_frame). Never returns. */
static void nv_proc_exit(frame* f, int code){
 proc_t* pr = proc_by_tid(sched_current_tid());
 int self = sched_current_tid();
 if(pr){
  for(int i = 0; i < LX_THR_MAX; i++){
   lxthr_t* s = &lx_thrs[i];
   if(s->used && s->pr == pr && s->tid != self && s->tid >= 0)
    sched_kill(s->tid, code);
  }
  proc_close_all(pr);
 }
 sched_exit_frame(f, code);   /* never returns */
}
#define NV_THR_STACK_BYTES (1024ULL * 1024)   /* N5/D5: kernel-allocated user stack for thread_create(stack_top=0) */
#define NV_THR_PER_PROC 16                    /* N5/D1: native-thread soft cap per process, main thread included (the shared 64-slot table stays the system ceiling) */
/* N5: number of lxthr slots a proc currently holds (main thread
   included) - backs the per-process native-thread soft cap (D1). */
static int nv_thr_count(proc_t* pr){
 int n = 0;
 for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr) n++;
 return n;
}
static void syscall_dispatch_body(frame* f){
 proc_t* pr=proc_by_tid(sched_current_tid());
 if(!pr){ f->rax=(u64)-1; return; }
 switch(f->rax){
  case 0: nv_proc_exit(f, (int)f->rcx);   /* exit(code in rcx): N5/D3 - from ANY thread of a native proc this is a whole-process exit (siblings killed first, then close-all, then exit frame); single-thread procs take the identical pre-N5 path inside nv_proc_exit. Never returns */
  case 1: {                             /* write(fd, buf, len) */
   int fd=(int)f->rcx;
   if(fd<0||fd>1023||!user_range_ok(f->rdx,f->rsi)){ f->rax=(u64)-1; return; }   /* N3/G11: fd bound = ep capacity */
   ep_t* e=&pr->ep[fd];
   if(e->kind==EP_TTY){
    tty_write_proc(pr,(const u8*)(uptr)f->rdx,f->rsi);
    f->rax=f->rsi;
    return;
   }
   if(e->kind==EP_VFS){ f->rax=(u64)vfs_write(e->vfd,(const void*)(uptr)f->rdx,f->rsi); return; }
   if(e->kind==EP_PIPE_W){ f->rax=(u64)pipe_write(&pipes[e->pipe],(const u8*)(uptr)f->rdx,f->rsi); return; }
   if(e->kind==EP_SOCK_TCP){ f->rax=net_tcp_conn_send(e->vfd,(const u8*)(uptr)f->rdx,(u32)f->rsi)?f->rsi:(u64)-1; return; }   /* N3: stream send (blocking, ACK-awaited in net.c) */
   if(e->kind==EP_SOCK_UDP){ u32 pip; u16 pport; if(!net_udp_sock_peer(e->vfd,&pip,&pport)){ f->rax=(u64)-1; return; } f->rax=net_udp_sock_send(e->vfd,pip,pport,(const u8*)(uptr)f->rdx,(u32)f->rsi)?f->rsi:(u64)-1; return; }   /* N3: datagram to the connect() peer */
   f->rax=(u64)-1;
   return;
  }
  case 2: {                             /* read_key (non-blocking) */
   longos_input_event_t e;
   if(!kbd_entitled(pr)){ f->rax=0; return; }   /* WM batch: not the keyboard owner - reads as empty */
   if(input_dev_keyboard_pop(&e)&&e.key.pressed)f->rax=key_ascii(e.key.code,e.key.modifiers);
   else f->rax=0;
   return;
  }
  case 3: f->rax=sched_ticks_count(); return;
  case 4: {                             /* open(path, flags) -> fd */
   char path[128];
   if(!copy_user_str(path,f->rdx,sizeof(path))){ f->rax=(u64)-1; return; }
   int flags=(int)f->rsi&0x643;         /* access mode + CREAT/TRUNC/APPEND only */
   char apath[128]; resolve_into(pr,path,apath);
   int vfd=vfs_open(apath,flags,0644);
   if(vfd<0){ f->rax=(u64)-1; return; }
   int ufd=ep_alloc(pr);
   if(ufd<0){ vfs_close(vfd); f->rax=(u64)-1; return; }
   pr->ep[ufd].kind=EP_VFS; pr->ep[ufd].vfd=vfd; pr->ep[ufd].owned=1;
   f->rax=(u64)ufd;
   return;
  }
  case 5: {                             /* read(fd, buf, len) */
   int fd=(int)f->rcx;
   if(fd<0||fd>1023||!user_range_ok(f->rdx,f->rsi)){ f->rax=(u64)-1; return; }   /* N3/G11: fd bound = ep capacity */
   ep_t* e=&pr->ep[fd];
   if(e->kind==EP_KBD){                 /* keyboard: up to len ascii codes */
    if(!kbd_entitled(pr)){ f->rax=0; return; }   /* WM batch: not the keyboard owner - reads as empty */
    u8* b=(u8*)(uptr)f->rdx; u64 n=0;
    longos_input_event_t ev;
    while(n<f->rsi&&input_dev_keyboard_pop(&ev)){
     if(!ev.key.pressed)continue;
     u64 a=key_ascii(ev.key.code,ev.key.modifiers);
     if(a)b[n++]=(u8)a;
    }
    f->rax=n;
    return;
   }
   if(e->kind==EP_VFS){ f->rax=(u64)vfs_read(e->vfd,(void*)(uptr)f->rdx,f->rsi); return; }
   if(e->kind==EP_PIPE_R){ f->rax=(u64)pipe_read(&pipes[e->pipe],(u8*)(uptr)f->rdx,f->rsi); return; }
   if(e->kind==EP_SOCK_TCP){ int n=nv_tcp_read_wait(e->vfd,(u8*)(uptr)f->rdx,(u32)f->rsi,300); f->rax=(u64)(long)n; return; }   /* N3: blocking stream read, 300-tick budget (LX idiom) in lock-safe chunks; n = bytes / 0 timeout-or-FIN / -1 reset */
   if(e->kind==EP_SOCK_UDP){ int n=net_udp_sock_recv(e->vfd,(u8*)(uptr)f->rdx,(u32)f->rsi,0,0,300); f->rax=(n<0)?0:(u64)n; return; }   /* N3: datagram read, same 300-tick wait; the net layer's -1 here is its timeout, reported as 0 like TCP */
   f->rax=(u64)-1;
   return;
  }
  case 6: {                             /* close(fd) */
   int fd=(int)f->rcx;
   if(fd<0||fd>1023||!pr->ep[fd].kind){ f->rax=(u64)-1; return; }   /* N3/G11: fd bound = ep capacity */
   ep_release(pr,fd);
   f->rax=0;
   return;
  }
  case 7: f->rax=(u64)pr->tid; return;  /* getpid */
  case 8: {                             /* sleep(ticks) */
   f->rax=0;
   sched_sleep_frame(f,f->rcx);         /* resumes via frame replay */
   return;
  }
  case 9: {                             /* yield */
   f->rax=0;
   sched_yield_frame(f);
   return;
  }
  case 10: {                            /* spawn(path, args) -> tid */
   char path[128], args[192];
   if(!copy_user_str(path,f->rdx,sizeof(path))||!copy_user_str(args,f->rsi,sizeof(args))){ f->rax=(u64)-1; return; }
   char apath[128]; resolve_into(pr,path,apath);
   elf_src_t es; if(!elf_src_for_path(apath,&es)){ f->rax=(u64)-1; return; }
   int tid=spawn_src(&es,apath,args,0,false);
   if(tid>=0){ proc_t* ch=proc_by_tid(tid); if(ch){ int k=0; while(pr->cwd[k]&&k<(int)sizeof(ch->cwd)-1){ch->cwd[k]=pr->cwd[k];k++;} ch->cwd[k]=0; } }
   f->rax=(u64)(long)tid;
   return;
  }
  case 11: {                            /* wait(tid): non-blocking collect */
   int tid=(int)f->rcx;
   u32 st=sched_state_of(tid);
   if(st==2){
    int code=0;
    if(proc_by_tid(tid)&&process_wait(tid,&code)==0){ f->rax=(u64)(long)code; return; }
    f->rax=(u64)-1; return;
   }
   if(st==1||st==3){ f->rax=(u64)-2; return; }   /* still running */
   f->rax=(u64)-1;
   return;
  }
  case 12: {                            /* stat(path, out{size,is_dir,mode}) */
   char path[128];
   if(!copy_user_str(path,f->rdx,sizeof(path))||!user_mem_ok(f->rsi,24)){ f->rax=(u64)-1; return; }
   char apath[128]; resolve_into(pr,path,apath);
   vfs_stat_t st;
   if(vfs_stat(apath,&st)!=0){ f->rax=(u64)-1; return; }
   u64* o=(u64*)(uptr)f->rsi;
   o[0]=st.size; o[1]=st.is_dir?1:0; o[2]=st.mode;
   f->rax=0;
   return;
  }
  case 13: case 14: case 15: {          /* mkdir / unlink / rmdir */
   char path[128];
   if(!copy_user_str(path,f->rdx,sizeof(path))){ f->rax=(u64)-1; return; }
   char apath[128]; resolve_into(pr,path,apath);
   int rc = f->rax==13 ? vfs_mkdir(apath,0755) : vfs_unlink(apath);
   f->rax=(u64)(long)rc;
   return;
  }
  case 16: {                            /* rename(old, new) */
   char a[128], b[128];
   if(!copy_user_str(a,f->rdx,sizeof(a))||!copy_user_str(b,f->rsi,sizeof(b))){ f->rax=(u64)-1; return; }
   char aa[128], bb[128]; resolve_into(pr,a,aa); resolve_into(pr,b,bb);
   f->rax=(u64)(long)vfs_rename(aa,bb);
   return;
  }
  case 17: {                            /* chdir(path) */
   char path[128];
   if(!copy_user_str(path,f->rdx,sizeof(path))){ f->rax=(u64)-1; return; }
   char apath[128]; resolve_into(pr,path,apath);
   vfs_stat_t st;
   if(vfs_stat(apath,&st)!=0||!st.is_dir){ f->rax=(u64)-1; return; }
   int k=0; while(apath[k]&&k<(int)sizeof(pr->cwd)-1){pr->cwd[k]=apath[k];k++;} pr->cwd[k]=0;
   f->rax=0;
   return;
  }
  case 18: {                            /* getcwd(buf, len) */
   if(!user_mem_ok(f->rdx,f->rsi)){ f->rax=(u64)-1; return; }
   u64 need=0; while(pr->cwd[need])need++;
   if(f->rsi<need+1){ f->rax=(u64)-1; return; }
   char* b=(char*)(uptr)f->rdx;
   for(u64 k=0;k<=need;k++)b[k]=pr->cwd[k];
   f->rax=need;
   return;
  }
  case 19: {                            /* kill(tid, sig): 0 probe, 9/15 terminate */
   int tid=(int)f->rcx; int sig=(int)f->rdx;
   if(sig==0){ u32 stt=sched_state_of(tid); f->rax=(stt>=1&&stt<=3)?0:(u64)-1; return; }
   if(sig!=9&&sig!=15){ f->rax=(u64)-1; return; }
   if(tid==pr->tid){
    proc_close_all(pr);
    sched_exit_frame(f,128+sig);         /* never returns */
   }
   f->rax=sched_kill(tid,128+sig)?0:(u64)-1;
   return;
  }
  case 20: {                            /* uname(buf): 5 strings x 32 */
   if(!user_mem_ok(f->rdx,160)){ f->rax=(u64)-1; return; }
   static const char* un[5]={ LONGOS_NAME, "alexos", LONGOS_VERSION, LONGOS_NAME " " LONGOS_VERSION " graphical", "x86_64" };
   char* b=(char*)(uptr)f->rdx;
   for(int s2=0;s2<5;s2++){ for(int k=0;k<32;k++)b[s2*32+k]=0; int k=0; while(un[s2][k]&&k<31){b[s2*32+k]=un[s2][k];k++;} }
   f->rax=0;
   return;
  }
  case 21: {                            /* time(out{u32 y,mo,d,h,mi,s}) */
   if(!user_mem_ok(f->rdx,24)){ f->rax=(u64)-1; return; }
   int y,mo,d,h,mi,se; rtc_read(&y,&mo,&d,&h,&mi,&se);
   u32* o=(u32*)(uptr)f->rdx;
   o[0]=(u32)y; o[1]=(u32)mo; o[2]=(u32)d; o[3]=(u32)h; o[4]=(u32)mi; o[5]=(u32)se;
   f->rax=0;
   return;
  }
  case 22: {                            /* sysinfo(out{u64 total, free, uptime, procs}) */
   if(!user_mem_ok(f->rdx,32)){ f->rax=(u64)-1; return; }
   u64* o=(u64*)(uptr)f->rdx;
   o[0]=pmm_total_pages()*4096ULL; o[1]=pmm_free_pages()*4096ULL; o[2]=sched_ticks_count();
   u64 np2=0; for(int k=0;k<MAXPROCS;k++)if(procs[k].used)np2++;
   o[3]=np2;
   f->rax=0;
   return;
  }
  case 23: {                            /* getdents(path=rdx, index=rcx, out=rsi{name[64],size,is_dir}) */
   char path[128];
   if(!copy_user_str(path,f->rdx,sizeof(path))||!user_mem_ok(f->rsi,80)){ f->rax=(u64)-1; return; }
   char apath[128]; resolve_into(pr,path,apath);
   char nm[64]; u64 sz=0; bool idir=false;
   if(!vfs_list(apath,(u32)f->rcx,nm,&sz,&idir,0,0)){ f->rax=(u64)-1; return; }
   char* b=(char*)(uptr)f->rsi;
   for(int k=0;k<64;k++)b[k]=0;
   int k=0; while(nm[k]&&k<63){b[k]=nm[k];k++;}
   u64* o=(u64*)(uptr)(f->rsi+64);
   o[0]=sz; o[1]=idir?1:0;
   f->rax=0;
   return;
  }
  case 33: {                            /* procinfo(index, out{tid,state,name[12],pad,switches}) */
   if(!user_mem_ok(f->rdx,32)){ f->rax=(u64)-1; return; }
   int want=(int)f->rcx, seen=0;
   for(int tid=0;tid<8;tid++){
    if(!sched_state_of(tid))continue;
    if(seen==want){
     char nm[12]; u32 st2=0; u64 sw=0;
     if(!sched_thread_info_tid(tid,nm,&st2,&sw)){ f->rax=(u64)-1; return; }
     u32* o=(u32*)(uptr)f->rdx; o[0]=(u32)tid; o[1]=st2;
     char* nb=(char*)(uptr)(f->rdx+8);
     for(int k=0;k<12;k++)nb[k]=nm[k];
     *(u64*)(uptr)(f->rdx+24)=sw;
     f->rax=0;
     return;
    }
    seen++;
   }
   f->rax=(u64)-1;
   return;
  }
  case 24: {                            /* lseek(fd, off, whence) */
   int fd=(int)f->rcx;
   if(fd<0||fd>1023||pr->ep[fd].kind!=EP_VFS){ f->rax=(u64)-1; return; }   /* N3/G11: fd bound = ep capacity */
   f->rax=(u64)vfs_lseek(pr->ep[fd].vfd,(long)f->rdx,(int)f->rsi);
   return;
  }
  case 30: {                            /* pipe(out{i32 r, i32 w}) */
   if(!user_mem_ok(f->rdx,8)){ f->rax=(u64)-1; return; }
   int pi=-1;
   for(int k=0;k<LX_NPIPE;k++)if(!pipes[k].used){pi=k;break;}
   if(pi<0){ f->rax=(u64)-1; return; }
   int rfd=ep_alloc(pr);
   if(rfd<0){ f->rax=(u64)-1; return; }
   pr->ep[rfd].kind=EP_PIPE_R; pr->ep[rfd].pipe=(u8)pi;
   int wfd=ep_alloc(pr);
   if(wfd<0){ pr->ep[rfd].kind=EP_EMPTY; f->rax=(u64)-1; return; }
   pr->ep[wfd].kind=EP_PIPE_W; pr->ep[wfd].pipe=(u8)pi;
   pipes[pi].used=true; pipes[pi].r=0; pipes[pi].w=0; pipes[pi].cnt=0; if(!pipes[pi].buf) pipes[pi].buf=(u8*)kmalloc(PIPE_CAP);
   pipes[pi].readers=1; pipes[pi].writers=1;
   int* o=(int*)(uptr)f->rdx;
   o[0]=rfd; o[1]=wfd;
   f->rax=0;
   return;
  }
  case 34: {                            /* spawn3: spawn2 + env block pointer in r8 */
   spawn_with_fds(f,pr,f->r8);
   return;
  }
  case 31: {                            /* spawn2(path, args, packed std fds in rcx: (fd+1) per byte, 0 = default) */
   spawn_with_fds(f,pr,0);
   return;
  }
  case 32: {                            /* dup2(old, new) */
   int o=(int)f->rcx, nw=(int)f->rdx;
   if(o<0||o>10||nw<0||nw>10||!pr->ep[o].kind){ f->rax=(u64)-1; return; }
   if(o==nw){ f->rax=(u64)nw; return; }
   if(pr->ep[nw].kind)ep_release(pr,nw);
   pr->ep[nw]=pr->ep[o];
   if(pr->ep[nw].kind==EP_VFS){
    int nv=vfs_dup_fd(pr->ep[nw].vfd);
    if(nv>=0){pr->ep[nw].vfd=nv;pr->ep[nw].owned=1;}
    else pr->ep[nw].owned=0;
   }
   if(pr->ep[nw].kind==EP_PIPE_R)pipes[pr->ep[nw].pipe].readers++;
   if(pr->ep[nw].kind==EP_PIPE_W)pipes[pr->ep[nw].pipe].writers++;
   f->rax=(u64)nw;
   return;
  }
  case 40: {                            /* gui_open(req{title[28],x,y,w,h}) -> handle */
   if(!user_mem_ok(f->rdx,48)){ f->rax=(u64)-1; return; }
   const u8* rq=(const u8*)(uptr)f->rdx;
   char title[28];
   for(int k=0;k<28;k++)title[k]=(char)rq[k];
   title[27]=0;
   u32 gx=*(const u32*)(uptr)(f->rdx+28), gy=*(const u32*)(uptr)(f->rdx+32);
   u32 gw=*(const u32*)(uptr)(f->rdx+36), gh=*(const u32*)(uptr)(f->rdx+40);
   if(gw<120)gw=120; if(gw>1000)gw=1000;
   if(gh<80)gh=80; if(gh>560)gh=560;
   {extern u64 console_width(void);extern u64 console_height(void);
    u32 sw=(u32)console_width(),sh=(u32)console_height();
    u32 maxx=sw>gw?sw-gw:0, maxy=sh>gh?sh-gh:0; /* was hard-coded 1280x800 */
    if(gx>maxx)gx=maxx; if(gy<28)gy=28; if(gy>maxy)gy=maxy;}
   int hd=wm_gui_open(pr->tid,title,(int)gx,(int)gy,(int)gw,(int)gh);
   f->rax=(u64)(long)hd;
   return;
  }
  case 41: {                            /* gui_rect(win, req{x,y,w,h,color}) */
   int hd=(int)f->rcx;
   if(!wm_gui_owned(pr->tid,hd)||!user_mem_ok(f->rdx,20)){ f->rax=(u64)-1; return; }
   int gx,gy,gw,gh; bool vis=false;
   if(!wm_gui_geom(hd,&gx,&gy,&gw,&gh,&vis)){ f->rax=(u64)-1; return; }
   if(!vis){ f->rax=0; return; }         /* minimized: drop the draw */
   const u32* rq=(const u32*)(uptr)f->rdx;
   int rx=(int)rq[0], ry=(int)rq[1], rw=(int)rq[2], rh=(int)rq[3];
   int cw=gw, ch=gh-24;
   if(rx<0){rw+=rx;rx=0;} if(ry<0){rh+=ry;ry=0;}
   if(rx>=cw||ry>=ch||rw<=0||rh<=0){ f->rax=0; return; }
   if(rx+rw>cw)rw=cw-rx; if(ry+rh>ch)rh=ch-ry;
   console_fill_rect((u64)(gx+rx),(u64)(gy+24+ry),(u64)rw,(u64)rh,rq[4]);
   f->rax=0;
   return;
  }
  case 42: {                            /* gui_text(win, req{x,y,color,s[48]}) */
   int hd=(int)f->rcx;
   if(!wm_gui_owned(pr->tid,hd)||!user_mem_ok(f->rdx,60)){ f->rax=(u64)-1; return; }
   int gx,gy,gw,gh; bool vis=false;
   if(!wm_gui_geom(hd,&gx,&gy,&gw,&gh,&vis)){ f->rax=(u64)-1; return; }
   if(!vis){ f->rax=0; return; }
   const u32* rq=(const u32*)(uptr)f->rdx;
   char txt[48];
   const char* sp=(const char*)(uptr)(f->rdx+12);
   for(int k=0;k<47;k++){ txt[k]=sp[k]; if(!sp[k])break; }
   txt[47]=0;
   int tx=(int)rq[0], ty=(int)rq[1];
   int cw=gw, ch=gh-24;
   if(tx<0||ty<0||tx>=cw||ty>=ch){ f->rax=0; return; }
   int maxch=(cw-tx)/8, len=0; while(txt[len])len++;
   if(len>maxch)txt[maxch]=0;
   console_text((u64)(gx+tx),(u64)(gy+24+ty),txt,rq[2]);
   f->rax=0;
   return;
  }
  case 43: {                            /* gui_event(win, out{type,x,y}) -> type or -1 */
   int hd=(int)f->rcx;
   if(!wm_gui_owned(pr->tid,hd)||!user_mem_ok(f->rdx,12)){ f->rax=(u64)-1; return; }
   input_dev_gui_pump();   /* N4: same parked-pump rule as 84 -- a legacy GUI app under run only ever sees clicks if its poll pumps input (delivery was the design intent; semantics of 43 unchanged) */
   u32 ty=0, ex=0, ey=0;
   int r=wm_gui_event(hd,&ty,&ex,&ey);
   u32* o=(u32*)(uptr)f->rdx;
   o[0]=ty; o[1]=ex; o[2]=ey;
   f->rax=(u64)(long)r;
   return;
  }
  case 44: {                            /* gui_close(win) */
   wm_gui_close(pr->tid,(int)f->rcx);
   f->rax=0;
   return;
  }
  case 45: {                            /* http_get(url=rdx, out=rsi, cap=rcx) -> body bytes or -1 */
   char url[256];
   if(!copy_user_str(url, f->rdx, sizeof(url))){ f->rax = (u64)-1; return; }
   if(f->rcx > 16384 || !user_range_ok(f->rsi, f->rcx)){ f->rax = (u64)-1; return; }
   static char hbuf[16384];
   long n = net_http_get(url, hbuf, f->rcx);
   if(n <= 0){ f->rax = (u64)-1; return; }
   proc_write_bytes(pr, f->rsi, hbuf, (u64)n);
   f->rax = (u64)n;
   return;
  }
  case 25: f->rax=(u64)sys_chmod(pr,f); return;   /* chmod(path, mode) */
  case 26: f->rax=(u64)sys_getrandom(f); return;   /* getrandom(buf, len) */
  case 27: f->rax=(u64)sys_fstat(pr,f); return;    /* fstat(fd, out{size,is_dir,mode}) */
  case 28: {                            /* api_query(type in rcx): type 0 -> (ALEXOS_API_LEVEL<<32)|feature bits; other types -1. Frozen at API 1.0 (N1); bits lit by N2-N6, see version.h */
   if(f->rcx!=0){ f->rax=(u64)-1; return; }
   f->rax=((u64)ALEXOS_API_LEVEL<<32)|(u64)ALEXOS_FEATURE_BITS;
   return;
  }
  case 46: {                            /* mmap(hint rcx ignored, len rdx, prot rsi) -> VA or -1. N2: anonymous private, eager (frames allocated + mapped at call time, zero-filled); kernel picks the VA in the native arena */
   u64 len = (f->rdx + 4095) & ~0xFFFULL; int prot = (int)f->rsi & 7;
   if(!f->rdx || !len || len > NV_MAX_MAP || pr->nv_nmap >= NV_NREG){ f->rax = (u64)-1; return; }
   if(len / 4096 + len / 4096 / 512 + 8 > pmm_free_pages()){ f->rax = (u64)-1; return; }
   u64 va = nv_va_alloc(pr, len);
   if(!va){ f->rax = (u64)-1; return; }
   u64 done = 0; bool ok = true;
   for(u64 pg = va; pg < va + len; pg += 4096){
    u64 fr = proc_new_frame(pr);
    if(!fr){ ok = false; break; }
    if(!map_user_prot(pr, pg, fr, (prot & 2) != 0)){ nv_reg_drop(pr, fr); pmm_free_frames(fr, 1); ok = false; break; }
    if(prot == 0){ u64 lf = spin_lock(&lx_map_lock); u64* pte = lx_pte_of(pr, pg); if(pte) *pte = (*pte & ~1ULL & ~2ULL) | 0x200ULL; spin_unlock(&lx_map_lock, lf); __asm__ volatile("invlpg (%0)"::"r"(pg):"memory"); }
    done++;
   }
   if(!ok){ for(u64 pg = va + done * 4096ULL; pg > va; ){ pg -= 4096; nv_unmap_free_page(pr, pg); } nv_va_free(pr, va, len); f->rax = (u64)-1; return; }
   int ri = pr->nv_nmap++; pr->nv_map_va[ri] = va; pr->nv_map_len[ri] = len; pr->nv_map_prot[ri] = (u8)prot;
   f->rax = va; return;
  }
  case 47: {                            /* munmap(addr rcx, len rdx) -> 0/-1. Range must overlap a native mmap record; partial unmaps trim/split records (LX VMA idiom); pages are unmapped and their frames freed at once */
   u64 ua = f->rcx & ~0xFFFULL; u64 len = (f->rdx + 4095) & ~0xFFFULL;
   if(!f->rdx || !len || (f->rcx & 0xFFFULL) || ua < NV_ARENA_BASE || ua >= pr->nv_map_next){ f->rax = (u64)-1; return; }
   if(ua + len > pr->nv_map_next) len = pr->nv_map_next - ua;   /* nothing can be mapped at/past the bump frontier */
   for(int i = 0; i < pr->nv_nmap; i++) if(pr->nv_map_prot[i] == 0xFF && pr->nv_map_va[i] < ua + len && ua < pr->nv_map_va[i] + pr->nv_map_len[i]){ f->rax = (u64)-1; return; }   /* N6/D6: the interpreter sentinel record is untouchable */
   bool any = false;
   for(int i = 0; i < pr->nv_nmap; i++) if(pr->nv_map_va[i] < ua + len && ua < pr->nv_map_va[i] + pr->nv_map_len[i]) any = true;
   if(!any){ f->rax = (u64)-1; return; }
   int need = 0;
   for(int i = 0; i < pr->nv_nmap; i++){ u64 va2 = pr->nv_map_va[i], vl = pr->nv_map_len[i]; if(va2 < ua && va2 + vl > ua + len) need++; }
   if(pr->nv_nmap + need > NV_NREG){ f->rax = (u64)-1; return; }
   for(u64 pg = ua + len; pg > ua; ){ pg -= 4096; nv_unmap_free_page(pr, pg); }   /* reverse order: bump-allocated frames sit at the registry tail, so nv_reg_drop stays near O(1) per page */
   for(int i = 0; i < pr->nv_nmap;){
    u64 va2 = pr->nv_map_va[i], vl = pr->nv_map_len[i];
    if(va2 >= ua && va2 + vl <= ua + len){ pr->nv_nmap--; pr->nv_map_va[i] = pr->nv_map_va[pr->nv_nmap]; pr->nv_map_len[i] = pr->nv_map_len[pr->nv_nmap]; pr->nv_map_prot[i] = pr->nv_map_prot[pr->nv_nmap]; continue; }
    if(va2 < ua && va2 + vl > ua && va2 + vl <= ua + len){ pr->nv_map_len[i] = ua - va2; i++; continue; }
    if(va2 >= ua && va2 < ua + len && va2 + vl > ua + len){ pr->nv_map_len[i] = (va2 + vl) - (ua + len); pr->nv_map_va[i] = ua + len; i++; continue; }
    if(va2 < ua && va2 + vl > ua + len){ int j = pr->nv_nmap++; pr->nv_map_va[j] = ua + len; pr->nv_map_len[j] = (va2 + vl) - (ua + len); pr->nv_map_prot[j] = pr->nv_map_prot[i]; pr->nv_map_len[i] = ua - va2; i++; continue; }
    i++;
   }
   nv_va_free(pr, ua, len);
   f->rax = 0; return;
  }
  case 48: {                            /* mprotect(addr rcx, len rdx, prot rsi) -> 0/-1. Every page of the range must lie inside a native mmap record (unrecorded -> -1, nothing changed) */
   u64 ua = f->rcx & ~0xFFFULL; u64 len = (f->rdx + 4095) & ~0xFFFULL; int prot = (int)f->rsi & 7;
   if(!f->rdx || !len || (f->rcx & 0xFFFULL) || ua < NV_ARENA_BASE || ua + len > NV_ARENA_END || ua + len < ua){ f->rax = (u64)-1; return; }
   for(int i = 0; i < pr->nv_nmap; i++) if(pr->nv_map_prot[i] == 0xFF && pr->nv_map_va[i] < ua + len && ua < pr->nv_map_va[i] + pr->nv_map_len[i]){ f->rax = (u64)-1; return; }   /* N6/D6: the interpreter sentinel record is untouchable (checked before any split can reach it) */
   for(u64 pg = ua; pg < ua + len; pg += 4096){
    bool cov = false;
    for(int i = 0; i < pr->nv_nmap; i++) if(pg >= pr->nv_map_va[i] && pg < pr->nv_map_va[i] + pr->nv_map_len[i]) cov = true;
    if(!cov){ f->rax = (u64)-1; return; }
   }
   nv_rec_split(pr, ua); nv_rec_split(pr, ua + len);
   for(int i = 0; i < pr->nv_nmap; i++) if(pr->nv_map_va[i] >= ua && pr->nv_map_va[i] < ua + len) pr->nv_map_prot[i] = (u8)prot;
   u64 lf = spin_lock(&lx_map_lock);
   for(u64 pg = ua; pg < ua + len; pg += 4096){
    u64* pte = lx_pte_of(pr, pg); if(!pte) continue;
    u64 e = *pte;
    if(prot == 0){ if(e & 1ULL) *pte = (e & ~1ULL & ~2ULL) | 0x200ULL; }
    else if(e & 1ULL) *pte = (e & ~2ULL) | ((prot & 2) ? 2ULL : 0ULL);
    else if(e & 0x200ULL) *pte = (e & ~0x200ULL & ~2ULL) | 1ULL | ((prot & 2) ? 2ULL : 0ULL);
    __asm__ volatile("invlpg (%0)"::"r"(pg):"memory");
   }
   spin_unlock(&lx_map_lock, lf);
   f->rax = 0; return;
  }
  case 50: {                            /* thread_create(fn rcx, stack_top rdx, arg rsi, tls r8) -> tid handle / -11 (table full or per-proc cap) / -12 (alloc or frame failure) / -1 (bad fn or stack top). N5/D1/D2/D5: the new thread shares pr (page tables, fd table, windows), is recorded in lx_thrs via lx_thr_claim, owns a 64 KiB syscall stack (the clone pattern), and starts at fn(arg) on the given stack top - or on a kernel-mapped 1 MiB stack when stack_top == 0 (recorded in the slot, never in the nv_map records, so user munmap cannot tear it). fn must NOT return; a thread ends via thread_exit(51). */
   u64 fn = f->rcx, stop = f->rdx, arg = f->rsi, tls = f->r8;
   if(!fn || !user_range_ok(fn, 1)){ f->rax = (u64)-1; return; }
   if(stop && !user_range_ok(stop - 1, 1)){ f->rax = (u64)-1; return; }
   if(nv_thr_count(pr) >= NV_THR_PER_PROC){ f->rax = (u64)-11; return; }
   lxthr_t* slot = lx_thr_claim(pr, -1);
   if(!slot){ f->rax = (u64)-11; return; }
   void* ks = kmalloc(LX_KSTACK_BYTES);
   if(!ks){ slot->used = false; f->rax = (u64)-12; return; }
   u64 kbase = 0;
   if(!stop){
    kbase = nv_va_alloc(pr, NV_THR_STACK_BYTES);
    bool ok = kbase != 0; u64 done = 0;
    for(u64 pg = kbase; ok && pg < kbase + NV_THR_STACK_BYTES; pg += 4096){
     u64 fr = proc_new_frame(pr);
     if(!fr){ ok = false; break; }
     if(!map_user_prot(pr, pg, fr, true)){ nv_reg_drop(pr, fr); pmm_free_frames(fr, 1); ok = false; break; }
     done++;
    }
    if(!ok){
     if(kbase){ for(u64 pg = kbase + done * 4096ULL; pg > kbase; ){ pg -= 4096; nv_unmap_free_page(pr, pg); } nv_va_free(pr, kbase, NV_THR_STACK_BYTES); }
     kfree(ks); slot->used = false; f->rax = (u64)-12; return;
    }
    stop = kbase + NV_THR_STACK_BYTES;
   }
   u64 uf[22]; for(int i = 0; i < 22; i++) uf[i] = 0;
   uf[17] = fn; uf[18] = 0x1B; uf[19] = 0x202; uf[20] = stop & ~15ULL; uf[21] = 0x23; uf[8] = arg;   /* D5: frame built from zero - rip=fn, cs, rflags(IF), rsp=stack top 16-aligned, ss, rdi=arg (SysV fn(arg)) */
   void* t = thread_create_frame("nvthr", uf, pr->pml4);
   if(!t){
    if(kbase){ slot->nv_stack_base = kbase; slot->nv_stack_len = NV_THR_STACK_BYTES; nv_thr_stack_release(pr, slot); }
    kfree(ks); slot->used = false; f->rax = (u64)-12; return;
   }
   int ntid = thread_index(t);
   slot->tid = ntid; slot->kstack = ks; slot->fs = tls;
   slot->nv_stack_base = kbase; slot->nv_stack_len = kbase ? NV_THR_STACK_BYTES : 0;
   sched_set_lx_sp(ntid, (u64)(uptr)ks + LX_KSTACK_BYTES);
   sched_thread_release(ntid);
   f->rax = (u64)ntid; return;
  }
  case 51: {                            /* thread_exit(code rcx) (N5/D3): a CREATED thread records its code in its lxthr slot (nv_exit/nv_exited) and exits ONLY its own frame - no per-proc resource (fds, windows, page tables) is touched, so siblings and the main thread keep running with the process fully usable. The slot, the 64 KiB syscall stack and the kernel-mapped user stack are reclaimed by thread_join(52) or, if never joined, by the process teardown sweeps. The MAIN thread has no separation from the process: its thread_exit IS the process exit (the case 0 path), as is a thread_exit from a thread whose slot claim failed at spawn. */
   lxthr_t* lt = lx_cur_thr();
   if(!lt || lt->tid == pr->tid) nv_proc_exit(f, (int)f->rcx);   /* never returns */
   lt->nv_exit = (int)f->rcx; lt->nv_exited = true;
   sched_exit_frame(f, (int)f->rcx);   /* never returns */
  }
  case 52: {                            /* thread_join(handle rcx, out_code rdx) -> 0/-1 (N5/D3): block until the created thread exits, then RECLAIM it (collect the sched thread, free its syscall stack, unmap its kernel-allocated user stack, clear the slot) and store its thread_exit code at *out_code when non-null. Joining the main thread, self, an unknown handle, or an already-claimed handle returns -1 (the main thread is reaped by the parent's wait(11), never by join - that split is the frozen contract). Blocking follows the system-wide poll paradigm; there is no join timeout in v1 (a 1 h watchdog only guards against kernel-side loss, cf. process_wait). */
   int h = (int)f->rcx;
   lxthr_t* lt = 0;
   for(int i = 0; i < LX_THR_MAX; i++)
    if(lx_thrs[i].used && lx_thrs[i].pr == pr && lx_thrs[i].tid == h){ lt = &lx_thrs[i]; break; }
   if(!lt || h == pr->tid || h == sched_current_tid() || lt->nv_join_claimed){ f->rax = (u64)-1; return; }
   if(f->rdx && !user_range_ok(f->rdx, 8)){ f->rax = (u64)-1; return; }
   lt->nv_join_claimed = true;
   u64 start = sched_ticks_count();
   for(;;){
    int st = sched_state_of(h);
    if(st == 2) break;                 /* exited or killed: collect below */
    if(st == 0){ f->rax = (u64)-1; return; }   /* sched slot vanished under a live lxthr slot - cannot happen; bail rather than hang */
    net_poll();
    thread_sleep_ticks(1);
    if(sched_ticks_count() - start > 360000){ f->rax = (u64)-1; return; }
   }
   int sc = 0; sched_collect(h, &sc);
   int code = lt->nv_exited ? lt->nv_exit : sc;
   if(f->rdx) *(u64*)(uptr)f->rdx = (u64)(long)code;
   if(lt->kstack){ kfree(lt->kstack); lt->kstack = 0; }
   nv_thr_stack_release(pr, lt);
   lt->used = false;
   f->rax = 0; return;
  }
  case 53: {                            /* futex(uaddr rcx, op rdx, req rsi) (N5/D4): req = {u32 val; u32 pad; u64 timeout_ticks; u64 nwake}. op 0 = WAIT: while *uaddr == val, sleep in the shared futex queue until woken or the deadline passes; returns 0 (woken / word changed - both are just "re-check the word"), -11 (word != val at entry), -110 (deadline reached with the word unchanged). op 1 = WAKE: wake up to req.nwake waiters on uaddr and return the number actually woken. The queue (lx_futex_tab: 64 slots keyed by the word's physical address, generation + wake-credit accounting from o120) and the wake machinery are SHARED with the LX futex; the native side differs only in having no signal interruption (no EINTR). Contract: spurious wakeups are legal - the WORD is the only truth; a waiter must re-check it in a loop, and a waker must store the new word BEFORE waking. timeout (u64)-1 waits forever, 0 checks once. v1 takes no table lock: native syscalls run serialized per thread stack and the LX side follows the same discipline on its own paths. */
   if(!user_range_ok(f->rcx, 4) || !user_range_ok(f->rsi, 24)){ f->rax = (u64)-1; return; }
   u32* ua = (u32*)(uptr)f->rcx;
   u64* req = (u64*)(uptr)f->rsi;
   u32 val = (u32)req[0];
   if(f->rdx == 1){ f->rax = (u64)lx_futex_do_wake(pr, (u64)ua, (int)req[2]); return; }
   if(f->rdx != 0){ f->rax = (u64)-1; return; }
   if(*ua != val){ f->rax = (u64)-11; return; }
   u64 timeout = req[1];
   if(timeout == 0){ f->rax = 0; return; }   /* check-once with the word still == val: report a (legal, spurious) wake */
   /* Mirror of the LX FUTEX_WAIT body (o120), minus the EINTR exit:
      register in the shared slot (keyed by the word's physical
      address via lx_futex_key), then poll once a tick - the loop
      ends when the word changes, when a WAKE's generation bump
      leaves us a credit to consume, or when the deadline passes. */
   u64 dl = (timeout == (u64)-1) ? (u64)-1 : sched_ticks_count() + timeout;
   int fsi = lx_futex_slot(lx_futex_key(pr, (u64)ua), true);
   u32 fsnap = fsi >= 0 ? lx_futex_tab[fsi].gen : 0;
   if(fsi >= 0) lx_futex_tab[fsi].waiters++;
   int rc = 0;
   while(*ua == val){
    if(fsi >= 0 && lx_futex_tab[fsi].gen != fsnap){
     if(lx_futex_tab[fsi].credit > 0){ lx_futex_tab[fsi].credit--; break; }
     fsnap = lx_futex_tab[fsi].gen;
    }
    if(sched_ticks_count() >= dl){ rc = -110; break; }
    net_poll();
    thread_sleep_ticks(1);
   }
   if(fsi >= 0) lx_futex_tab[fsi].waiters--;
   f->rax = (u64)(long)rc; return;
  }
  case 54: {                            /* set_tls(ptr rcx) -> 0/-1 (N5/D5): set the CURRENT thread's fs base. Recorded in its lxthr slot, so lx_switch_fs restores it on every switch-in; also applied at once here (the arch_prctl pattern) */
   lxthr_t* lt = lx_cur_thr();
   if(!lt){ f->rax = (u64)-1; return; }
   lt->fs = f->rcx; lx_set_fs(f->rcx);
   f->rax = 0; return;
  }
  case 56: f->rax = sched_ticks_count() * 10; return;   /* clock_ms (N5/D6): monotonic milliseconds - the tick is 10 ms and tick_count never moves backwards (o125 max-only resync in sched.c) */
  case 60: {                            /* sock_socket(type rcx: 1=TCP, 2=UDP) -> fd or -1 */
   int slot; u8 kind;
   if(f->rcx==1){ slot=net_tcp_slot_alloc(); kind=EP_SOCK_TCP; }
   else if(f->rcx==2){ slot=net_udp_sock_alloc(); kind=EP_SOCK_UDP; }
   else { f->rax=(u64)-1; return; }
   if(slot<0){ f->rax=(u64)-1; return; }
   int fd=ep_alloc(pr);
   if(fd<0){ if(kind==EP_SOCK_TCP)net_tcp_slot_free(slot); else net_udp_sock_free(slot); f->rax=(u64)-1; return; }
   pr->ep[fd].kind=kind; pr->ep[fd].vfd=slot; pr->ep[fd].owned=1;
   f->rax=(u64)fd; return;
  }
  case 61: {                            /* sock_connect(fd rcx, ip rdx, port rsi) -> 0/-1. TCP: blocking connect; UDP: record the peer for write/sendto defaults */
   ep_t* e=nv_sock_ep(pr,(int)f->rcx,0);
   if(!e){ f->rax=(u64)-1; return; }
   if(e->kind==EP_SOCK_UDP){ net_udp_sock_set_peer(e->vfd,(u32)f->rdx,(u16)f->rsi); f->rax=0; return; }
   f->rax=net_tcp_conn_connect(e->vfd,(u32)f->rdx,(u16)f->rsi)?0:(u64)-1; return;
  }
  case 62: {                            /* sock_bind(fd rcx, port rdx) -> 0/-1 (UDP port 0 auto-assigns an ephemeral port in net.c; TCP port 0 stays unbound) */
   ep_t* e=nv_sock_ep(pr,(int)f->rcx,0);
   if(!e){ f->rax=(u64)-1; return; }
   if(e->kind==EP_SOCK_UDP){ f->rax=(net_udp_sock_bind(e->vfd,(u16)f->rdx)==0)?0:(u64)-1; return; }
   f->rax=net_tcp_slot_bind(e->vfd,(u16)f->rdx)?0:(u64)-1; return;
  }
  case 63: {                            /* sock_listen(fd rcx) -> 0/-1 (TCP only, after bind) */
   ep_t* e=nv_sock_ep(pr,(int)f->rcx,EP_SOCK_TCP);
   if(!e){ f->rax=(u64)-1; return; }
   f->rax=net_tcp_slot_listen(e->vfd)?0:(u64)-1; return;
  }
  case 64: {                            /* sock_accept(fd rcx, timeout_ticks rdx) -> new fd or -1 (timeout included; 0 = single poll) */
   ep_t* e=nv_sock_ep(pr,(int)f->rcx,EP_SOCK_TCP);
   if(!e){ f->rax=(u64)-1; return; }
   int slot=net_tcp_slot_accept(e->vfd,(u32)f->rdx);
   if(slot<0){ f->rax=(u64)-1; return; }
   int fd=ep_alloc(pr);
   if(fd<0){ net_tcp_slot_free(slot); f->rax=(u64)-1; return; }
   pr->ep[fd].kind=EP_SOCK_TCP; pr->ep[fd].vfd=slot; pr->ep[fd].owned=1;
   f->rax=(u64)fd; return;
  }
  case 65: {                            /* sock_sendto(fd rcx, ip rdx, req rsi -> {u32 port; u32 pad; u64 buf; u64 len}) -> bytes or -1. TCP ignores ip/port */
   ep_t* e=nv_sock_ep(pr,(int)f->rcx,0);
   if(!e||!user_mem_ok(f->rsi,24)){ f->rax=(u64)-1; return; }
   const u64* rq=(const u64*)(uptr)f->rsi;
   u32 port=(u32)rq[0]; u64 buf=rq[1]; u64 len=rq[2];
   if(len>65536||!user_range_ok(buf,len)){ f->rax=(u64)-1; return; }
   bool ok;
   if(e->kind==EP_SOCK_TCP) ok=net_tcp_conn_send(e->vfd,(const u8*)(uptr)buf,(u32)len);
   else ok=net_udp_sock_send(e->vfd,(u32)f->rdx,(u16)port,(const u8*)(uptr)buf,(u32)len);
   f->rax=ok?len:(u64)-1; return;
  }
  case 66: {                            /* sock_recvfrom(fd rcx, blk rdx -> {u64 buf; u64 cap; u64 timeout_ticks; u64 out}) -> bytes, 0 on timeout, -1 on error/reset. out (if nonzero) receives {u32 ip; u32 port} of the source/peer */
   ep_t* e=nv_sock_ep(pr,(int)f->rcx,0);
   if(!e||!user_mem_ok(f->rdx,32)){ f->rax=(u64)-1; return; }
   const u64* rq=(const u64*)(uptr)f->rdx;
   u64 buf=rq[0]; u64 cap=rq[1]; u64 tmo=rq[2]; u64 out=rq[3];
   if(cap>65536||!user_range_ok(buf,cap)){ f->rax=(u64)-1; return; }
   if(out&&!user_mem_ok(out,8)){ f->rax=(u64)-1; return; }
   if(e->kind==EP_SOCK_TCP){
    int n=nv_tcp_read_wait(e->vfd,(u8*)(uptr)buf,(u32)cap,(u32)tmo);
    if(n>0&&out){ u32 pip; u16 pport; if(net_tcp_conn_peer(e->vfd,&pip,&pport)){ u32* o=(u32*)(uptr)out; o[0]=pip; o[1]=pport; } }
    f->rax=(u64)(long)n; return;
   }
   u32 sip=0; u16 sport=0;
   int n=net_udp_sock_recv(e->vfd,(u8*)(uptr)buf,(u32)cap,&sip,&sport,(u32)tmo);
   if(n<0){ f->rax=0; return; }         /* UDP: slot validity was checked above, so the net layer's -1 is its timeout */
   if(out){ u32* o=(u32*)(uptr)out; o[0]=sip; o[1]=sport; }
   f->rax=(u64)n; return;
  }
  case 67: {                            /* dns_resolve(name rcx, out_ip rdx) -> 0/-1. Kernel resolver (cache + wire); fails fast while another flow holds the net engine */
   char name[128];
   if(!copy_user_str(name,f->rcx,sizeof(name))||!user_mem_ok(f->rdx,4)){ f->rax=(u64)-1; return; }
   u32 ip=0;
   if(!net_dns_resolve(name,&ip)){ f->rax=(u64)-1; return; }
   *(u32*)(uptr)f->rdx=ip;
   f->rax=0; return;
  }
  case 68: {                            /* poll(fds rcx -> n * {i32 fd; i32 events; i32 revents; i32 pad}, n rdx <= 32, timeout_ticks rsi) -> ready count, 0 on timeout, -1 on bad args. events/revents bits: 1 = readable, 4 = writable (LX poll idiom, lx_fd_readable/writable) */
   u64 n=f->rdx;
   if(n>32||(n&&!user_mem_ok(f->rcx,n*16))){ f->rax=(u64)-1; return; }
   u64 dl=sched_ticks_count()+f->rsi;
   for(;;){
    int ready=0;
    for(u64 i=0;i<n;i++){
     u32* fe=(u32*)(uptr)(f->rcx+i*16);
     int fd=(int)fe[0]; int ev=(int)fe[1]; int rev=0;
     if(fd>=0&&fd<=1023&&pr->ep[fd].kind){
      if((ev&1)&&lx_fd_readable(pr,fd)) rev|=1;
      if((ev&4)&&lx_fd_writable(pr,fd)) rev|=4;
     }
     fe[2]=(u32)rev;
     if(rev) ready++;
    }
    if(ready){ f->rax=(u64)ready; return; }
    if(sched_ticks_count()>=dl){ f->rax=0; return; }
    net_poll(); thread_sleep_ticks(1);   /* N0 S4 idiom: no lock held while sleeping */
   }
  }
  case 80: {                            /* gui_canvas_set(win rcx, w rdx, h rsi) -> 0/-1 (N4) */
   int hd=(int)f->rcx;
   if(!wm_gui_owned(pr->tid,hd)){ f->rax=(u64)-1; return; }
   int w=(int)f->rdx, h=(int)f->rsi;
   if(w<1||h<1||w>1024||h>768){ f->rax=(u64)-1; return; }
   f->rax=wm_gui_canvas_set(hd,w,h)?0:(u64)-1;
   return;
  }
  case 81: {                            /* gui_canvas_write(win rcx, req{i32 x,y,w,h} rdx, pixels rsi) -> 0/-1 (N4) */
   int hd=(int)f->rcx;
   if(!wm_gui_owned(pr->tid,hd)||!user_mem_ok(f->rdx,16)){ f->rax=(u64)-1; return; }
   const u32* rq=(const u32*)(uptr)f->rdx;
   int dx=(int)rq[0], dy=(int)rq[1], w=(int)rq[2], h=(int)rq[3];
   if(w<=0||h<=0||w>2048||h>2048||(u64)(u32)w*(u64)(u32)h>1024u*768u){ f->rax=(u64)-1; return; }
   if(!user_range_ok(f->rsi,(u64)(u32)w*(u64)(u32)h*4)){ f->rax=(u64)-1; return; }
   f->rax=(u64)(long)wm_gui_canvas_write(hd,dx,dy,w,h,(const u32*)(uptr)f->rsi,w);
   return;
  }
  case 82: {                            /* gui_canvas_show(win rcx) -> 0/-1 (N4) */
   int hd=(int)f->rcx;
   if(!wm_gui_owned(pr->tid,hd)){ f->rax=(u64)-1; return; }
   wm_gui_canvas_show(hd);
   f->rax=0;
   return;
  }
  case 83: {                            /* gui_text2(win rcx, req{i32 x, i32 y, i32 size, u32 color, char utf8[120]} rdx = 136 B) -> 0/-1 (N4) */
   int hd=(int)f->rcx;
   if(!wm_gui_owned(pr->tid,hd)||!user_mem_ok(f->rdx,136)){ f->rax=(u64)-1; return; }
   const u32* rq=(const u32*)(uptr)f->rdx;
   char txt[121];
   const char* sp=(const char*)(uptr)(f->rdx+16);
   int k=0; while(k<120&&sp[k]){ txt[k]=sp[k]; k++; }
   txt[k]=0;
   f->rax=(u64)(long)wm_gui_text2(hd,(int)rq[0],(int)rq[1],(int)rq[2],rq[3],txt);
   return;
  }
  case 84: {                            /* gui_event_wait(win rcx, out{u32 type,x,y,key} rdx, timeout_ticks rsi) -> type, 0 on timeout, -1 on bad args (N4) */
   int hd=(int)f->rcx;
   if(!wm_gui_owned(pr->tid,hd)||!user_mem_ok(f->rdx,16)){ f->rax=(u64)-1; return; }
   u64 dl=sched_ticks_count()+f->rsi;
   for(;;){
    input_dev_gui_pump();   /* N4: the shell input pump is parked inside run's wait; a waiting GUI program pumps input itself (SEAT_POLL rule) */
    u32 ty=0, ex=0, ey=0, ek=0;
    int r=wm_gui_event_pop(hd,&ty,&ex,&ey,&ek);
    if(r<0){ f->rax=(u64)-1; return; }
    if(r>0){ u32* o=(u32*)(uptr)f->rdx; o[0]=ty; o[1]=ex; o[2]=ey; o[3]=ek; f->rax=(u64)ty; return; }
    if(sched_ticks_count()>=dl){ u32* o=(u32*)(uptr)f->rdx; o[0]=0; o[1]=0; o[2]=0; o[3]=0; f->rax=0; return; }
    net_poll(); thread_sleep_ticks(1);   /* N0 S4 idiom, same as poll (68) */
   }
  }
  default: f->rax=(u64)-1; return;
 }
}

/* o134: drop handler slots abandoned without rt_sigreturn (siglongjmp /
   swapcontext escape). A live handler's stack stays at or below its
   frame; once the thread's rsp has risen back above the frame, that
   handler is gone and its slot is stale. Main-stack frames only. */
static void lx_sig_unwind_stale(lxthr_t* t, u64 cur_rsp){
 while(t->sigsp > 0){
  int i = t->sigsp - 1;
  u64 saved_rsp = t->sigstk[i].rsp;
  u64 sp = t->sigstk_sp[i];
  if(saved_rsp < sp || saved_rsp - sp > 1024) break;   /* altstack frame: addresses incomparable, stop */
  if(cur_rsp <= sp) break;                              /* still inside the handler subtree */
  t->sigsp--;
 }
}

/* o152 hunt phase 8 step-1 E4: injected-fault handshake (see sched.c). */
extern int e4_gp_armed;
extern char e4_gp_site[];
void fault_dispatch(frame* f){
 u64 cr2; __asm__ volatile("mov %%cr2,%0":"=r"(cr2));
 serial_text("[FAULT] vec=");serial_hex32((u32)f->vector);
 serial_text(" rip=");serial_hex32((u32)(f->rip>>32));serial_hex32((u32)f->rip);
 serial_text(" cr2=");serial_hex32((u32)(cr2>>32));serial_hex32((u32)cr2);
 serial_text(" cs=");serial_hex32((u32)f->cs);serial_text("\r\n");
 /* o152 hunt phase 8 step-1 E4: recognize the injected #GP. The stub
    faults once per boot at the known site e4_gp_site with %rax=marker;
    a real fault can never match (rip,vec) while e4_gp_armed is set.
    e4_inj gates the recovery at the end of this function AND exempts
    the injected fault from the user-context kill below (CR2 is stale
    on #GP and could otherwise misroute the injected fault). */
 int e4_inj = (e4_gp_armed && f->vector == 13 &&
               f->rip == (u64)(uptr)e4_gp_site);
 if(e4_inj) serial_text("[E4-GP] injected fault recognized\r\n");
 proc_t* pr=proc_by_tid(sched_current_tid());
 /* O59: demand paging for lazy mmap reservations: a not-present fault
    inside a reserved region materializes one zero page and resumes. */
 if(pr && pr->linux && f->vector == 14 && (f->error & 1) == 0){
  u64 pg = cr2 & ~0xFFFULL;
  u64* pte = lx_pte_of(pr, pg);
  if(pte && (*pte & 0x200ULL) && !(*pte & 1ULL)){
   /* PROT_NONE-marked materialized page: stays inaccessible (SIGSEGV below) */
  } else for(int i = 0; i < pr->lx_nrsv; i++){
   if(pg >= pr->lx_rsv_va[i] && pg < pr->lx_rsv_va[i] + pr->lx_rsv_len[i]){
    if(pr->lx_rsv_prot[i] == 0) break;   /* o104: PROT_NONE reservation - do not materialize; SIGSEGV below */
    u64 phys = proc_new_frame(pr);
    if(phys && map_user_prot(pr, pg, phys, (pr->lx_rsv_prot[i] & 2) != 0)){
     __asm__ volatile("invlpg (%0)"::"r"(pg):"memory"); return; }
    break;
   }
  }
 }
 /* A-9: a user fault with a registered SIGSEGV handler is DELIVERED,
    not killed. ART's whole fault model depends on this: implicit null
    checks and stack-overflow probes fault on purpose and its handler
    inspects siginfo.si_addr, then redirects the ucontext (honored by
    the A-9 rt_sigreturn below). Unrecognized faults chain back to the
    default handler in userland and re-fault into the kill path. */
 if(pr && pr->linux && f->cs == 0x1B && (f->vector == 14 || f->vector == 13)){
  u64 h = pr->lx_sighand[11]; u64 restorer = pr->lx_sigact_restorer[11];
  lxthr_t* flt = lx_cur_thr();
  if(flt) lx_sig_unwind_stale(flt, f->rsp);   /* o134: reclaim slots abandoned via longjmp */
  if(h > 1 && restorer && flt && flt->sigsp < LX_SIGDEPTH){
   u64 sp = (f->rsp - 640) & ~15ULL;
   bool okf = lx_range_ok(pr, sp, 640);
   for(u64 pg = sp & ~0xFFFULL; okf && pg < sp + 640; pg += 4096) if(!lx_page_phys(pr, pg, true)) okf = false;
   if(okf){
    flt->sigstk[flt->sigsp] = *f;
    flt->sigstk_mask[flt->sigsp] = flt->sigmask;
    flt->sigstk_sp[flt->sigsp] = sp;
    flt->sigsp++;
    flt->sigmask |= pr->lx_sigact_mask[11] | ((pr->lx_sigact_flags[11] & 0x4000000ULL) ? 0 : (1ULL << 10));
    u8* si = (u8*)(uptr)sp;
    for(int i = 0; i < 640; i++) si[i] = 0;
    *(int*)(si + 0) = 11;                                  /* si_signo */
    *(int*)(si + 8) = (f->error & 1) ? 2 : 1;              /* si_code: SEGV_ACCERR / SEGV_MAPERR */
    *(u64*)(si + 16) = cr2;                                /* si_addr */
    u64* g = (u64*)(uptr)(sp + 128 + 40);                  /* ucontext mcontext gregs */
    g[0]=f->r8; g[1]=f->r9; g[2]=f->r10; g[3]=f->r11; g[4]=f->r12; g[5]=f->r13; g[6]=f->r14; g[7]=f->r15;
    g[8]=f->rdi; g[9]=f->rsi; g[10]=f->rbp; g[11]=f->rbx; g[12]=f->rdx; g[13]=f->rax; g[14]=f->rcx;
    g[15]=f->rsp; g[16]=f->rip; g[17]=f->rflags;
    f->rsp = sp - 8;
    *(u64*)(uptr)f->rsp = restorer;
    f->rdi = 11; f->rsi = sp; f->rdx = sp + 128;
    f->rip = h;
    serial_text("[FAULT] SIGSEGV delivered to handler\r\n");
    return;
   }
  }
 }
 bool user_ctx=(f->cs==0x1B)||(pr&&cr2>=USER_BASE&&cr2<LX_ARENA_HI);
 if(user_ctx && !e4_inj){ /* o152 hunt phase 8 step-1 E4: injected fault is kernel-context; never kill the proc for it */
  /* Kill the faulting process (exit code 1000+vector); the machine lives.
     A user-mode fault NEVER halts the kernel - even if the proc slot is
     somehow not registered yet, exiting just this thread is enough. */
  const char* m="process killed: cpu fault\n";
  for(const char* p=m;*p;p++)tty_putc(*p);
  if(pr && pr->linux){ lx_child_exited(pr, 11 | 0x80); lx_reparent_children(pr); }
  if(pr && !pr->linux){
   /* N5/D7: a native proc dies as a unit. Pre-N5 this branch closed
      all fds/windows but exited only the faulting thread, leaving
      siblings running inside a gutted proc until the main thread
      happened to exit on its own (thrq fault probe, file-channel
      evidence: main lived through all 24 heartbeats with every
      pre-fault fd dead). Kill the siblings with the same code first,
      so the parent's wait completes with 1000+vector. */
   int self = sched_current_tid();
   for(int i = 0; i < LX_THR_MAX; i++){
    lxthr_t* s2 = &lx_thrs[i];
    if(s2->used && s2->pr == pr && s2->tid != self && s2->tid >= 0)
     sched_kill(s2->tid, 1000 + (int)f->vector);
   }
  }
  if(pr)proc_close_all(pr);
  sched_exit_frame(f,1000+(int)f->vector);   /* never returns */
 }
 /* o151: fault diagnostics - tid, frame pointers and a guarded stack
    dump so a wild-RIP #GP can be traced offline. The stack read is
    guarded by a canonical-address check: a wild rsp must not #PF
    inside the fault handler (that would double-fault). The
    fault_dispatch address anchors the runtime .text base: resolve a
    stack return address R as file offset R - (&fault_dispatch -
    file_off(fault_dispatch)) and look it up with objdump on the EFI. */
 serial_text("[FAULT] tid="); serial_hex32((u32)sched_current_tid());
 serial_text(" rbp="); serial_hex64(f->rbp);
 serial_text(" rsp="); serial_hex64(f->rsp);
 serial_text(" anchor="); serial_hex64((u64)(uptr)fault_dispatch);
 serial_text(" err="); serial_hex64(f->error);
 { int ct=sched_current_tid();
   serial_text(" faddr="); serial_hex64(sched_thread_frame_addr(ct));
   serial_text(" lx_sp="); serial_hex64(sched_thread_lx_sp(ct));
   serial_text(" saved_rip="); serial_hex64(sched_thread_saved_rip(ct)); }
 serial_text("\r\n[FAULT] stack:");
 u64 sp = f->rsp;
 if (sp && ((sp >> 48) == 0 || (sp >> 48) == 0xFFFF)) {
  for (int i = 0; i < 64; i++) { serial_text(" "); serial_hex64(*(u64*)(uptr)(sp + (u64)i * 8)); if (i % 8 == 7) serial_text("\r\n[FAULT] stk"); }
 }
 serial_text("\r\n");
 /* o152 hunt stage 10 step 2: verbatim frame dump (not a checksum) -- for
    the 0x2D149A67 fault (RIP itself corrupt, +2 into a serial helper),
    locate the changed word and its source by diffing the 22 frame words
    against the IPI31 in snapshot (in_rip is constantly 0x2D2886BF).
    Word order = struct frame: 0=r15 1=r14 2=r13 3=r12 4=r11 5=r10 6=r9
    7=r8 8=rdi 9=rsi 10=rbp 11=rdx 12=rcx 13=rbx 14=rax 15=vector 16=error
    17=rip 18=cs 19=rflags 20=rsp 21=ss. Prints for every kernel fault
    (E4-recovered included); faults are rare, so no flood risk. */
 serial_text("[FFRAME] f="); serial_hex64((u64)(uptr)f);
 serial_text(" vec="); serial_hex32((u32)f->vector); serial_text("\r\n");
 { const u64* fw=(const u64*)f;
  serial_text("[FFRAME]");
  for(int i=0;i<8;i++){ serial_text(" "); serial_hex32((u32)i); serial_text("="); serial_hex64(fw[i]); }
  serial_text("\r\n[FFRAME]");
  for(int i=8;i<16;i++){ serial_text(" "); serial_hex32((u32)i); serial_text("="); serial_hex64(fw[i]); }
  serial_text("\r\n[FFRAME]");
  for(int i=16;i<22;i++){ serial_text(" "); serial_hex32((u32)i); serial_text("="); serial_hex64(fw[i]); }
  serial_text("\r\n"); }
 if(e4_inj){
  /* o152 hunt phase 8 step-1 E4: recover the injected fault -- advance
     rip past the 3-byte faulting load (48 8B 00 at e4_gp_site) and
     return to isr_epilogue, which iretqs to `popq %rax` in the stub.
     The machine does NOT halt on an injected fault. */
  serial_text("[E4-GP] injected fault recovered, rip+=3\r\n");
  f->rip += 3;
  e4_gp_armed = 0;
  return;
 }
 serial_text("[FAULT] kernel fault - halted\r\n");
 console_text(24,770,"KERNEL FAULT - HALTED",0xff4040);
 for(;;)__asm__ volatile("hlt");
}

/* ================= O38: Linux personality ================= */
/* Linux initial stack, laid out in the top page of the Linux stack
   window (physically lx_stack_phys[0], written via the identity map):
   strings in the top 512 bytes, then the vector
   [argc][argv0][NULL][envp NULL][auxv pairs][AT_NULL]. */
static u64 build_stack_linux_sep(proc_t* pr, const char* args, const char* envargs, const char* name, char sep){
 /* O38-3 layout inside the top stack page, o89-expanded: the old
    layout (strings [TOP-1024, TOP-128), vectors [TOP-1536,
    TOP-1024), 16 argv tokens) was sized to toy programs. gcc's
    collect2 execs ld with 50 argv tokens / 1182 bytes, and the old
    caps silently dropped everything past token 16 - ld then died
    "no input files" while collect2 reported success upstream.
    New layout: vectors [TOP-4096, TOP-3072) (128 slots), strings
    [TOP-3072, TOP-128) (2944 bytes, argv then env), AT_RANDOM at
    TOP-128. Vector budget: argc + argv + NULL + env + NULL + auxv
    (<=30 slots) must fit 128, so argv+env pointers are trimmed to
    95 combined, argv keeping priority. */
 /* o90: four-page layout (16 KB staging, copied into the top four stack
    pages): vectors [0,4096) = 512 slots, strings [4096,16256), AT_RANDOM
    at +16256 (VA TOP-128, unchanged). The one-page o89 layout truncated
    Go's ~180-token compile lines at 128 tokens / 2944 bytes. */
 static char stg[16384];
 char* strbase = stg + 4096;
 char* cur = strbase;
 static const char* toks[512]; static u32 tlens[512]; int ntok = 0;   /* statics: 512-wide vectors no longer fit the 16K kernel stack as locals */
 if(args){
  const char* p = args;
  while(*p && ntok < 512){
   while(*p == sep) p++;
   if(!*p) break;
   toks[ntok] = p; u32 n = 0;
   while(p[n] && p[n] != sep && n < 1023) n++;   /* A-9: was 63 - long options (ART -Xbootclasspath) were silently shredded into fake extra tokens */
   tlens[ntok] = n; ntok++; p += n;
  }
 }
 if(ntok == 0){
  toks[0] = (name && name[0]) ? name : "lxprog";
  u32 n = 0; while(toks[0][n] && n < 255) n++;
  tlens[0] = n; ntok = 1;
 }
 static u64 argv_va[512];
 for(int i = 0; i < ntok; i++){
  if((u64)(cur - strbase) + tlens[i] + 1 > 10000){ ntok = i; break; }   /* argv strings capped inside the string area, leaving room for env */
  argv_va[i] = (pr->lx_stack_top - 16384 + 4096) + (u64)(cur - strbase);
  for(u32 j = 0; j < tlens[i]; j++) *cur++ = toks[i][j];
  *cur++ = 0;
 }
 /* o87: env comes from the caller's envp when given (execve), else the
    synthesized spawn environment. Env strings share the 2944-byte
    string area with argv (argv capped at 2600 above); overflow env
    vars are dropped, argv keeps priority. Each env string caps at
    255 chars (same as argv tokens). */
 static const char* etoks[128]; static u32 elens[128]; int nenv = 0;
 if(envargs && envargs[0]){
  const char* p = envargs;
  while(*p && nenv < 128){
   while(*p == sep) p++;
   if(!*p) break;
   etoks[nenv] = p; u32 n = 0;
   while(p[n] && p[n] != sep && n < 1023) n++;
   elens[nenv] = n; nenv++; p += n;
  }
 }
 static const char* lx_env[4] = { "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", "HOME=/", "TERM=alex", "USER=alex" };   /* o82: root PATH in the usual shape - dpkg refuses to install when sh/diff/ldconfig/start-stop-daemon are not findable on it */
 if(nenv == 0){
  for(int i = 0; i < 4; i++){ etoks[i] = lx_env[i]; u32 n = 0; while(lx_env[i][n]) n++; elens[i] = n; }
  nenv = 4;
 }
 static u64 env_va[128];
 for(int i = 0; i < nenv; i++){
  if((u64)(cur - strbase) + elens[i] + 1 > 12160){ nenv = i; break; }
  env_va[i] = (pr->lx_stack_top - 16384 + 4096) + (u64)(cur - strbase);
  for(u32 j = 0; j < elens[i]; j++) *cur++ = etoks[i][j];
  *cur++ = 0;
 }
 /* Vector budget (o89): 1 (argc) + ntok + 1 (NULL) + nenv + 1 (NULL)
    + <=30 (auxv pairs) must fit the 128-slot vector area. Trim env
    first, then argv, so a long argv can never push the vectors into
    the string area the way the old 16-token cap silently did. */
 if(ntok + nenv > 470){ if(ntok > 470) ntok = 470; nenv = 470 - ntok; }
 u8* rnd = (u8*)(stg + 16384 - 128);
 for(int i = 0; i < 16; i++) rnd[i] = (u8)(pr->entry >> ((i % 8) * 8)) ^ (u8)(i * 37);
 u64* vec = (u64*)stg;   /* process-entry ABI: rsp 16-aligned at argc (bionic __linker_init keeps movaps frames; the old -1544 8-mod-16 was musl-only folklore) */
 int w = 0;
 vec[w++] = (u64)ntok;
 for(int i = 0; i < ntok; i++) vec[w++] = argv_va[i];
 vec[w++] = 0;
 for(int i = 0; i < nenv; i++) vec[w++] = env_va[i];
 vec[w++] = 0;
 #define LXP_AUX(t,v) vec[w++] = (t); vec[w++] = (u64)(v)
 LXP_AUX(3, pr->lx_phdr);        /* AT_PHDR */
 LXP_AUX(4, 56);                 /* AT_PHENT */
 LXP_AUX(5, pr->lx_phnum);       /* AT_PHNUM */
 LXP_AUX(6, 4096);               /* AT_PAGESZ */
 LXP_AUX(16, 0);                 /* AT_HWCAP */
 LXP_AUX(17, 100);               /* AT_CLKTCK */
 if(pr->lx_interp_base) LXP_AUX(7, pr->lx_interp_base);  /* O58: AT_BASE */
 LXP_AUX(9, pr->lx_exe_entry ? pr->lx_exe_entry : pr->entry);          /* AT_ENTRY */
 LXP_AUX(11, 1000);              /* AT_UID */
 LXP_AUX(12, 1000);              /* AT_EUID */
 LXP_AUX(13, 1000);              /* AT_GID */
 LXP_AUX(14, 1000);              /* AT_EGID */
 LXP_AUX(23, 0);                 /* AT_SECURE */
 LXP_AUX(25, pr->lx_stack_top - 128);/* AT_RANDOM */
 LXP_AUX(0, 0);                  /* AT_NULL */
 #undef LXP_AUX
 for(int pg = 0; pg < 4; pg++){ char* dst = (char*)(uptr)pr->lx_stack_phys[3 - pg]; const char* srcb = stg + pg * 4096; for(int i = 0; i < 4096; i++) dst[i] = srcb[i]; }
 return pr->lx_stack_top - 16384;   /* o90: vectors start 4 pages below the top */
}
static u64 build_stack_linux(proc_t* pr, const char* args, const char* name){
 return build_stack_linux_sep(pr, args, 0, name, ' ');
}

static bool lx_range_ok(proc_t* pr, u64 va, u64 n){
 if(va + n < va) return false;
 if(pr->lx_low){
  if(va >= 0x10000ULL && va + n <= LX_BAND_HI) return true;
  return va >= (pr->lx_stack_top - LX_LOW_MMAP_SPAN) && va + n <= pr->lx_stack_top;
 }
 return va >= USER_BASE && va + n <= LX_ARENA_HI;
}
/* o108: the mmap arena a process actually bumps in (matches the
 * lx_mmap_next initialisation: arena base for high images, the span
 * below the stack top for low ones). */
static u64 lx_arena_lo(proc_t* pr){ return pr->lx_low ? (pr->lx_stack_top - LX_LOW_MMAP_SPAN) : LX_ARENA_BASE; }
static u64 lx_arena_hi(proc_t* pr){ return pr->lx_low ? pr->lx_stack_top : LX_ARENA_HI; }
/* o108: allocate `size` bytes of arena VA - first-fit from the freed
 * range list (carved from the range start), else bump. 0 = exhausted. */
static u64 lx_va_alloc(proc_t* pr, u64 size){
 for(int i = 0; i < pr->lx_nfva; i++){
  if(pr->lx_fva_len[i] >= size){
   u64 base = pr->lx_fva_va[i];
   pr->lx_fva_va[i] += size; pr->lx_fva_len[i] -= size;
   if(!pr->lx_fva_len[i]){ pr->lx_nfva--; pr->lx_fva_va[i] = pr->lx_fva_va[pr->lx_nfva]; pr->lx_fva_len[i] = pr->lx_fva_len[pr->lx_nfva]; }
   return base;
  }
 }
 u64 base = pr->lx_mmap_next;
 if(base < lx_arena_lo(pr) || !lx_range_ok(pr, base, size)) return 0;
 pr->lx_mmap_next = base + size;
 return base;
}
/* o108: return a range to the free list, clamped to the arena and
 * merged with directly adjacent entries so churn keeps the list tiny.
 * A full table drops the range (VA leaks, the pre-o108 status quo). */
static void lx_va_free(proc_t* pr, u64 va, u64 len){
 u64 lo = lx_arena_lo(pr), hi = lx_arena_hi(pr);
 if(va < lo){ if(va + len <= lo) return; len -= lo - va; va = lo; }
 if(va + len > hi){ if(va >= hi) return; len = hi - va; }
 if(!len) return;
 for(int i = 0; i < pr->lx_nfva; i++){
  if(pr->lx_fva_va[i] + pr->lx_fva_len[i] == va){
   pr->lx_fva_len[i] += len;
   for(int j = 0; j < pr->lx_nfva; j++) if(j != i && pr->lx_fva_va[j] == va + len){ pr->lx_fva_len[i] += pr->lx_fva_len[j]; pr->lx_nfva--; pr->lx_fva_va[j] = pr->lx_fva_va[pr->lx_nfva]; pr->lx_fva_len[j] = pr->lx_fva_len[pr->lx_nfva]; break; }
   return;
  }
  if(va + len == pr->lx_fva_va[i]){ pr->lx_fva_va[i] = va; pr->lx_fva_len[i] += len; return; }
 }
 if(pr->lx_nfva < 256){ pr->lx_fva_va[pr->lx_nfva] = va; pr->lx_fva_len[pr->lx_nfva] = len; pr->lx_nfva++; }
}
/* o108: punch [va, va+len) out of the free list (MAP_FIXED lands on
 * whatever was there; a recycled range must never be handed out twice). */
static void lx_va_carve(proc_t* pr, u64 va, u64 len){
 u64 end = va + len;
 for(int i = 0; i < pr->lx_nfva;){
  u64 fv = pr->lx_fva_va[i], fl = pr->lx_fva_len[i], fe = fv + fl;
  if(fe <= va || fv >= end){ i++; continue; }
  if(fv >= va && fe <= end){ pr->lx_nfva--; pr->lx_fva_va[i] = pr->lx_fva_va[pr->lx_nfva]; pr->lx_fva_len[i] = pr->lx_fva_len[pr->lx_nfva]; continue; }
  if(fv < va && fe > end){ if(pr->lx_nfva < 256){ pr->lx_fva_va[pr->lx_nfva] = end; pr->lx_fva_len[pr->lx_nfva] = fe - end; pr->lx_nfva++; } pr->lx_fva_len[i] = va - fv; i++; continue; }
  if(fv < va){ pr->lx_fva_len[i] = va - fv; i++; continue; }
  pr->lx_fva_len[i] = fe - end; pr->lx_fva_va[i] = end; i++;
 }
}
/* o120: pre-scan a user path for the readlink errno order. Returns
   0 = proceed, -36 ENAMETOOLONG, -14 EFAULT (bad memory before NUL). */
static int lx_path_precheck(proc_t* pr, u64 pva){
 int comp = 0;
 for(int i = 0; i < 4097; i++){
  if(!lx_range_ok(pr, pva + (u64)i, 1) || lx_buf_denied(pr, pva + (u64)i, 1, false)) return -14;   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
  char c = (char)*(u8*)(uptr)(pva + (u64)i);
  if(c == 0) return 0;
  if(c == '/') comp = 0;
  else if(++comp > 255) return -36;
 }
 return -36;   /* no NUL within PATH_MAX+1 */
}
/* o120: true when some proper prefix of apath exists but is not a
   directory (Linux ENOTDIR) - vfs walk only reports fail/succeed. */
static bool lx_prefix_notdir(const char* apath){
 char pre[LX_PATH_BUF]; u32 n = 0; while(apath[n]) n++;   /* o228: was [128]/127 */
 for(u32 i = 1; i < n; i++){
  if(apath[i] != '/') continue;
  u32 k = 0; while(k < i && k < LX_PATH_BUF - 1){ pre[k] = apath[k]; k++; } pre[k] = 0;
  vfs_stat_t st;
  if(vfs_stat(pre, &st) != 0) return false;
  if(!st.is_dir) return true;
 }
 return false;
}
static bool lx_copy_str(proc_t* pr, char* dst, u64 va, u32 max){
 for(u32 i = 0; i < max; i++){
  if(!lx_range_ok(pr, va + i, 1) || lx_buf_denied(pr, va + i, 1, false)) return false;   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
  char c = *(const char*)(uptr)(va + i);
  dst[i] = c;
  if(!c) return true;
 }
 return false;
}

int process_spawn_linux(const u8* img, u64 len, const char* name, const char* args){
 elf_src_t s; s.mem = img; s.path = 0; s.len = len;
 return spawn_src(&s, name, args, 0, true);
}
int process_run_linux(const u8* img, u64 len, int* code_out){
 int tid = process_spawn_linux(img, len, "lxprog", 0);
 if(tid < 0) return -1;
 int prev = kbd_fg_tid; kbd_fg_tid = tid;   /* WM batch: foreground run owns process-side key reads */
 int rc = process_wait(tid, code_out);
 kbd_fg_tid = prev;
 return rc;
}
int process_run_linux_args(const u8* img, u64 len, const char* args, int* code_out){
 int tid = process_spawn_linux(img, len, "lxprog", args);
 if(tid < 0) return -1;
 int prev = kbd_fg_tid; kbd_fg_tid = tid;   /* WM batch: foreground run owns process-side key reads */
 int rc = process_wait(tid, code_out);
 kbd_fg_tid = prev;
 return rc;
}

/* O38-3: load + spawn a Linux-personality binary from the filesystem;
   returns the main tid (collect with process_wait) or a negative
   load error. O52 factored the spawn out of process_run_linux_path
   so the Geph supervisor can run the client detached. */
static int spawn_linux_path(const char* apath, const char* args){
 elf_src_t es;
 if(!elf_src_for_path(apath, &es)) return -1;
 /* O38-4b: buffer the file once - per-page vfs reads through the FAT
    layer made multi-MiB binaries take minutes to load. */
 if(es.len && es.len <= 0x800000ULL){
  u8* buf = (u8*)kmalloc(es.len);
  if(buf){
   int fd = vfs_open(apath, 0, 0);
   bool ok = false;
   if(fd >= 0){
    u64 off = 0; ok = true;
    while(off < es.len){ u32 chunk = (es.len - off > 16384) ? 16384 : (u32)(es.len - off); long r = vfs_read(fd, buf + off, chunk); if(r != (long)chunk){ ok = false; break; } off += chunk; }
    vfs_close(fd);
   }
   if(ok){
    elf_src_t ms; ms.mem = buf; ms.path = 0; ms.len = es.len;
    int tid = spawn_src(&ms, apath, args, 0, true);
    kfree(buf);
    return tid;
   }
   kfree(buf);
  }
 }
 return spawn_src(&es, apath, args, 0, true);
}

int process_spawn_linux_path(const char* apath, const char* args){
 return spawn_linux_path(apath, args);
}

/* O38-3: run a Linux-personality binary loaded from the filesystem. */
int process_run_linux_path(const char* apath, const char* args, int* code_out){
 int tid = spawn_linux_path(apath, args);
 if(tid < 0) return tid;
 int prev = kbd_fg_tid; kbd_fg_tid = tid;   /* WM batch: foreground run owns process-side key reads */
 int rc = process_wait(tid, code_out);
 kbd_fg_tid = prev;
 return rc;
}

/* o147: spawn with wait-ownership registered (see the registry
   comment above spawn_src). Caller collects with process_wait
   and then process_wait_disown. Single-spawner contract. */
int process_spawn_linux_path_owned(const char* apath, const char* args){
 lx_spawn_own_next = true;
 int tid = spawn_linux_path(apath, args);
 lx_spawn_own_next = false;
 return tid;
}

/* O52: terminate a Linux process group by its main tid (external
   kill for supervisors): clone threads first, then close the fd
   table, then the main thread. The owner still reaps with
   process_wait. NOTE: unlike exit_group this runs in a FOREIGN
   address space (the caller's CR3 does not map the victim's user
   pages), so it must never dereference user pointers — the
   clear-child-tid writes exit_group does are deliberately skipped
   here; the join waiter they exist for is being killed too.
   (First version copied the ctid write and kernel-faulted on it.) */
bool process_kill_linux(int tid, int code){
 proc_t* pr = proc_by_tid(tid);
 if(!pr) return false;
 for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr) sched_kill(lx_thrs[i].tid, code);
 lx_child_exited(pr, (code > 128 && code <= 159) ? (code - 128) : ((code & 0xFF) << 8)); lx_reparent_children(pr);
 proc_close_all(pr);
 sched_kill(tid, code);
 return true;
}

/* Linux syscall dispatcher for the `syscall` entry in lx.c. Numbers
   and argument registers follow the Linux x86-64 ABI (rdi/rsi/rdx/
   r10/r8/r9); results and -errno returns follow Linux too. fds ride
   the same per-process endpoint table as the native ABI. Stage 1:
   read/write/open/openat/close/brk(query)/uname/exit(_group). */
static bool lx_is_cache_path(const char* p){ return p[0]=='/'&&p[1]=='C'&&p[2]=='A'&&p[3]=='C'&&p[4]=='H'&&p[5]=='E'; }
/* O51: fill a Linux x86-64 struct stat (144 bytes) at a user address. */
static void lx_fill_statbuf2(u64 bufva, u32 mode, u64 size, u64 ino, u64 nlink, u64 atime, u64 mtime, u64 ctime, u32 uid, u32 gid){
 u8* ub = (u8*)(uptr)bufva;
 for(int i = 0; i < 144; i++) ub[i] = 0;
 *(u64*)(ub + 8) = ino;                       /* st_ino */
 *(u64*)(ub + 16) = nlink ? nlink : 1;        /* st_nlink (real on ext2 since o80) */
 *(u32*)(ub + 24) = mode;                     /* st_mode */
 *(u32*)(ub + 28) = uid;                      /* st_uid: o104hunt - real ext2 owner (was hardcoded 0; the A-5 prop_area concern applies to Android system files, whose stats flow through the synth/ram paths that still pass 0) */
 *(u32*)(ub + 32) = gid;                      /* st_gid */
 *(u64*)(ub + 48) = size;                    /* st_size */
 *(u64*)(ub + 56) = 4096;                    /* st_blksize */
 *(u64*)(ub + 64) = (size + 511) / 512;       /* st_blocks */
 *(u64*)(ub + 72) = atime;                   /* st_atime (o80: real on ext2) */
 *(u64*)(ub + 88) = mtime;                   /* st_mtime */
 *(u64*)(ub + 104) = ctime;                  /* st_ctime */
}
static void lx_fill_statbuf(u64 bufva, u32 mode, u64 size, u64 ino, u64 nlink, u64 atime, u64 mtime, u64 ctime){ lx_fill_statbuf2(bufva, mode, size, ino, nlink, atime, mtime, ctime, 0, 0); }
static u32 lx_ep_stat_mode(ep_t* e){
 switch(e->kind){
  case EP_SOCK_TCP: case EP_SOCK_UDP: case EP_UNIX: case EP_NL: return 0xC1FFu;  /* S_IFSOCK|0777 */
  case EP_PIPE_R: case EP_PIPE_W: return 0x11A4u;                    /* S_IFIFO|0644 */
  case EP_VFS: return 0x81A4u;
  case EP_SYNTH: return 0x81A4u;                                     /* A-9: regular file */
  case EP_MEMFD: return 0x81A4u;                                     /* P1: regular file */
  case EP_SIGNALFD: return 0x81A4u;                                  /* P1: regular file */
  case EP_INOTIFY: return 0x81A4u;                                   /* P1: regular file */
  case EP_PTYM: case EP_PTYS: return 0x21B6u;   /* o123c: S_IFCHR|0666, same as the path/fd stat fills below */
  case EP_NULL: return 0x21B6u;                                      /* A-9: S_IFCHR|0666 */
  default: return 0x2180u;                                           /* S_IFCHR|0600 */
 }
}
static void lx_raise(proc_t* t, int sig);
static long lx_kbd_fill(proc_t* pr, ep_t* e, u8* b, u64 want){
 /* A-3: drain the keyboard queue; when empty and the fd is blocking,
    wait cooperatively (futex-style) for input instead of returning
    EOF. A real tty never EOFs on an empty queue - bionic sh used to
    read EOF instantly and exit before its first prompt.
    A-4: the wait is interruptible - a deliverable pending signal
    returns EINTR, and the line discipline turns ^C/^\ into
    SIGINT/SIGQUIT and ^Z into SIGTSTP instead of data bytes. */
 u64 n = 0;
 for(;;){
  if(lx_eintr_pending(pr) /* SIGCHLD alone never EINTRs (as in wait4) */) return n ? (long)n : -4;
  longos_input_event_t ev;
  while(n < want && kbd_entitled(pr) && input_dev_keyboard_pop(&ev)){   /* WM batch: unentitled readers wait without consuming */
   if(!ev.key.pressed) continue;
   u64 a = key_ascii(ev.key.code, ev.key.modifiers);
   if(a == 3 || a == 0x1C){
    lx_raise(pr, a == 3 ? 2 : 3);
    if(lx_eintr_pending(pr) /* SIGCHLD alone never EINTRs (as in wait4) */) return n ? (long)n : -4;
    continue;
   }
   if(a == 0x1A){ lx_raise(pr, 20); continue; }
   if(a) b[n++] = (u8)a;
  }
  if(n || e->nb) return (long)n;
  keyboard_irq();   /* WM batch: drain the 8042 into the queue while waiting. The shell thread's poll is parked inside the synchronous run that launched this reader and the legacy IRQ1 path is not reliably delivered (kernel.c polling-fallback note), so an LX console reader must pump its own source - the same self-pump rule as SEAT_POLL and gui_event_wait. Without it a foreground LX program's stdin starves for the whole run (wm-batch F3 diag: keys sat in the 8042 until the run returned). */
  net_poll(); thread_sleep_ticks(1);
 }
}
static void lx_raise(proc_t* t, int sig){
 if(!t || sig < 1 || sig > 64) return;
 t->lx_sigpend |= (1ULL << (sig - 1));
 proc_t* cur = proc_by_tid(sched_current_tid());
 if(cur) t->lx_sig_from[sig - 1] = cur->tid;   /* o104: sender for si_pid - in syscall context cur is the killer; for SIGCHLD it is the exiting child. Both match Linux. */
}
static bool lx_sig_default_core(int sig){ return sig == 3 || sig == 4 || sig == 5 || sig == 6 || sig == 7 || sig == 8 || sig == 11 || sig == 24 || sig == 25 || sig == 31; }   /* o104: Linux default-core signals set WCOREDUMP (0x80) in the wait status (kill11) */
static bool lx_sig_default_term(int sig){
 switch(sig){
  case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9:
  case 10: case 11: case 12: case 13: case 14: case 15: case 24: case 25: case 31:
   return true;
  default: return false;
 }
}
static bool lx_is_self_exe(const char* p){
 return p[0]=='/'&&p[1]=='p'&&p[2]=='r'&&p[3]=='o'&&p[4]=='c'&&p[5]=='/'&&p[6]=='s'&&p[7]=='e'&&p[8]=='l'&&p[9]=='f'&&p[10]=='/'&&p[11]=='e'&&p[12]=='x'&&p[13]=='e'&&p[14]==0;
}
static void lx_fill_statfs(u64 bufva){
 u64* b = (u64*)(uptr)bufva;
 for(int i = 0; i < 15; i++) b[i] = 0;
 b[0] = 0xEF53;              /* f_type: EXT4 (a well-behaved local fs) */
 b[1] = 4096;                /* f_bsize */
 b[2] = 1 << 18;             /* f_blocks */
 b[3] = 1 << 17; b[4] = 1 << 17;   /* f_bfree / f_bavail */
 b[5] = 1 << 16; b[6] = 1 << 15;   /* f_files / f_ffree */
 b[8] = 255;                 /* f_namelen */
 b[9] = 4096;                /* f_frsize */
}
static bool lx_self_exe_stat(proc_t* pr, u64 bufva){
 vfs_stat_t st;
 if(pr->lx_path[0] && vfs_stat(pr->lx_path, &st) == 0){ lx_fill_statbuf2(bufva, st.mode, st.size, st.ino, st.nlink, st.atime, st.mtime, st.ctime, st.uid, st.gid); return true; }
 lx_fill_statbuf(bufva, 0100755, 0, 999, 1, 0, 0, 0); return true;
}
/* A-7: when an lx process with a living lx parent exits, it becomes a
   zombie: exit_group & friends have already closed its fds, the slot and
   frames stay until the parent's wait4 (or, if the parent dies first,
   the shell_poll orphan reaper) collects them. The parent gets SIGCHLD. */
static void lx_child_exited(proc_t* pr, int wstatus){
 pr->lx_wstatus = wstatus;
 if(pr->lx_ppid > 0){
  proc_t* par = 0;
  for(int i = 0; i < MAXPROCS; i++) if(procs[i].used && procs[i].linux && procs[i].tid == pr->lx_ppid) par = &procs[i];
  if(par && par != pr){ pr->lx_zombie = true; lx_raise(par, 17); return; }
 }
 /* o104: no living parent will ever wait4 this proc (the parent is
    already gone, or lx_ppid was zeroed by lx_reparent_children while
    we were still alive). Mark it zombie and orphan-register it so
    process_reap_detached releases the slot. This path used to set
    neither, and the reaper's lx_zombie predicate then skipped the
    proc forever: a child that outlived its parent leaked its proc
    slot permanently when it exited (kill08/kill10 grandchildren
    pausing in a dead group leader's process group filled all 32
    slots across a batch LTP run -> fork(): EAGAIN for every later
    test; isolated by probe124). */
 pr->lx_zombie = true;
 lx_orphan_register(pr->tid);
}
/* A-7: a dying process orphans its children: zombies among them go to
   the orphan reaper, living ones become parentless (ppid 0). */
static void lx_reparent_children(proc_t* pr){
 for(int i = 0; i < MAXPROCS; i++){
  if(procs[i].used && procs[i].linux && procs[i].lx_ppid == pr->tid){
   if(procs[i].lx_zombie) lx_orphan_register(procs[i].tid);
   procs[i].lx_ppid = 0;
  }
 }
}
/* A-7: fork — deep-copy the user half of the parent's page tables.
   Table pages and leaf pages are freshly allocated for the child and
   registered in its frame list (freed at reap); kernel-half entries are
   shared verbatim, exactly like a fresh spawn's tables. */
#define LX_PTE_FLAGS(e) ((e) & 0x8000000000000FFFULL)
/* o107: is (va, phys) one of the parent's shared-memfd pages? The phys
 * must match the slot's frame for that offset, so a stale record can
 * never turn an unrelated private page shared. */
static bool lx_mshm_covers(proc_t* par, u64 va, u64 phys){
 for(int i = 0; i < par->lx_nmshm; i++){
  u64 rva = par->lx_mshm_va[i];
  if(va >= rva && va < rva + par->lx_mshm_len[i]){
   lxmfd_t* m = &lx_mfds[par->lx_mshm_slot[i]];
   u64 idx = par->lx_mshm_off[i] / 4096 + (va - rva) / 4096;
   return idx < m->nframes && m->frames[idx] == phys;
  }
 }
 return false;
}
/* o120: is va inside a MAP_SHARED mapping of the parent (file-backed
 * via lx_shm, or any VMA recorded shared)? Deep-copying those pages
 * silently breaks every fork+shared-memory protocol: LTP's
 * tst_checkpoint has the parent futex-wait on a shared page that the
 * child signals - with private copies the child's store lands on a
 * page the parent never sees, the wait burns its full timeout, and
 * the results-aggregation channel dies with it (waitpid06-13,
 * creat07, hollow zero-result passes). */
static bool lx_shr_covers(proc_t* par, u64 va){
 for(int i = 0; i < par->lx_nshm; i++)
  if(va >= par->lx_shm_va[i] && va < par->lx_shm_va[i] + par->lx_shm_len[i]) return true;
 for(int i = 0; i < par->lx_nvma; i++)
  if(par->lx_vma_shr[i] && va >= par->lx_vma_va[i] && va < par->lx_vma_va[i] + par->lx_vma_len[i]) return true;
 return false;
}
/* o120: drop a frame from the owner's registry WITHOUT freeing it:
 * ownership moves to the shared mapping itself (the mshm precedent -
 * frames owned by the slot, not by any process). Bounded leak: one
 * frame per shared page per first sharing fork. */
static void lx_frame_orphan(proc_t* par, u64 phys){
 for(u32 i = 0; i < par->nframes; i++)
  if(par->frames[i] == phys){ par->frames[i] = par->frames[--par->nframes]; return; }
}
static u64 lx_copy_table(proc_t* ch, proc_t* par, u64 src_phys, int level, u64 va_base){
 u64 nt = proc_new_frame(ch);
 if(!nt) return 0;
 u64* st = (u64*)(uptr)src_phys;
 u64* dt = (u64*)(uptr)nt;
 for(int j = 0; j < 512; j++){
  u64 e = st[j];
  if(!(e & 1)) continue;
  if(!(e & 4)){
   dt[j] = e;                       /* supervisor entry: kernel-owned subtree (identity map, driver state) - share verbatim, NEVER privatize: the kernel and devices keep writing the real pages */
  } else if(level == 1){
   if(lx_mshm_covers(par, va_base + (u64)j * 4096, e & ~0xFFFULL)){ dt[j] = e; continue; }   /* o107: shared memfd page - inherit the PTE verbatim, the frame belongs to the slot */
   if(lx_shr_covers(par, va_base + (u64)j * 4096)){ dt[j] = e; lx_frame_orphan(par, e & ~0xFFFULL); continue; }   /* o120: MAP_SHARED page - inherit verbatim and orphan the frame from the parent's registry so neither reap frees it under the other */
   u64 np = proc_new_frame(ch);
   if(!np) return 0;
   u8* dst = (u8*)(uptr)np; const u8* src = (const u8*)(uptr)(e & ~0xFFFULL);
   for(int b = 0; b < 4096; b++) dst[b] = src[b];
   dt[j] = np | LX_PTE_FLAGS(e);
  } else if(e & 0x80ULL){
   dt[j] = e;                       /* large page: not used for user memory; share */
  } else {
   u64 sub = lx_copy_table(ch, par, e & ~0xFFFULL, level - 1, va_base + (u64)j * (1ULL << (level * 9 + 3)));
   if(!sub) return 0;
   dt[j] = sub | LX_PTE_FLAGS(e);
  }
 }
 return nt;
}
/* Duplicate one endpoint into the child's table at the same fd number,
   with the same refcount discipline as lx_dup_to. Sockets are shared
   but marked unowned in the child: the slot dies with the parent. */
static void lx_fork_dup_ep(proc_t* ch, int fd, const ep_t* oe){
 ep_t ne = *oe;
 if(ne.kind == EP_VFS){
  int nv = vfs_dup_fd(ne.vfd);
  if(nv >= 0){ ne.vfd = nv; ne.owned = 1; } else { ne.kind = EP_EMPTY; ne.vfd = -1; ne.owned = 0; }
 }
 else if(ne.kind == EP_PIPE_R) pipes[ne.pipe].readers++;
 else if(ne.kind == EP_PIPE_W) pipes[ne.pipe].writers++;
 else if(ne.kind == EP_PTYM && ne.vfd >= 0 && ne.vfd < LX_PTY_MAX) lx_ptys[ne.vfd].mrefs++;
 else if(ne.kind == EP_PTYS && ne.vfd >= 0 && ne.vfd < LX_PTY_MAX) lx_ptys[ne.vfd].srefs++;
 else if(ne.kind == EP_EPOLL && ne.vfd >= 0 && ne.vfd < 3) lx_epolls[ne.vfd].refs++;
 else if(ne.kind == EP_EVENTFD && ne.vfd >= 0 && ne.vfd < 4) lx_efds[ne.vfd].refs++;
 else if(ne.kind == EP_MEMFD && ne.vfd >= 0 && ne.vfd < LX_MFD_MAX) lx_mfds[ne.vfd].refs++;
 else if(ne.kind == EP_SIGNALFD && ne.vfd >= 0 && ne.vfd < 4) lx_sfds[ne.vfd].refs++;
 else if(ne.kind == EP_INOTIFY && ne.vfd >= 0 && ne.vfd < 3) lx_inos[ne.vfd].refs++;
 else if(ne.kind == EP_TIMERFD && ne.vfd >= 0 && ne.vfd < 4) lx_tfds[ne.vfd].refs++;
 else if(ne.kind == EP_UNIX && ne.vfd >= 0 && ne.vfd < UPAIR_MAX){ u64 lf = spin_lock(&ux_lock); upairs[ne.vfd].refs[ne.pipe & 1]++; spin_unlock(&ux_lock, lf); }
 else if(ne.kind == EP_UX && ne.vfd >= 0 && ne.vfd < UX_MAX){ u64 lf = spin_lock(&ux_lock); uxs[ne.vfd].refs++; spin_unlock(&ux_lock, lf); }
 else if(ne.kind == EP_NL && ne.vfd >= 0 && ne.vfd < NL_MAX){ u64 lf = spin_lock(&nl_lock); nls[ne.vfd].refs++; spin_unlock(&nl_lock, lf); }
 else if(ne.kind == EP_SOCK_TCP) net_tcp_slot_ref(ne.vfd);   /* o98: slots are refcounted now; the old owned=0 hack freed the listener when the daemonize parent exited (nginx: Connection refused) */
 else if(ne.kind == EP_SOCK_UDP) net_udp_sock_ref(ne.vfd);
 ch->ep[fd] = ne;
}
/* o126: the CLONE_THREAD path of clone(56), parameterized so
 * clone3(435) can drive it too (clone3 passes stack TOP computed
 * from base+size, and tid pointers / tls from its args struct). */
static int lx_clone_thread(proc_t* pr, frame* f, u64 flags, u64 stack_top, u64 ptid_va, u64 ctid_va, u64 tls){
 lxthr_t* slot = lx_thr_claim(pr, -1);   /* o90: claim the slot at find time. N5/D1: via lx_thr_claim; the real tid is filled in below once the sched thread exists (all other fields the old code set are re-set below from the creator/flags, as before) */
 if(!slot) return -11;
 void* ks = kmalloc(LX_KSTACK_BYTES);
 if(!ks){ slot->used = false; return -12; }
 u64 uf[22]; const u64* fw = (const u64*)(const void*)f;
 for(int i = 0; i < 22; i++) uf[i] = fw[i];
 uf[14] = 0;                                                 /* child rax = 0 */
 if(stack_top) uf[20] = stack_top;                           /* child stack */
 void* t = thread_create_frame("lxthr", uf, pr->pml4);
 if(!t){ kfree(ks); slot->used = false; return -12; }
 int ntid = thread_index(t);
 slot->tid = ntid; slot->kstack = ks;
 { lxthr_t* cplt = lx_thr_find(sched_current_tid()); slot->sigmask = cplt ? cplt->sigmask : 0; slot->sigpend_t = 0; slot->sigsp = 0; slot->susp_pend = false; }   /* o90: clone inherits the creator's mask */
 slot->ctid = (flags & 0x200000) ? ctid_va : 0;               /* CLONE_CHILD_CLEARTID */
 { lxthr_t* plt = lx_thr_find(sched_current_tid());
   slot->fs = (flags & 0x80000) ? tls : (plt ? plt->fs : pr->lx_fs); }   /* CLONE_SETTLS */
 if((flags & 0x100000) && ptid_va && lx_range_ok(pr, ptid_va, 4) && !lx_buf_denied(pr, ptid_va, 4, true)) *(u32*)(uptr)ptid_va = (u32)ntid;    /* PARENT_SETTID */   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
 if((flags & 0x1000000) && ctid_va && lx_range_ok(pr, ctid_va, 4) && !lx_buf_denied(pr, ctid_va, 4, true)) *(u32*)(uptr)ctid_va = (u32)ntid;  /* CHILD_SETTID */   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
 sched_set_lx_sp(ntid, (u64)(uptr)ks + LX_KSTACK_BYTES);
 sched_thread_release(ntid);
 return ntid;
}

static int lx_fork_impl(proc_t* par, frame* f, u64 flags, u64 ptid_va, u64 ctid_va, u64 stack){
 proc_t* ch = 0;
 for(int i = 0; i < MAXPROCS; i++) if(!procs[i].used){ ch = &procs[i]; break; }
 if(!ch){ process_reap_detached(); for(int i = 0; i < MAXPROCS; i++) if(!procs[i].used){ ch = &procs[i]; break; } }   /* o104: sweep orphaned zombies and retry before failing with EAGAIN */
 if(!ch) return -11;   /* o104: was EAGAIN + [CAP] debug during the slot-leak hunt (now stripped) */
 ch->nframes = 0; ch->pml4 = 0; ch->tid = -1; ch->used = true; ch->plen = 0;
 ch->pml4 = proc_new_frame(ch);
 if(!ch->pml4){ ch->used = false; return -12; }
 u64* dp4 = (u64*)(uptr)ch->pml4;
 const u64* sp4 = (const u64*)(uptr)par->pml4;
 for(int i = 256; i < 512; i++) dp4[i] = sp4[i];            /* kernel half: shared */
 for(int i = 0; i < 256; i++){
  u64 e = sp4[i];
  if(!(e & 1)) continue;
  if(!(e & 4)){ dp4[i] = e; continue; }   /* supervisor slot (kernel identity): share */
  u64 nt = lx_copy_table(ch, par, e & ~0xFFFULL, 3, (u64)i << 39);
  if(!nt){ proc_free_frames(ch); ch->used = false; return -12; }
  dp4[i] = nt | LX_PTE_FLAGS(e);
 }
 ch->linux = true;
 ch->entry = par->entry;
 ch->lx_phdr = par->lx_phdr; ch->lx_phnum = par->lx_phnum;
 ch->lx_interp_base = par->lx_interp_base; ch->lx_exe_entry = par->lx_exe_entry;
 for(int i = 0; i < (int)sizeof(ch->lx_path); i++) ch->lx_path[i] = par->lx_path[i];   /* o228 */
 for(int i = 0; i < 64; i++) ch->lx_exe[i] = par->lx_exe[i];
 for(int i = 0; i < (int)sizeof(ch->cwd); i++) ch->cwd[i] = par->cwd[i];   /* o228: full wide copy */
 for(int i = 0; i < 128; i++) ch->lx_root[i] = par->lx_root[i];
 ch->lx_brk = par->lx_brk; ch->lx_brk_cur = par->lx_brk_cur; ch->lx_brk_cap = par->lx_brk_cap; ch->lx_stack_pages = par->lx_stack_pages;
 ch->lx_mmap_next = par->lx_mmap_next;
 ch->lx_nfva = par->lx_nfva; for(int i = 0; i < 256; i++){ ch->lx_fva_va[i] = par->lx_fva_va[i]; ch->lx_fva_len[i] = par->lx_fva_len[i]; }   /* o108: the child's VA free list mirrors the parent's at the fork instant (same page-table state) */
 ch->lx_nshm = 0;   /* o90/o120: shared-mapping RECORDS are not inherited (the parent stays the write-back flusher), but since o120 the PTEs of shared pages ARE inherited verbatim - the mapping is genuinely shared now; only the flush bookkeeping stays with the parent */
 ch->lx_nmshm = par->lx_nmshm; for(int i = 0; i < 8; i++){ ch->lx_mshm_va[i] = par->lx_mshm_va[i]; ch->lx_mshm_len[i] = par->lx_mshm_len[i]; ch->lx_mshm_slot[i] = par->lx_mshm_slot[i]; ch->lx_mshm_off[i] = par->lx_mshm_off[i]; }   /* o107: memfd shared mappings ARE inherited as shared - lx_copy_table kept their PTEs verbatim */
 ch->bnd_va = par->bnd_va; ch->bnd_len = par->bnd_len; ch->bnd_cur = -1; ch->bnd_looper = false; ch->bnd_slotmask = 0; ch->bnd_nh = par->bnd_nh; for(int hi = 0; hi < par->bnd_nh; hi++) ch->bnd_hobj[hi] = par->bnd_hobj[hi];   /* A-8: child inherits the map registration (pages were deep-copied), not the parent's in-flight delivery; stage 2: handle table copies too */
 ch->lx_nrsv = par->lx_nrsv;
 for(int i = 0; i < par->lx_nrsv && i < 512; i++){ ch->lx_rsv_va[i] = par->lx_rsv_va[i]; ch->lx_rsv_len[i] = par->lx_rsv_len[i]; ch->lx_rsv_prot[i] = par->lx_rsv_prot[i]; }   /* o109: rsv array is 512, the old 64 cap left records 64..nrsv-1 stale in the child (vma array is genuinely 64, its copy is correct) */
 ch->lx_nvma = par->lx_nvma;
 for(int i = 0; i < 64; i++){ ch->lx_vma_va[i] = par->lx_vma_va[i]; ch->lx_vma_len[i] = par->lx_vma_len[i]; ch->lx_vma_maxp[i] = par->lx_vma_maxp[i]; ch->lx_vma_shr[i] = par->lx_vma_shr[i]; }
 ch->lx_umask = par->lx_umask; ch->lx_rlim_fsize = par->lx_rlim_fsize;
 ch->lx_ws_row = par->lx_ws_row; ch->lx_ws_col = par->lx_ws_col;
 ch->lx_termios_set = par->lx_termios_set; for(int i = 0; i < 36; i++) ch->lx_termios[i] = par->lx_termios[i];
 ch->lx_low = par->lx_low; ch->lx_stack_top = par->lx_stack_top;
 { lxthr_t* plt = lx_thr_find(sched_current_tid()); ch->lx_fs = plt ? plt->fs : par->lx_fs; }
 ch->lx_tid_addr = 0;
 ch->lx_pgid = par->lx_pgid; ch->lx_sid = par->lx_sid;
 ch->lx_ruid = par->lx_ruid; ch->lx_euid = par->lx_euid; ch->lx_suid = par->lx_suid; ch->lx_rgid = par->lx_rgid; ch->lx_egid = par->lx_egid; ch->lx_sgid = par->lx_sgid;   /* o104: credentials inherit across fork */
 ch->lx_ppid = (flags & 0x8000) ? par->lx_ppid : par->tid; ch->lx_wstatus = 0; ch->lx_zombie = false;   /* o126: CLONE_PARENT - child is parented to the caller's parent */
 ch->lx_sigpend = 0;   /* child main thread's mask/stash are set at its lxthr registration below */
 for(int wi = 0; wi < 3; wi++){ ch->lx_it[wi].active = false; ch->lx_it[wi].expiry = 0; ch->lx_it[wi].interval = 0; }   /* o96: interval/POSIX timers are not inherited across fork (POSIX) */
 for(int pi = 0; pi < 8; pi++) ch->lx_pt[pi].used = false;
 for(int si = 0; si < 65; si++){
  ch->lx_sighand[si] = par->lx_sighand[si];
  ch->lx_sigact_flags[si] = par->lx_sigact_flags[si];
  ch->lx_sigact_restorer[si] = par->lx_sigact_restorer[si];
  ch->lx_sigact_mask[si] = par->lx_sigact_mask[si];
 }
 if(flags & 0x100000000ULL) for(int si = 0; si < 65; si++){ ch->lx_sighand[si] = 0; ch->lx_sigact_flags[si] = 0; ch->lx_sigact_restorer[si] = 0; ch->lx_sigact_mask[si] = 0; }   /* o126: CLONE_CLEAR_SIGHAND (glibc posix_spawn via clone3) - handlers reset to SIG_DFL in the child */
 for(int i = 0; i < (par->lx_stack_pages ? (int)par->lx_stack_pages : (int)USER_STACK_PAGES); i++){                  /* stack page phys: child's own copies */
  u8* p = proc_va_ptr(ch, ch->lx_stack_top - (u64)(i + 1) * 4096ULL);
  ch->lx_stack_phys[i] = p ? ((u64)(uptr)p & ~0xFFFULL) : 0;
 }
 for(int i = 0; i < 1024; i++){
  if(par->ep[i].kind) lx_fork_dup_ep(ch, i, &par->ep[i]);
  else { ch->ep[i].kind = EP_EMPTY; ch->ep[i].vfd = -1; ch->ep[i].pipe = 0; ch->ep[i].owned = 0; ch->ep[i].cx = 0; }
 }
 ch->lx_kstack = kmalloc(LX_KSTACK_BYTES);
 if(!ch->lx_kstack){ proc_free_frames(ch); ch->used = false; return -12; }
 u64 uf[22]; const u64* fw = (const u64*)(const void*)f;
 for(int i = 0; i < 22; i++) uf[i] = fw[i];
 uf[14] = 0;                                                /* child returns 0 */
 if(stack) uf[20] = stack;                                  /* o91: honor the clone child_stack. glibc's posix_spawn (clone3 refused -> clone fallback) hands the child a prepared scratch stack whose top holds the trampoline fn/arg the child stub pops before doing anything; ignoring it resumed the child on the parent's rsp and the stub popped zeros - fixed-rip NULL deref, every Rust std spawn died pre-execve while plain fork (stack=0) and Go's register-based child were unaffected. */
 void* t = thread_create_frame("lxfork", uf, ch->pml4);
 if(!t){ proc_free_frames(ch); kfree(ch->lx_kstack); ch->lx_kstack = 0; ch->used = false; return -12; }
 ch->tid = thread_index(t);
 if(flags & 0x4000000ULL){ int nu = lx_uts_clone_new(par); if(nu >= 0) ch->lx_uts = nu; else { ch->lx_uts = par->lx_uts; lx_uts_get(ch->lx_uts); } }   /* o144: CLONE_NEWUTS - private copy (pool full: share the parent's ns rather than fail the fork or land in the initial ns) */
 else { ch->lx_uts = par->lx_uts; lx_uts_get(ch->lx_uts); }   /* o144: share the parent's UTS ns */
 if(flags & 0x20000ULL){ int nu = lx_mnt_clone_new(par); if(nu >= 0) ch->lx_mnt = nu; else { ch->lx_mnt = par->lx_mnt; lx_mnt_get(ch->lx_mnt); } }   /* o145: CLONE_NEWNS - private copy of the bind table (pool full: share) */
 else { ch->lx_mnt = par->lx_mnt; lx_mnt_get(ch->lx_mnt); }   /* o145: share the parent's mount ns */
 { lxthr_t* fplt = lx_cur_thr(); lxthr_t* flt = lx_thr_claim(ch, ch->tid); if(flt){ flt->fs = ch->lx_fs; flt->sigmask = fplt ? fplt->sigmask : 0; } }   /* o90: child main thread inherits the forking thread's mask (Linux clone rule). N5/D1: via lx_thr_claim, same silent-failure behavior */
 if((flags & 0x100000) && ptid_va && lx_range_ok(par, ptid_va, 4) && !lx_buf_denied(par, ptid_va, 4, true)) *(u32*)(uptr)ptid_va = (u32)ch->tid;   /* CLONE_PARENT_SETTID */   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
 if((flags & 0x1000000) && ctid_va){ u32 v = (u32)ch->tid; proc_write_bytes(ch, ctid_va, &v, 4); }          /* CLONE_CHILD_SETTID */
 if(flags & 0x200000) ch->lx_tid_addr = ctid_va;                                                                /* CLONE_CHILD_CLEARTID */
 sched_set_lx_sp(ch->tid, (u64)(uptr)ch->lx_kstack + LX_KSTACK_BYTES);
 sched_thread_release(ch->tid);
 return ch->tid;
}

/* KCAN/HWM: report the deepest stack usage of a dying process's lx
   kstack (pattern-painted at sched_set_lx_sp). Sizes the stack and
   keeps watch for paths that eat the whole allocation. */
static void lx_kstack_hwm(proc_t* pr){
 if(!pr->lx_kstack) return;
 u64* b = (u64*)(uptr)pr->lx_kstack;
 u64 i = 2; /* skip canary */
 while(i < LX_KSTACK_BYTES/8 && b[i] == 0xA5A5A5A5A5A5A5A5ULL) i++;
 serial_text("[HWM] tid="); serial_hex32((u32)pr->tid);
 serial_text(" kstack used="); serial_hex64(LX_KSTACK_BYTES - i*8);
 serial_text(" of "); serial_hex64(LX_KSTACK_BYTES); serial_text("\r\n");
}
/* o96: getdents64 emit callback for the single-pass vfs_list_scan.
 * Writes one linux_dirent64 record per entry; stops (returns false)
 * when the next record would not fit. ovf marks "first record does
 * not fit at all" -> caller answers EINVAL, as the old loop did. */
struct lx_dent_ctx { u8* out; u64 cap; u64 done; u32 n; bool ovf; };
static bool lx_dent_emit(void* p, const char* nm, u64 esz, bool isd, u64 eino, u8 dt, u32 idx){
 (void)esz; (void)isd;
 struct lx_dent_ctx* c = (struct lx_dent_ctx*)p;
 int nl = 0; while(nl < 63 && nm[nl]) nl++;
 u64 rl = (19 + (u64)nl + 1 + 7) & ~7ULL;
 if(c->done + rl > c->cap){ if(c->n == 0) c->ovf = true; return false; }
 u8* r = c->out + c->done;
 *(u64*)(r + 0) = eino ? eino : (u64)(idx + 2);   /* real inode on ext2 (o80); pseudo-ino fallback elsewhere */
 *(u64*)(r + 8) = (u64)(idx + 1);                 /* d_off: cookie of the next entry */
 *(u16*)(r + 16) = (u16)rl; r[18] = dt;
 for(int i = 0; i < nl; i++) r[19 + i] = (u8)nm[i];
 r[19 + nl] = 0;
 c->done += rl; c->n++;
 return true;
}
/* ---- o104: POSIX + OFD byte-range locks (fcntl F_GETLK/F_SETLK/
 * F_SETLKW and F_OFD_*). These used to fall through to a fake success:
 * contention was never reported and GETLK never named a holder, which
 * failed the entire LTP fcntl family (26 of o103's 30 FAILs). Owner
 * identity: POSIX locks key on the process (tid), OFD locks on the
 * open description (vfd); the two kinds conflict with each other
 * because their owner tokens never compare equal, as on Linux. File
 * identity is the canonical path (hard-link aliases diverge from
 * inode keying - documented boundary). Ranges are [start, end),
 * end == ~0ULL means to infinity (l_len == 0). ---- */
#define LX_NLOCK 192
typedef struct { bool used; bool ofd; int vfd; int tid; int type; u64 start; u64 end; char path[96]; } lx_lock_t;
static lx_lock_t lx_locks[LX_NLOCK];
static int lx_lkw_tid[32], lx_lkw_on[32];   /* SETLKW wait-for edges (tid -> holder tid) for EDEADLK */
static bool lk_seq(const char* a, const char* b){ int i = 0; while(a[i] && b[i]){ if(a[i] != b[i]) return false; i++; } return a[i] == b[i]; }
static bool lk_same_owner(const lx_lock_t* a, const lx_lock_t* b){
 if(a->ofd != b->ofd) return false;
 return a->ofd ? (a->vfd == b->vfd) : (a->tid == b->tid);
}
static lx_lock_t* lk_conflict(const char* path, bool ofd, int vfd, int tid, int type, u64 start, u64 end){
 lx_lock_t me; me.ofd = ofd; me.vfd = vfd; me.tid = tid;
 for(int i = 0; i < LX_NLOCK; i++){
  lx_lock_t* l = &lx_locks[i];
  if(!l->used || !lk_seq(l->path, path)) continue;
  if(lk_same_owner(l, &me)) continue;
  if(start >= l->end || l->start >= end) continue;
  if(type == 1 || l->type == 1) return l;   /* a write on either side conflicts */
 }
 return 0;
}
static lx_lock_t* lk_conflict_sorted(const char* path, bool ofd, int vfd, int tid, int type, u64 start, u64 end){
 /* F_GETLK reports the conflicting lock with the LOWEST start (kernel
    keeps the per-file lock list start-ordered; table order here is
    allocation order, which named the later-inserted reader lock over
    an earlier writer in fcntl21 block 3). */
 lx_lock_t me; me.ofd = ofd; me.vfd = vfd; me.tid = tid;
 lx_lock_t* best = 0;
 for(int i = 0; i < LX_NLOCK; i++){
  lx_lock_t* l = &lx_locks[i];
  if(!l->used || !lk_seq(l->path, path)) continue;
  if(lk_same_owner(l, &me)) continue;
  if(start >= l->end || l->start >= end) continue;
  if(type != 1 && l->type != 1) continue;
  if(!best || l->start < best->start || (l->start == best->start && l->type == 1)) best = l;
 }
 return best;
}
static int lk_apply(const char* path, bool ofd, int vfd, int tid, int type, u64 start, u64 end){
 /* remove/split the owner's own overlapping coverage first */
 for(int i = 0; i < LX_NLOCK; i++){
  lx_lock_t* l = &lx_locks[i];
  if(!l->used || !lk_seq(l->path, path)) continue;
  lx_lock_t me; me.ofd = ofd; me.vfd = vfd; me.tid = tid;
  if(!lk_same_owner(l, &me)) continue;
  if(start >= l->end || l->start >= end) continue;
  if(l->start >= start && l->end <= end){ l->used = false; continue; }
  if(l->start < start && l->end > end){   /* spans both sides: split */
   int j = -1;
   for(int k = 0; k < LX_NLOCK; k++) if(!lx_locks[k].used){ j = k; break; }
   if(j < 0) return -37;                 /* ENOLCK */
   lx_locks[j] = *l;
   lx_locks[j].start = end;
   l->end = start;
   continue;
  }
  if(l->start < start) l->end = start; else l->start = end;
 }
 if(type == 2) return 0;                   /* F_UNLCK: removal only */
 int j = -1;
 for(int k = 0; k < LX_NLOCK; k++) if(!lx_locks[k].used){ j = k; break; }
 if(j < 0) return -37;
 lx_lock_t* n = &lx_locks[j];
 n->used = true; n->ofd = ofd; n->vfd = vfd; n->tid = tid; n->type = type; n->start = start; n->end = end;
 int pi = 0; while(path[pi] && pi < 95){ n->path[pi] = path[pi]; pi++; } n->path[pi] = 0;
 return 0;
}
static void lx_locks_close_file(proc_t* pr, const char* path, int vfd){
 for(int i = 0; i < LX_NLOCK; i++){
  lx_lock_t* l = &lx_locks[i];
  if(!l->used || !lk_seq(l->path, path)) continue;
  if(!l->ofd && l->tid == pr->tid) l->used = false;   /* POSIX: closing ANY fd of the owner on this file drops its locks */
  if(l->ofd && l->vfd == vfd) l->used = false;        /* OFD: the description is gone */
 }
}
static void lk_wait_set(int tid, int on){
 for(int i = 0; i < 32; i++) if(lx_lkw_tid[i] == tid){ lx_lkw_on[i] = on; return; }
 if(on) for(int i = 0; i < 32; i++) if(!lx_lkw_tid[i]){ lx_lkw_tid[i] = tid; lx_lkw_on[i] = on; return; }
}
static bool lk_deadlocked(int me, int owner){
 int cur = owner;
 for(int step = 0; step < 32; step++){
  if(cur == me) return true;
  int nxt = 0;
  for(int i = 0; i < 32; i++) if(lx_lkw_tid[i] == cur) nxt = lx_lkw_on[i];
  if(!nxt) return false;
  cur = nxt;
 }
 return true;
}
/* o104: file leases (F_SETLEASE/F_GETLEASE). A lease is keyed by path;
   the holder is one open file description. Grant rules follow Linux:
   a write lease needs a write-capable fd and no other opens of the
   file; a read lease is blocked by write opens and by a write lease.
   Lease BREAKING on conflicting opens is not modeled (no test in the
   subset exercises it); grants and queries are exact. */
typedef struct { bool used; char path[96]; int vfd; int tid; int type; bool brk_sent; int brk_acc; bool brk_trunc; } lx_lease_t;   /* o128: brk_* = the pending breaker's demand while an episode is open (brk_sent: SIGIO already delivered) */
static lx_lease_t lx_leases[16];
static bool lx_path_eq(const char* a, const char* b){ int i = 0; while(a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static void lx_leases_close_file(proc_t* pr, const char* path, int vfd){
 (void)pr;
 for(int i = 0; i < 16; i++) if(lx_leases[i].used && lx_leases[i].vfd == vfd && lx_path_eq(lx_leases[i].path, path)) lx_leases[i].used = false;
}
static long lx_fcntl_lease(proc_t* pr, int fd, int cmd, long arg){
 ep_t* e = &pr->ep[fd];
 if(e->kind != EP_VFS) return cmd == 1025 ? 2 : -22;
 const char* path = vfs_fd_path(e->vfd);
 if(!path) return -9;
 if(cmd == 1025){   /* F_GETLEASE */
  for(int i = 0; i < 16; i++) if(lx_leases[i].used && lx_path_eq(lx_leases[i].path, path)) return lx_leases[i].type;
  return 2;   /* F_UNLCK */
 }
 int type = (int)arg;
 if(type == 2){ lx_leases_close_file(pr, path, e->vfd); return 0; }   /* F_UNLCK */
 if(type != 0 && type != 1) return -22;
 if(type == 0){ int sacc = vfs_fd_flags(e->vfd); if(sacc >= 0 && ((sacc & 3) == 1 || (sacc & 3) == 2)) return -11; }   /* o128: an F_RDLCK lease is denied while i_writecount > 0 - and the caller's OWN write-mode open already makes it 1 (fcntl27 opens O_RDWR/O_WRONLY then expects EAGAIN) */
 if(type == 0){   /* o128: downgrade of a write lease while a break episode is open: only a read-only breaker may be satisfied by downgrading; a writer/truncator demands full release, so the downgrade fails with EAGAIN (fcntl33) */
  for(int i = 0; i < 16; i++){
   lx_lease_t* L = &lx_leases[i];
   if(L->used && L->vfd == e->vfd && L->tid == pr->tid && L->type == 1 && L->brk_sent && (L->brk_trunc || L->brk_acc != 0)) return -11;
  }
 }
 /* o104: no access-mode gate on lease type - Linux grants a F_WRLCK lease on an O_RDONLY fd (LTP fcntl25 does exactly that); conflicts with other opens are what gates grants. */
 for(int i = 0; i < 16; i++){
  lx_lease_t* L = &lx_leases[i];
  if(L->used && L->vfd != e->vfd && lx_path_eq(L->path, path) && (type == 1 || L->type == 1)) return -11;   /* EAGAIN */
 }
 for(int pi = 0; pi < MAXPROCS; pi++){
  proc_t* P = &procs[pi];
  if(!P->used) continue;
  for(int fi = 0; fi < 1024; fi++){
   ep_t* oe = &P->ep[fi];
   if(oe->kind != EP_VFS || oe->vfd == e->vfd) continue;
   const char* op = vfs_fd_path(oe->vfd);
   if(!op || !lx_path_eq(op, path)) continue;
   if(type == 1) return -11;                                  /* write lease: must be the only opener (fcntl32) */
   int oacc = vfs_fd_flags(oe->vfd) & 3;
   if(oacc == 1 || oacc == 2) return -11;                     /* read lease vs a write open */
  }
 }
 int slot = -1;
 for(int i = 0; i < 16; i++) if(lx_leases[i].used && lx_leases[i].vfd == e->vfd && lx_path_eq(lx_leases[i].path, path)) slot = i;
 if(slot < 0) for(int i = 0; i < 16; i++) if(!lx_leases[i].used){ slot = i; break; }
 if(slot < 0) return -11;
 lx_lease_t* L = &lx_leases[slot];
 L->used = true; L->vfd = e->vfd; L->tid = pr->tid; L->type = type; L->brk_sent = false;
 { int i = 0; while(path[i] && i < 95){ L->path[i] = path[i]; i++; } L->path[i] = 0; }
 return 0;
}
/* o128: lease breaking (fcntl33). When another process opens a
   leased file in a conflicting mode (or truncates it), the kernel
   sends the holder SIGIO and the conflicting operation waits until
   the holder releases the lease, or lease_break_time seconds pass
   and the lease is broken forcibly. Mirrors the SETLKW wait shape. */
static long lx_lease_break_wait(proc_t* pr, const char* path, int acc, bool is_trunc){
 u64 deadline = 0;
 for(;;){
  lx_lease_t* hit = 0;
  for(int i = 0; i < 16; i++){
   lx_lease_t* L = &lx_leases[i];
   if(!L->used || L->tid == pr->tid || !lx_path_eq(L->path, path)) continue;
   if(is_trunc || L->type == 1 || acc != 0){ hit = L; break; }   /* write lease: any open conflicts; read lease: write opens + truncate conflict */
  }
  if(!hit) return 0;
  if(!hit->brk_sent){
   hit->brk_sent = true; hit->brk_acc = acc; hit->brk_trunc = is_trunc;
   proc_t* holder = proc_by_tid(hit->tid);
   if(holder && holder->linux) lx_raise(holder, 29);   /* SIGIO */
   deadline = sched_ticks_count() + (u64)(lx_lease_break_time > 0 ? lx_lease_break_time : 45) * 100;
  }
  if(sched_ticks_count() >= deadline){ hit->used = false; return 0; }   /* break time elapsed: the kernel breaks the lease and the operation proceeds */
  if(lx_eintr_pending(pr)) return -4;
  thread_sleep_ticks(1);
 }
}
static long lx_fcntl_lock(proc_t* pr, int fd, int cmd, u64 uva){
 /* o128: kernel order is fget (done by the caller: closed fd -> EBADF),
    then copy + validate the flock (EFAULT, then EINVAL for a bad type
    or whence), and only then the file-type check (EBADF). fcntl13
    exercises exactly this precedence on fd 1 (a pipe): NULL flock ->
    EFAULT, bad whence -> EINVAL, both before EBADF. */
 if(!lx_range_ok(pr, uva, 32)) return -14;
 u8* bp = proc_va_ptr(pr, uva);
 if(!bp) return -14;
 if(lx_buf_denied(pr, uva, 32, false)) return -14;   /* o128: tst_get_bad_addr is a PROT_NONE page INSIDE the numeric range - reading the flock through it must EFAULT, not silently read zeros and fall through to EBADF (fcntl13) */
 short type = *(short*)(bp + 0);
 short whence = *(short*)(bp + 2);
 long long lstart = *(long long*)(bp + 8);
 long long llen = *(long long*)(bp + 16);
 bool ofd = (cmd >= 36);
 bool wait_ = (cmd == 7 || cmd == 38);
 if(type < 0 || type > 2) return -22;
 if(cmd == 5 || cmd == 36){ if(type == 2) return -22; }
 if(whence < 0 || whence > 2) return -22;
 ep_t* e = &pr->ep[fd];
 if(e->kind != EP_VFS) return -9;
 const char* path = vfs_fd_path(e->vfd);
 if(!path) return -9;
 u64 base = 0;
 if(whence == 1){ long p = vfs_lseek(e->vfd, 0, 1); base = p > 0 ? (u64)p : 0; }
 else if(whence == 2){ vfs_stat_t st; if(vfs_stat(path, &st) == 0) base = st.size; }
 else if(whence != 0) return -22;
 long long s = (long long)base + lstart;
 if(s < 0) return -22;
 if(llen < 0) return -22;
 u64 start = (u64)s;
 u64 end = (llen == 0) ? ~0ULL : start + (u64)llen;
 if(end < start) end = ~0ULL;
 int vf = vfs_fd_flags(e->vfd);
 int acc = vf >= 0 ? (vf & 3) : 2;
 if(cmd == 5 || cmd == 36){                /* GETLK */
  if(lx_buf_denied(pr, uva, 32, true)) return -14;   /* o128: the result is written back - a write-denied buffer is EFAULT too */
  lx_lock_t* c = lk_conflict_sorted(path, ofd, e->vfd, pr->tid, type, start, end);
  if(c){
   *(short*)(bp + 0) = (short)c->type;
   *(short*)(bp + 2) = 0;
   *(long long*)(bp + 8) = (long long)c->start;
   *(long long*)(bp + 16) = (c->end == ~0ULL) ? 0 : (long long)(c->end - c->start);
   *(int*)(bp + 24) = c->tid;
  } else {
   *(short*)(bp + 0) = 2;                  /* o128: no conflict - the kernel rewrites ONLY l_type; l_pid/l_start/l_len stay as the caller passed them (fcntl05 passes its own pid in and expects it back) */
  }
  return 0;
 }
 if(type == 0 && acc == 1) return -9;       /* read lock needs a reading fd */
 if(type == 1 && acc == 0) return -9;       /* write lock needs a writing fd */
 if(type == 2) return lk_apply(path, ofd, e->vfd, pr->tid, 2, start, end);   /* o128: F_UNLCK is pure removal - it must never go through conflict detection. The old code routed it through the SETLK wait loop, so an unlock overlapping another process's lock returned EAGAIN and the lock stayed: fcntl17's child1 "unlock" silently failed, child3 kept waiting on child1, and the 2<->3 deadlock never formed (alarm, not EDEADLK). */
 for(;;){
  lx_lock_t* c = lk_conflict(path, ofd, e->vfd, pr->tid, type, start, end);
  if(!c){ lk_wait_set(pr->tid, 0); return lk_apply(path, ofd, e->vfd, pr->tid, type, start, end); }
  if(!wait_){ return -11; }                 /* EAGAIN */
  if(lk_deadlocked(pr->tid, c->tid)){ lk_wait_set(pr->tid, 0); return -35; }   /* EDEADLK */
  lk_wait_set(pr->tid, c->tid);
  if(lx_eintr_pending(pr)){ lk_wait_set(pr->tid, 0); return -4; }              /* EINTR */
  thread_sleep_ticks(1);
 }
}
/* o104: FASYNC - a successful pipe write raises the read end's chosen
   signal (F_SETSIG, default SIGIO) on its owner (F_SETOWN pid/pgrp, or
   the holding process). fcntl31's whole protocol stands on this. */
/* o128: the one writable synth file - /proc/sys/fs/lease-break-time.
   Shared by write(2) and writev(2): musl's stdio flush goes through
   writev, and the missing EP_SYNTH writev case was the EBADF that
   broke fcntl33's SAFE_FILE_PRINTF at fclose. */
static long lx_synth_write(ep_t* e, const u8* wp, u64 n){
 if((e->vfd & 0xFF) != 18) return -22;
 int v = 0;
 for(u64 i = 0; i < n && wp[i] >= '0' && wp[i] <= '9'; i++) v = v * 10 + (wp[i] - '0');
 if(n) lx_lease_break_time = v;
 return (long)n;
}
static void lx_fasync_notify_pipe(int idx){
 if(!pipes[idx].fasync) return;
 for(int pi = 0; pi < MAXPROCS; pi++){
  proc_t* P = &procs[pi];
  if(!P->used || !P->linux) continue;
  for(int fi = 0; fi < 1024; fi++){
   ep_t* oe = &P->ep[fi];
   if(oe->kind != EP_PIPE_R || oe->pipe != idx || !oe->asy) continue;
   int sig = oe->asig ? oe->asig : 29;   /* SIGIO */
   if(oe->own > 0){ proc_t* t = proc_by_tid(oe->own); if(t && t->linux) lx_raise(t, sig); }
   else if(oe->own < 0){ for(int qi = 0; qi < MAXPROCS; qi++){ proc_t* t = &procs[qi]; if(t->used && t->linux && t->lx_pgid == -oe->own) lx_raise(t, sig); } }
   else lx_raise(P, sig);
  }
 }
}
static void lx_dispatch_inner(frame* f){
 proc_t* pr = proc_by_tid(sched_current_tid());
 if(!pr || !pr->linux){ f->rax = (u64)-38; return; }
 { lxthr_t* lt = lx_thr_find(sched_current_tid()); lx_set_fs(lt ? lt->fs : pr->lx_fs); }   /* per-thread TLS (O49) */
 switch(f->rax){
  case 0: {                                  /* read(fd, buf, len) */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }   /* o120: fd validity (EBADF) is judged before the buffer (EFAULT) - read02 pairs a bad fd with a bad buffer and expects EBADF */
   if(pr->ep[fd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH fds have no content access (open13) */
   if(f->rdx && !lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }   /* o120: len==0 skips the range check - write02/read02 call write(fd, NULL, 0) and Linux answers 0 */
   if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   /* o120: read destination must not be a recorded PROT_NONE region */
   if(pr->ep[fd].kind == EP_PTYM || pr->ep[fd].kind == EP_PTYS){ f->rax = (u64)lx_pty_read(pr, &pr->ep[fd], (u8*)(uptr)f->rsi, f->rdx); return; }   /* o123 */
   if(pr->ep[fd].kind == EP_PIPE_R){          /* A-7 fix: pipes are valid on ANY fd (dup2 puts them on 0/1/2); the old fd>=3 gate made pipeline stdin EBADF */
    pipe_t* pp = &pipes[pr->ep[fd].pipe];
    if(pr->ep[fd].nb){ f->rax = (u64)pipe_read(pp, (u8*)(uptr)f->rsi, f->rdx); if((long)f->rax == -3) f->rax = (u64)-11; return; }
    for(;;){ long r = pipe_read(pp, (u8*)(uptr)f->rsi, f->rdx); if(r != -3){ f->rax = (u64)r; return; } if(lx_eintr_pending(pr) /* SIGCHLD alone never EINTRs (as in wait4) */){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   ep_t* e = &pr->ep[fd];
   if(e->kind == EP_KBD){ f->rax = (u64)lx_kbd_fill(pr, e, (u8*)(uptr)f->rsi, f->rdx); return; }
   if(e->kind == EP_TTY && e->owned){ f->rax = (u64)lx_kbd_fill(pr, e, (u8*)(uptr)f->rsi, f->rdx); return; }   /* A-4: /dev/tty fd reads the keyboard */
   if(e->kind == EP_VFS){ int vf = vfs_fd_flags(e->vfd); if(vf >= 0 && (vf & 3) == 1){ f->rax = (u64)-9; return; } f->rax = (u64)vfs_read(e->vfd, (void*)(uptr)f->rsi, f->rdx); return; }   /* o120: read on an O_WRONLY fd is EBADF (creat01: the creat() fd accepted reads) */
   if(e->kind == EP_SOCK_TCP){
    f->rax = (u64)lx_tcp_recv_wait(pr, e, (u8*)(uptr)f->rsi, (u32)f->rdx, false); return;   /* o225 */
   }
   if(e->kind == EP_SOCK_UDP){
    f->rax = (u64)lx_udp_recv_wait(pr, e, (u8*)(uptr)f->rsi, (u32)f->rdx, 0, 0, false); return;   /* o225 */
   }
   if(e->kind == EP_EVENTFD){
    if(f->rdx < 8){ f->rax = (u64)-22; return; }
    lxefd_t* ef = &lx_efds[e->vfd];
    u64 dl = sched_ticks_count() + 3000;
    while(!ef->counter){
     if(e->nb || sched_ticks_count() >= dl){ f->rax = (u64)-11; return; }
     net_poll(); thread_sleep_ticks(1);
    }
    *(u64*)(uptr)f->rsi = ef->counter; ef->counter = 0;
    f->rax = 8; return;
   }
   if(e->kind == EP_TIMERFD){
    if(f->rdx < 8){ f->rax = (u64)-22; return; }
    lxtfd_t* tf = &lx_tfds[e->vfd];
    if(!tf->expiry || sched_ticks_count() < tf->expiry){ f->rax = (u64)-11; return; }
    u64 now = sched_ticks_count();
    u64 cnt = 1;
    if(tf->interval){ cnt = 1 + (now - tf->expiry) / tf->interval; tf->expiry += cnt * tf->interval; }
    else tf->expiry = 0;
    *(u64*)(uptr)f->rsi = cnt;
    f->rax = 8; return;
   }
   if(e->kind == EP_NULL){
    if(e->vfd == 1){ u8* d = (u8*)(uptr)f->rsi; for(u64 i = 0; i < f->rdx; i++) d[i] = 0; f->rax = f->rdx; }
    else if(e->vfd == 2){ rng_bytes((u8*)(uptr)f->rsi, (u32)f->rdx); f->rax = f->rdx; }   /* o87: /dev/urandom & /dev/random (git temp names, getrandom alone is not enough - git also opens the device) */
    else f->rax = 0;
    return;
   }
   if(e->kind == EP_SYNTH){ f->rax = (u64)synth_read(pr, e, (u8*)(uptr)f->rsi, f->rdx); return; }
   if(e->kind == EP_MEMFD){ lxmfd_t* m = &lx_mfds[e->vfd]; long r = mfd_read_at(m, m->pos, (u8*)(uptr)f->rsi, f->rdx); if(r > 0) m->pos += (u64)r; f->rax = (u64)r; return; }
   if(e->kind == EP_SIGNALFD){
    if(f->rdx < 128){ f->rax = (u64)-22; return; }
    lxsf_t* sf = &lx_sfds[e->vfd];
    u64 dl = sched_ticks_count() + 3000;              /* blocking reads cap ~30 s, same house pattern as eventfd */
    for(;;){
     lxthr_t* sflt = lx_cur_thr();
     u64 avail = lx_cur_pend(pr, sflt) & sf->mask & (sflt ? sflt->sigmask : 0);   /* only blocked signals are consumable (Linux rule) */
     if(avail){
      int sg = 1; while(!(avail & (1ULL << (sg - 1)))) sg++;
      lx_pend_clear(pr, sflt, (1ULL << (sg - 1)));
      u8* d = (u8*)(uptr)f->rsi; for(int i = 0; i < 128; i++) d[i] = 0;
      *(u32*)(d + 0) = (u32)sg;                      /* ssi_signo; ssi_code stays 0 (SI_USER) */
      *(u32*)(d + 8) = (u32)pr->lx_sig_from[sg - 1];   /* o104: ssi_pid */
      f->rax = 128; return;
     }
     if(e->nb || sched_ticks_count() >= dl){ f->rax = (u64)-11; return; }
     if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; }
     net_poll(); thread_sleep_ticks(1);
    }
   }
   if(e->kind == EP_INOTIFY){
    inoinst_t* I = &lx_inos[e->vfd];
    u64 dl = sched_ticks_count() + 3000;
    for(;;){
     if(I->qh == I->qt && I->ovf){
      if(f->rdx < 16){ f->rax = (u64)-22; return; }
      u8* d = (u8*)(uptr)f->rsi; *(int*)(d + 0) = -1; *(u32*)(d + 4) = 0x4000u; *(u32*)(d + 8) = 0; *(u32*)(d + 12) = 0;
      I->ovf = false; f->rax = 16; return;
     }
     u64 done = 0;
     while(I->qh != I->qt){
      u8 hdr[16]; for(int i = 0; i < 16; i++) hdr[i] = I->q[(I->qh + i) % INO_QBYTES];
      u32 recl = 16 + *(u32*)(hdr + 12);
      if(done + recl > f->rdx) break;
      u8* d = (u8*)(uptr)f->rsi + done;
      for(u32 i = 0; i < recl; i++){ d[i] = I->q[I->qh]; I->qh = (I->qh + 1) % INO_QBYTES; }
      done += recl;
     }
     if(done){ f->rax = done; return; }
     if(I->qh != I->qt){ f->rax = (u64)-22; return; }   /* next record cannot fit the buffer */
     if(e->nb || sched_ticks_count() >= dl){ f->rax = (u64)-11; return; }
     if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; }
     net_poll(); thread_sleep_ticks(1);
    }
   }
   if(e->kind == EP_UNIX){
    if(e->nb){ f->rax = (u64)upair_read(&upairs[e->vfd], e->pipe & 1, (u8*)(uptr)f->rsi, f->rdx); return; }
    for(;;){ long r = upair_read(&upairs[e->vfd], e->pipe & 1, (u8*)(uptr)f->rsi, f->rdx); if(r != -11){ f->rax = (u64)r; return; } if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   if(e->kind == EP_UX){
    ux_t* u = (e->vfd >= 0 && e->vfd < UX_MAX) ? &uxs[e->vfd] : 0;
    if(!u || u->type != 2 || u->dead){ f->rax = (u64)-107; return; }
    bool tr = false;
    if(e->nb){ long r = ux_dg_dequeue(u, (u8*)(uptr)f->rsi, f->rdx, 0, 0, &tr); f->rax = (u64)r; return; }
    for(;;){ long r = ux_dg_dequeue(u, (u8*)(uptr)f->rsi, f->rdx, 0, 0, &tr); if(r != -11){ f->rax = (u64)r; return; } if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   if(e->kind == EP_NL){
    nl_t* nl = &nls[e->vfd];
    if(e->nb){ f->rax = (u64)nl_read(nl, (u8*)(uptr)f->rsi, f->rdx, 0); return; }
    for(;;){ long r = nl_read(nl, (u8*)(uptr)f->rsi, f->rdx, 0); if(r != -11){ f->rax = (u64)r; return; } if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   f->rax = (u64)-9; return;
  }
  case 1: {                                  /* write(fd, buf, len) */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }   /* o120: EBADF before EFAULT, as in read */
   if(pr->ep[fd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH */
   if(f->rdx && !lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }   /* o120: len==0 as in read */
   if(lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   /* o120: write source likewise */
   if(pr->ep[fd].kind == EP_PTYM || pr->ep[fd].kind == EP_PTYS){ f->rax = (u64)lx_pty_write(pr, &pr->ep[fd], (const u8*)(uptr)f->rsi, f->rdx); return; }   /* o123 */
   if(pr->ep[fd].kind == EP_PIPE_W){          /* A-7 fix: see the read side - fd 1 is the normal pipeline case */
    pipe_t* pp = &pipes[pr->ep[fd].pipe];
    for(;;){ long r = pipe_write(pp, (const u8*)(uptr)f->rsi, f->rdx); if(r == -1){ lx_raise(pr, 13); f->rax = (u64)-32; return; } if(r != -3){ if(r > 0) lx_fasync_notify_pipe(pr->ep[fd].pipe); f->rax = (u64)r; return; } if(pr->ep[fd].nb){ f->rax = (u64)-11; return; } if(lx_eintr_pending(pr) /* SIGCHLD alone never EINTRs (as in wait4) */){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   ep_t* e = &pr->ep[fd];
   if(e->kind == EP_TTY){
    tty_write_proc(pr, (const u8*)(uptr)f->rsi, f->rdx);   /* mirrors to serial itself */
    f->rax = f->rdx; return;
   }
   if(e->kind == EP_VFS){ int vf = vfs_fd_flags(e->vfd); if(vf >= 0 && (vf & 3) == 0){ f->rax = (u64)-9; return; } f->rax = (u64)vfs_write(e->vfd, (const void*)(uptr)f->rsi, f->rdx); return; }   /* o120: write on an O_RDONLY fd is EBADF */
   if(e->kind == EP_NULL){ f->rax = f->rdx; return; }
   if(e->kind == EP_SYNTH){ f->rax = (u64)lx_synth_write(e, (const u8*)(uptr)f->rsi, f->rdx); return; }   /* o128: only lease-break-time is writable; other synth files stay read-only */
   if(e->kind == EP_MEMFD){ lxmfd_t* m = &lx_mfds[e->vfd]; long r = mfd_write_at(m, m->pos, (const u8*)(uptr)f->rsi, f->rdx); if(r > 0) m->pos += (u64)r; f->rax = (u64)r; return; }
   if(e->kind == EP_EVENTFD){
    if(f->rdx < 8){ f->rax = (u64)-22; return; }
    u64 v = *(u64*)(uptr)f->rsi;
    if(v == 0xFFFFFFFFFFFFFFFFULL){ f->rax = (u64)-22; return; }
    lxefd_t* ef = &lx_efds[e->vfd];
    if(ef->counter + v < ef->counter || ef->counter + v > 0xFFFFFFFFFFFFFFFEULL){ f->rax = (u64)-11; return; }
    ef->counter += v;
    f->rax = 8; return;
   }
   if(e->kind == EP_SOCK_TCP){
    bool ok = net_tcp_conn_send(e->vfd, (const u8*)(uptr)f->rsi, (u32)f->rdx);
    f->rax = ok ? f->rdx : (u64)-104; return;
   }
   if(e->kind == EP_SOCK_UDP){
    u32 pip; u16 pport;
    if(!net_udp_sock_peer(e->vfd, &pip, &pport)){ f->rax = (u64)-107; return; }
    bool ok = net_udp_sock_send(e->vfd, pip, pport, (const u8*)(uptr)f->rsi, (u32)f->rdx);
    f->rax = ok ? f->rdx : (u64)-101; return;
   }
   if(e->kind == EP_UNIX){
    f->rax = (u64)lx_upair_write_all(pr, e, (const u8*)(uptr)f->rsi, f->rdx, false); return;
   }
   if(e->kind == EP_UX){
    ux_t* u = (e->vfd >= 0 && e->vfd < UX_MAX) ? &uxs[e->vfd] : 0;
    if(!u){ f->rax = (u64)-107; return; }
    if(u->sink){ syslog_sink_write((const u8*)(uptr)f->rsi, f->rdx); f->rax = f->rdx; return; }
    if(u->type != 2 || u->peer_ux < 0){ f->rax = (u64)-107; return; }
    ux_t* dst = &uxs[u->peer_ux];
    if(!dst->used || dst->dead || !dst->bound || !dst->path_valid){ f->rax = (u64)-111; return; }
    const char* snd = (u->bound && u->path_valid) ? u->path : 0;
    u8 sl = snd ? (u8)ux_slen(snd) : 0;
    for(;;){ long r = ux_dg_enqueue(dst, snd, sl, (const u8*)(uptr)f->rsi, f->rdx); if(r != -11){ f->rax = (u64)r; return; } if(e->nb){ f->rax = (u64)-11; return; } if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   if(e->kind == EP_NL){
    if(f->rdx > NL_BUF){ f->rax = (u64)-22; return; }
    const u8* q = (const u8*)(uptr)f->rsi;
    u64 lf = spin_lock(&nl_lock);
    for(u64 k = 0; k < f->rdx; k++) nl_req[k] = q[k];
    nl_handle(&nls[e->vfd], nl_req, (int)f->rdx);
    spin_unlock(&nl_lock, lf);
    f->rax = f->rdx; return;
   }
   f->rax = (u64)-9; return;
  }
  case 85: {                                 /* creat(path, mode) — o81: GNU tar creates its archive with creat(2) */
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, f->rdi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
   char* apath = lx_pscratch(pr, 1); { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   { long lbr = lx_lease_break_wait(pr, apath, 1, true); if(lbr < 0){ f->rax = (u64)lbr; return; } }   /* o128: creat truncates - a lease break precedes it, like truncate */
   int vfd = vfs_open(apath, 0x241, (u32)f->rsi);   /* O_WRONLY|O_CREAT|O_TRUNC */
   if(vfd < 0){ f->rax = (u64)(long)vfd; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ vfs_close(vfd); f->rax = (u64)-24; return; }
   pr->ep[ufd].kind = EP_VFS; pr->ep[ufd].vfd = vfd; pr->ep[ufd].owned = 1;
   f->rax = (u64)ufd; return;
  }
  case 2: case 257: case 437: {              /* open / openat / openat2 */
   u64 pathva = (f->rax == 2) ? f->rdi : f->rsi;
   u64 fl = (f->rax == 2) ? f->rsi : f->rdx;
   u32 omode = 0644;
   if(f->rax == 2) omode = (u32)f->rdx & 07777;   /* o120: was 0777 - the suid/sgid/sticky bits were stripped before the fs ever saw them (open01: O_CREAT 01444 lost S_ISVTX; Linux does not clear it) */        /* o97: open's mode arg was ignored - every create got 0644 */
   else if(f->rax == 257) omode = (u32)f->r10 & 07777; /* o97: openat's mode is r10, also ignored before */
   if(f->rax == 437){                        /* openat2(dfd, path, &open_how, size) — o81: GNU tar extraction walks directories with it. Resolve flags are accepted as-is: vfs paths are already confined to the volume. */
    if(f->r10 < 24 || !lx_range_ok(pr, f->rdx, 24)){ f->rax = (u64)-22; return; }
    if(lx_buf_denied(pr, f->rdx, 24, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    const u64* how = (const u64*)(uptr)f->rdx;
    fl = how[0]; if(how[1]) omode = (u32)how[1] & 07777;   /* 0 keeps the 0644 default, as before */
   }
   omode &= ~pr->lx_umask;                   /* o97: umask was stored (case 95) but never applied at creation */
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, pathva, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228: PATH_MAX-wide copy - total >4096 or a component >255 is ENAMETOOLONG, a bad pointer EFAULT (subsumes the o120perm probe) */
   char* apath = lx_pscratch(pr, 1);
   /* o81: openat with a real dir fd resolves relative to that fd's
      directory (GNU find's fts and tar -C walk this way); before, dfd
      was ignored entirely and children resolved against the cwd, so
      find reported every subdirectory missing. EP_SYNTH dir fds keep
      falling through to the /proc special case below. */
   if(f->rax != 2 && path[0] != '/' && (int)f->rdi != -100 && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){
    int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; }
   } else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   if((apath[0]=='/'&&apath[1]=='d'&&apath[2]=='e'&&apath[3]=='v'&&apath[4]=='/'&&apath[5]=='t'&&apath[6]=='t'&&apath[7]=='y'&&apath[8]==0) ||
      (apath[0]=='/'&&apath[1]=='d'&&apath[2]=='e'&&apath[3]=='v'&&apath[4]=='/'&&apath[5]=='c'&&apath[6]=='o'&&apath[7]=='n'&&apath[8]=='s'&&apath[9]=='o'&&apath[10]=='l'&&apath[11]=='e'&&apath[12]==0)){
    int ufd = ep_alloc(pr);                  /* A-4: /dev/tty & /dev/console are the terminal, not files */
    if(ufd < 0){ f->rax = (u64)-24; return; }
    pr->ep[ufd].kind = EP_TTY; pr->ep[ufd].vfd = -1; pr->ep[ufd].owned = 1;
    f->rax = (u64)ufd; return;
   }
   if(apath[0]=='/'&&apath[1]=='d'&&apath[2]=='e'&&apath[3]=='v'&&apath[4]=='/'&&apath[5]=='b'&&apath[6]=='i'&&apath[7]=='n'&&apath[8]=='d'&&apath[9]=='e'&&apath[10]=='r'&&apath[11]==0){
    int ufd = ep_alloc(pr);                  /* A-8: /dev/binder is a device, not a file */
    if(ufd < 0){ f->rax = (u64)-24; return; }
    pr->ep[ufd].kind = EP_BINDER; pr->ep[ufd].vfd = -1; pr->ep[ufd].owned = 1; pr->ep[ufd].cx = (fl & 0x80000) ? 1 : 0;
    f->rax = (u64)ufd; return;
   }
   if(str_eq(apath, "/dev/ptmx")){          /* o123: allocate a pty pair */
    int slot = -1; for(int i = 0; i < LX_PTY_MAX; i++) if(!lx_ptys[i].used){ slot = i; break; }
    if(slot < 0){ f->rax = (u64)-24; return; }
    lxpty_t* P = &lx_ptys[slot];
    P->used = true; P->unlocked = false; P->mrefs = 1; P->srefs = 0;
    P->m2s.r = P->m2s.w = P->m2s.cnt = 0; P->s2m.r = P->s2m.w = P->s2m.cnt = 0;
    P->termios_set = false; P->ws_row = 0; P->ws_col = 0;
    int ufd = ep_alloc(pr);
    if(ufd < 0){ P->used = false; f->rax = (u64)-24; return; }
    pr->ep[ufd].kind = EP_PTYM; pr->ep[ufd].vfd = slot; pr->ep[ufd].owned = 1; pr->ep[ufd].cx = (fl & 0x80000) ? 1 : 0; pr->ep[ufd].nb = (fl & 0x800) ? 1 : 0;
    f->rax = (u64)ufd; return;
   }
   if(apath[0] == '/' && apath[1] == 'd' && apath[2] == 'e' && apath[3] == 'v' && apath[4] == '/' && apath[5] == 'p' && apath[6] == 't' && apath[7] == 's' && apath[8] == '/' && apath[9] >= '0' && apath[9] <= '9'){
    int idx = 0; int i = 9; while(apath[i] >= '0' && apath[i] <= '9'){ idx = idx * 10 + (apath[i] - '0'); i++; }
    if(apath[i] == 0){
     if(idx >= LX_PTY_MAX || !lx_ptys[idx].used){ f->rax = (u64)-2; return; }
     if(!lx_ptys[idx].unlocked){ f->rax = (u64)-5; return; }   /* EIO until TIOCSPTLCK unlock, as on Linux */
     int ufd = ep_alloc(pr);
     if(ufd < 0){ f->rax = (u64)-24; return; }
     lx_ptys[idx].srefs++;
     pr->ep[ufd].kind = EP_PTYS; pr->ep[ufd].vfd = idx; pr->ep[ufd].owned = 1; pr->ep[ufd].cx = (fl & 0x80000) ? 1 : 0; pr->ep[ufd].nb = (fl & 0x800) ? 1 : 0;
     f->rax = (u64)ufd; return;
    }
   }
   if(str_eq(apath, "/dev/null") || str_eq(apath, "/dev/zero") || str_eq(apath, "/dev/urandom") || str_eq(apath, "/dev/random")){
    int ufd = ep_alloc(pr);                  /* A-9: /dev/null & /dev/zero; o87: + urandom/random */
    if(ufd < 0){ f->rax = (u64)-24; return; }
    pr->ep[ufd].kind = EP_NULL; pr->ep[ufd].vfd = (apath[5] == 'z') ? 1 : (apath[5] == 'u' || apath[5] == 'r') ? 2 : 0; pr->ep[ufd].owned = 1; pr->ep[ufd].cx = (fl & 0x80000) ? 1 : 0; pr->ep[ufd].pipe = (u8)(fl & 3);   /* o104: access mode, for /dev/zero mmap max-prot */
    f->rax = (u64)ufd; return;
   }
   { int ptid = 0; int sid = synth_pid_for_path(apath, &ptid);
     if(sid < 0 && f->rax != 2){             /* openat relative to a /proc/<pid> dir fd */
      int dfd = (int)f->rdi;
      if(dfd >= 0 && dfd <= 1023 && pr->ep[dfd].kind == EP_SYNTH && (pr->ep[dfd].vfd & 0xFF) == 3 && path[0] && path[0] != '/'){
       ptid = pr->ep[dfd].vfd >> 8;
       if(str_eq(path, "stat")) sid = 0; else if(str_eq(path, "cmdline")) sid = 1; else if(str_eq(path, "maps")) sid = 2;
      }
     }
     if(sid >= 0){
      if(ptid && !proc_by_tid(ptid)){ f->rax = (u64)-2; return; }
      if(sid == 25){                          /* o123b: open /proc/<pid>/fd/<n> = dup of that fd */
       proc_t* tp = ptid ? proc_by_tid(ptid) : pr;
       if(synth_fdnum < 0 || synth_fdnum > 1023 || !tp->ep[synth_fdnum].kind){ f->rax = (u64)-2; return; }
       int ufd = ep_alloc(pr);
       if(ufd < 0){ f->rax = (u64)-24; return; }
       lx_fork_dup_ep(pr, ufd, &tp->ep[synth_fdnum]);
       if(!pr->ep[ufd].kind){ f->rax = (u64)-2; return; }
       pr->ep[ufd].cx = (fl & 0x80000) ? 1 : 0;
       f->rax = (u64)ufd; return;
      }
      int ufd = ep_alloc(pr);                /* A-9: /proc/[self|<pid>]/{stat,cmdline,maps} + proc dir */
      if(ufd < 0){ f->rax = (u64)-24; return; }
      pr->ep[ufd].kind = EP_SYNTH; pr->ep[ufd].vfd = sid | (ptid << 8); pr->ep[ufd].pipe = 0; pr->ep[ufd].owned = 1; pr->ep[ufd].cx = (fl & 0x80000) ? 1 : 0;
      f->rax = (u64)ufd; return;
     } }
   { vfs_stat_t st; if(vfs_stat(apath, &st) == 0 && (st.mode & 0xF000) == 0xC000){ f->rax = (u64)-6; return; } }   /* o93: open on a socket node is ENXIO, like Linux */
   /* o120perm: permission enforcement on the filesystem path - the
    * checks vfs cannot do (it has no credentials). Root is exempt from
    * the class checks, as on Linux. */
   if(!lx_ancestors_searchable(pr, apath)){ f->rax = (u64)-13; return; }   /* EACCES: an unsearchable ancestor blocks resolution itself */
   { vfs_stat_t nst;
     if(vfs_stat_nofollow(apath, &nst) == 0 && (fl & 0x20000) && (nst.mode & 0xF000) == 0xA000 && !(fl & 0x200000)){ f->rax = (u64)-40; return; }   /* O_NOFOLLOW on a symlink is ELOOP (open07, ex-cluster path semantics); O_PATH may still open the link itself */
     vfs_stat_t st;
     if(vfs_stat(apath, &st) == 0){
      if((fl & 0x40) && (fl & 0x80)){ f->rax = (u64)-17; return; }   /* O_CREAT|O_EXCL on an existing file is EEXIST (open08) */
      if(!(fl & 0x200000)){   /* O_PATH skips the content checks entirely */
       if(st.is_dir && (fl & 3) != 0){ f->rax = (u64)-21; return; }   /* EISDIR: write-open of a directory (open08) */
       if((fl & 0x40000) && pr->lx_euid != 0 && pr->lx_euid != (int)st.uid){ f->rax = (u64)-1; return; }   /* O_NOATIME by a non-owner is EPERM (open02) */
       if(pr->lx_euid != 0){
        u32 need = ((fl & 3) == 0) ? 4 : ((fl & 3) == 1) ? 2 : 6;
        if(fl & 0x200) need |= 2;   /* O_TRUNC demands write permission too */
        if((lx_class_bits(pr, &st) & need) != need){ f->rax = (u64)-13; return; }   /* EACCES (open08, creat04, access02) */
       }
       if(((fl & 3) != 0 || (fl & 0x200)) && lx_file_busy_exec(apath)){ f->rax = (u64)-26; return; }   /* ETXTBSY: write-open of a running image (creat07) */
      }
     } else if((fl & 0x40) && !(fl & 0x200000)){
      if(!lx_parent_writable(pr, apath)){ f->rax = (u64)-13; return; }   /* EACCES: creating in an unwritable/unsearchable directory (creat04, creat06) */
     }
   }
   { vfs_stat_t st; if(vfs_stat(apath, &st) == 0 && (st.mode & 0xF000) == 0x1000 && !(fl & 0x200000)){   /* o120: FIFO node - attach to its shared pipe. o228: O_PATH opens skip the pipe entirely (Linux opens the node itself) and fall through to the vfs path */
     int pi = lx_fifo_pipe(apath);
     if(pi < 0){ f->rax = (u64)-24; return; }
     u32 acc = (u32)fl & 3;
     if(acc == 1 && (fl & 0x800) && pipes[pi].readers == 0){ f->rax = (u64)-6; return; }   /* o120perm: O_WRONLY|O_NONBLOCK with no reader is ENXIO (open06) */
     bool counted = false;
     if(!(fl & 0x800) && acc != 2){
      /* o228: blocking rendezvous (Linux fifo_open): register OUR end
       * first - a peer that opens the other end must see us - then
       * sleep until the peer end appears. O_RDWR never blocks (it is
       * its own peer). An interrupting signal rolls the count back
       * and fails the open with EINTR. The wait polls on a 1-tick
       * sleep, the same idiom as the lease-break wait - but the
       * condition is LATCHED (w_lat/r_lat): a peer that opens, writes
       * and closes again inside one poll interval still completes
       * the rendezvous, exactly as Linux's synchronous wakeup does.
       * (The sampled-count form hung the o228 reader-first case: the
       * parent opened, wrote and closed within a single tick.) */
      pipe_t* P = &pipes[pi];
      if(acc == 0){ P->readers++; P->r_lat = true; } else { P->writers++; P->w_lat = true; }
      counted = true;
      while((acc == 0) ? (P->writers == 0 && !P->w_lat) : (P->readers == 0 && !P->r_lat)){
       if(lx_eintr_pending(pr)){ if(acc == 0) P->readers--; else P->writers--; if(P->readers == 0 && P->writers == 0){ P->r_lat = false; P->w_lat = false; } f->rax = (u64)-4; return; }
       thread_sleep_ticks(1);
      }
     }
     int ufd2 = ep_alloc(pr);
     if(ufd2 < 0){ f->rax = (u64)-24; return; }
     pr->ep[ufd2].pipe = (u8)pi; pr->ep[ufd2].owned = 1; pr->ep[ufd2].cx = (fl & 0x80000) ? 1 : 0; pr->ep[ufd2].nb = (fl & 0x800) ? 1 : 0;
     if(acc == 1){ pr->ep[ufd2].kind = EP_PIPE_W; if(!counted){ pipes[pi].writers++; pipes[pi].w_lat = true; } }
     else if(acc == 2){ pr->ep[ufd2].kind = EP_PIPE_R; pipes[pi].readers++; pipes[pi].writers++; pipes[pi].r_lat = true; pipes[pi].w_lat = true; pr->ep[ufd2].ownt = 3; }
     else { pr->ep[ufd2].kind = EP_PIPE_R; if(!counted){ pipes[pi].readers++; pipes[pi].r_lat = true; } }
     f->rax = (u64)ufd2; return; } }
   if(!(fl & 0x200000)){ long lbr = lx_lease_break_wait(pr, apath, (int)fl & 3, false); if(lbr < 0){ f->rax = (u64)lbr; return; } }   /* o128: a conflicting open breaks another process's lease first (fcntl33); O_PATH opens touch no content and never break leases */
   bool will_create = false;   /* o104hunt: O_CREAT on a path that does not exist yet - the new inode must be stamped with the creator's euid/egid (ext2_create_file hardcodes 0; stat01 creates files as nobody and reads the owner back) */
   if((fl & 0x40) && !(fl & 0x200000)){ vfs_stat_t pst; will_create = (vfs_stat_nofollow(apath, &pst) != 0); }
   int vfd = vfs_open(apath, (int)fl & 0x10643, omode);   /* o80: pass O_DIRECTORY (0x10000) through - coreutils mv/cp probe dest-is-dir with open(O_PATH|O_DIRECTORY) and a stripped flag made every regular file look like a directory */
   if(lx_is_cache_path(apath)){ serial_text("[LX] open path="); serial_text(apath); serial_text(" fl="); serial_hex32((u32)fl); serial_text(" rc="); serial_hex32((u32)vfd); serial_text("\r\n"); }

   if(vfd < 0){ f->rax = (u64)(long)vfd; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ vfs_close(vfd); f->rax = (u64)-24; return; }
   pr->ep[ufd].kind = EP_VFS; pr->ep[ufd].vfd = vfd; pr->ep[ufd].owned = 1; pr->ep[ufd].cx = (fl & 0x80000) ? 1 : 0; pr->ep[ufd].opath = (fl & 0x200000) ? 1 : 0;   /* A-7; o104hunt: O_PATH */
   if(will_create && vfd >= 0 && (pr->lx_euid || pr->lx_egid)) vfs_chown(apath, true, (u32)pr->lx_euid, (u32)pr->lx_egid);   /* o104hunt: creator stamp */
   if(will_create && vfd >= 0) lx_inherit_gid(pr, apath, true);   /* o120perm: a setgid parent directory overrides the new file's group (creat08) */
   f->rax = (u64)ufd; return;
  }
  case 3: {                                  /* close(fd) */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   ep_release(pr, fd);
   f->rax = 0; return;
  }
  case 436: {                                /* close_range(first, last, flags) - A-9: bionic's debuggerd handler closes the fd table before exec'ing crash_dump; without it the dump child's linker fd sanitize check fails */
   u64 lo = f->rdi, hi = f->rsi; if(hi > 1023) hi = 1023;
   if(f->rdx & 4){ for(u64 i = lo; i <= hi; i++) if(pr->ep[i].kind) pr->ep[i].cx = 1; }   /* CLOSE_RANGE_CLOEXEC */
   else for(u64 i = lo; i <= hi; i++) if(pr->ep[i].kind) ep_release(pr, (int)i);
   f->rax = 0; return;
  }
  case 41: {                                 /* socket(domain, type, protocol) — O44; o93: + AF_UNIX; o94: + AF_NETLINK */
   if((int)f->rdi != 2 && (int)f->rdi != 1 && (int)f->rdi != 16){ f->rax = (u64)-97; return; }
   int styp = (int)f->rsi & 0xF;
   int ufd = ep_alloc(pr);
   if(ufd < 0){ f->rax = (u64)-24; return; }
   if((int)f->rdi == 1){                            /* AF_UNIX */
    if(styp != 1 && styp != 2 && styp != 5){ f->rax = (u64)-94; return; }
    int xi = ux_alloc();
    if(xi < 0){ f->rax = (u64)-24; return; }
    uxs[xi].type = styp; uxs[xi].refs = 1;
    pr->ep[ufd].kind = EP_UX; pr->ep[ufd].vfd = xi; pr->ep[ufd].owned = 1;
    pr->ep[ufd].nb = (f->rsi & 0x800) ? 1 : 0; pr->ep[ufd].cx = (f->rsi & 0x80000) ? 1 : 0;
    f->rax = (u64)ufd; return;
   }
   if((int)f->rdi == 16){                            /* AF_NETLINK — o94 */
    if((int)f->rdx != 0){ f->rax = (u64)-93; return; }        /* NETLINK_ROUTE only */
    if(styp != 3 && styp != 2){ f->rax = (u64)-94; return; }  /* SOCK_RAW / SOCK_DGRAM */
    int ni = nl_alloc((u32)pr->tid);
    if(ni < 0){ f->rax = (u64)-24; return; }
    pr->ep[ufd].kind = EP_NL; pr->ep[ufd].vfd = ni; pr->ep[ufd].owned = 1;
    pr->ep[ufd].nb = (f->rsi & 0x800) ? 1 : 0; pr->ep[ufd].cx = (f->rsi & 0x80000) ? 1 : 0;
    f->rax = (u64)ufd; return;
   }
   if(styp == 1){                                       /* SOCK_STREAM */
    int slot = net_tcp_slot_alloc();
    if(slot < 0){ f->rax = (u64)-24; return; }
    pr->ep[ufd].kind = EP_SOCK_TCP; pr->ep[ufd].vfd = slot; pr->ep[ufd].owned = 1;
   } else if(styp == 2){                                /* SOCK_DGRAM */
    int slot = net_udp_sock_alloc();
    if(slot < 0){ f->rax = (u64)-24; return; }
    pr->ep[ufd].kind = EP_SOCK_UDP; pr->ep[ufd].vfd = slot; pr->ep[ufd].owned = 1;
   } else { f->rax = (u64)-94; return; }
   f->rax = (u64)ufd; return;
  }
  case 53: {                                 /* socketpair(domain, type, protocol, sv=r10) — O51 */
   if((int)f->rdi != 1){ f->rax = (u64)-97; return; }          /* AF_UNIX only */
   if(((int)f->rsi & 0xF) != 1 && ((int)f->rsi & 0xF) != 5){ f->rax = (u64)-94; return; }  /* o91: SOCK_STREAM, plus SOCK_SEQPACKET accepted onto the same byte-ring pair - Rust std's spawn error channel is a SEQPACKET socketpair, and rejecting it with EPROTONOSUPPORT (94) is exactly the "Socket type not supported (os error 94)" that killed every rustc linker spawn. std writes one small fixed-size error packet and reads it once, so stream semantics serve it; message boundaries are not preserved (documented). */
   if(!lx_range_ok(pr, f->r10, 8) || lx_buf_denied(pr, f->r10, 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   int fd0 = ep_alloc(pr); if(fd0 < 0){ f->rax = (u64)-24; return; }
   pr->ep[fd0].kind = EP_UNIX;   /* reserve at once: the second ep_alloc must skip this slot */
   int fd1 = ep_alloc(pr);
   if(fd1 < 0){ pr->ep[fd0].kind = EP_EMPTY; pr->ep[fd0].vfd = -1; f->rax = (u64)-24; return; }
   int pi = -1; { u64 lf = spin_lock(&ux_lock); for(int k = 0; k < UPAIR_MAX; k++) if(!upairs[k].used){ pi = k; break; } if(pi >= 0) upair_init_slot(pi); spin_unlock(&ux_lock, lf); }
   if(pi < 0){ ep_clear(&pr->ep[fd0]); ep_clear(&pr->ep[fd1]); f->rax = (u64)-24; return; }
   pr->ep[fd0].vfd = pi; pr->ep[fd0].pipe = 0; pr->ep[fd0].nb = (f->rsi & 0x800) ? 1 : 0; pr->ep[fd0].cx = (f->rsi & 0x80000) ? 1 : 0;   /* o91: SOCK_CLOEXEC - Rust std's spawn error channel relies on execve closing the write end, else the parent's recvfrom never sees EOF */
   pr->ep[fd1].kind = EP_UNIX; pr->ep[fd1].vfd = pi; pr->ep[fd1].pipe = 1; pr->ep[fd1].nb = pr->ep[fd0].nb; pr->ep[fd1].cx = pr->ep[fd0].cx;
   int* sv = (int*)(uptr)f->r10; sv[0] = fd0; sv[1] = fd1;
   f->rax = 0; return;
  }
  case 42: {                                 /* connect(fd, sockaddr, len) — O44; o93: + AF_UNIX */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].kind == EP_UNIX){ f->rax = (u64)-106; return; }   /* already connected */
   if(pr->ep[fd].kind == EP_NL){ f->rax = 0; return; }   /* o94: the peer is the kernel */
   if(f->rsi && f->rdx && lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(pr->ep[fd].kind == EP_UX){
    char gpath[108]; char apath[128];
    if(!ux_parse_addr(pr, f->rsi, f->rdx, gpath)){ f->rax = (u64)-22; return; }
    resolve_into(pr, gpath, apath);
    ux_t* sv = ux_by_path(apath);
    if(!sv){
     if(uxs[pr->ep[fd].vfd].type == 2 && str_eq(gpath, "/dev/log")){ ux_t* cl = &uxs[pr->ep[fd].vfd]; cl->sink = true; int i = 0; while(apath[i]){ cl->peer_path[i] = apath[i]; i++; } cl->peer_path[i] = 0; f->rax = 0; return; }
     f->rax = (u64)-2; return;
    }
    if(sv->dead || !sv->bound){ f->rax = (u64)-111; return; }
    ux_t* cl = &uxs[pr->ep[fd].vfd];
    if(cl->type == 2){
     if(sv->type != 2){ f->rax = (u64)-111; return; }
     cl->peer_ux = (int)(sv - uxs);
     int i = 0; while(sv->path[i]){ cl->peer_path[i] = sv->path[i]; i++; } cl->peer_path[i] = 0;
     f->rax = 0; return;
    }
    long cr = ux_stream_connect(pr, fd, sv);
    f->rax = (u64)cr; return;
   }
   if(pr->ep[fd].kind != EP_SOCK_TCP && pr->ep[fd].kind != EP_SOCK_UDP){ f->rax = (u64)-9; return; }
   if(!lx_range_ok(pr, f->rsi, 16)){ f->rax = (u64)-14; return; }
   const u8* sa = (const u8*)(uptr)f->rsi;
   if((sa[0] | (sa[1] << 8)) != 2){ f->rax = (u64)-97; return; }
   u16 port = (u16)((sa[2] << 8) | sa[3]);
   u32 ip = ((u32)sa[4] << 24) | ((u32)sa[5] << 16) | ((u32)sa[6] << 8) | (u32)sa[7];
   if(pr->ep[fd].kind == EP_SOCK_UDP){ net_udp_sock_set_peer(pr->ep[fd].vfd, ip, port); f->rax = 0; return; }
   f->rax = net_tcp_conn_connect(pr->ep[fd].vfd, ip, port) ? 0 : (u64)-111;
   return;
  }
  case 49: {                                 /* bind(fd, sockaddr, len) — O44; o93: + AF_UNIX; o94: + AF_NETLINK */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if((pr->ep[fd].kind == EP_UX || pr->ep[fd].kind == EP_SOCK_TCP || pr->ep[fd].kind == EP_SOCK_UDP) && f->rsi && lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(pr->ep[fd].kind == EP_NL){
    if(!lx_range_ok(pr, f->rsi, 12) || lx_buf_denied(pr, f->rsi, 12, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    const u8* sa = (const u8*)(uptr)f->rsi;
    if((sa[0] | (sa[1] << 8)) != 16){ f->rax = (u64)-97; return; }
    nl_t* nl = &nls[pr->ep[fd].vfd];
    u32 bpid = nl_g32(sa, 4);
    if(bpid) nl->pid = bpid;
    nl->groups = nl_g32(sa, 8);
    f->rax = 0; return;
   }
   if(pr->ep[fd].kind == EP_UX){
    ux_t* u = &uxs[pr->ep[fd].vfd];
    if(u->bound){ f->rax = (u64)-22; return; }
    char gpath[108]; char apath[128];
    if(!ux_parse_addr(pr, f->rsi, f->rdx, gpath)){ f->rax = (u64)-22; return; }
    resolve_into(pr, gpath, apath);
    bool isdir = false; u64 sz = 0;
    if(fs_path_info64(apath, &isdir, &sz)){ f->rax = (u64)-98; return; }   /* node exists */
    char par[128]; int L = 0; while(apath[L]) L++; int slash = L;
    while(slash > 0 && apath[slash-1] != '/') slash--;
    if(slash <= 1){ par[0] = '/'; par[1] = 0; }
    else { int i = 0; while(i < slash - 1){ par[i] = apath[i]; i++; } par[i] = 0; }
    if(!fs_path_info64(par, &isdir, &sz)){ f->rax = (u64)-2; return; }
    if(!isdir){ f->rax = (u64)-20; return; }
    if(!fs_is_ext2() || !fs_create_sock(apath)){ f->rax = (u64)-95; return; }   /* socket nodes need ext2 */
    u->bound = true; u->path_valid = true;
    int i = 0; while(apath[i]){ u->path[i] = apath[i]; i++; } u->path[i] = 0;
    f->rax = 0; return;
   }
   if(pr->ep[fd].kind == EP_SOCK_TCP){
    if(!lx_range_ok(pr, f->rsi, 16)){ f->rax = (u64)-14; return; }
    const u8* sa2 = (const u8*)(uptr)f->rsi;
    if((sa2[0] | (sa2[1] << 8)) != 2){ f->rax = (u64)-97; return; }
    u16 bport = (u16)((sa2[2] << 8) | sa2[3]);
    f->rax = net_tcp_slot_bind(pr->ep[fd].vfd, bport) ? 0 : (u64)-98;
    return;
   }
   if(pr->ep[fd].kind != EP_SOCK_UDP){ f->rax = (u64)-95; return; }
   if(!lx_range_ok(pr, f->rsi, 16)){ f->rax = (u64)-14; return; }
   const u8* sa = (const u8*)(uptr)f->rsi;
   if((sa[0] | (sa[1] << 8)) != 2){ f->rax = (u64)-97; return; }
   u16 port = (u16)((sa[2] << 8) | sa[3]);
   f->rax = (net_udp_sock_bind(pr->ep[fd].vfd, port) == 0) ? 0 : (u64)-98;
   return;
  }
  case 50: {                                 /* listen(fd, backlog) — O46; o93: + AF_UNIX */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].kind == EP_UX){
    ux_t* u = &uxs[pr->ep[fd].vfd];
    if(u->dead || !u->bound){ f->rax = (u64)-22; return; }
    if(u->type != 1 && u->type != 5){ f->rax = (u64)-95; return; }
    u->listening = true; int bl = (int)f->rsi; if(bl < 0) bl = 0; if(bl > UX_PEND) bl = UX_PEND; u->backlog = bl;
    f->rax = 0; return;
   }
   if(pr->ep[fd].kind == EP_NL){ f->rax = (u64)-95; return; }   /* o94: netlink has no listen */
   if(pr->ep[fd].kind != EP_SOCK_TCP){ f->rax = (u64)-9; return; }
   f->rax = net_tcp_slot_listen(pr->ep[fd].vfd) ? 0 : (u64)-22;
   return;
  }
  case 43: case 288: {                       /* accept / accept4 — O46; o93: + AF_UNIX */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].kind == EP_UX){
    ux_t* u = &uxs[pr->ep[fd].vfd];
    if(u->dead || !u->listening){ f->rax = (u64)-22; return; }
    int pi = -1;
    for(;;){
     { u64 lf = spin_lock(&ux_lock); if(u->pcnt > 0){ pi = u->pend[u->ph]; u->ph = (u->ph + 1) % UX_PEND; u->pcnt--; } spin_unlock(&ux_lock, lf); }
     if(pi >= 0) break;
     if(u->dead || !u->listening){ f->rax = (u64)-22; return; }
     if(pr->ep[fd].nb || (f->rax == 288 && (f->r10 & 0x800))){ f->rax = (u64)-11; return; }
     if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; }
     net_poll(); thread_sleep_ticks(1);
    }
    if(f->rsi && f->rdx && (lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    int ufd = ep_alloc(pr);
    if(ufd < 0){ u64 lf = spin_lock(&ux_lock); u->ph = (u->ph - 1 + UX_PEND) % UX_PEND; u->pend[u->ph] = pi; u->pcnt++; spin_unlock(&ux_lock, lf); f->rax = (u64)-24; return; }
    pr->ep[ufd].kind = EP_UNIX; pr->ep[ufd].vfd = pi; pr->ep[ufd].pipe = 1; pr->ep[ufd].owned = 1;
    pr->ep[ufd].nb = (f->rax == 288 && (f->r10 & 0x800)) ? 1 : 0;
    pr->ep[ufd].cx = (f->rax == 288 && (f->r10 & 0x80000)) ? 1 : 0;
    if(f->rsi && f->rdx && lx_range_ok(pr, f->rsi, 110) && lx_range_ok(pr, f->rdx, 4)){
     u8* sa = (u8*)(uptr)f->rsi; const char* pp = upairs[pi].peer[1];
     sa[0] = 1; sa[1] = 0; int n = 0; while(pp[n]){ sa[2 + n] = (u8)pp[n]; n++; }
     *(u32*)(uptr)f->rdx = 2 + n;
    }
    f->rax = (u64)ufd; return;
   }
   if(pr->ep[fd].kind != EP_SOCK_TCP){ f->rax = (u64)-9; return; }
   if(f->rsi && f->rdx && (lx_buf_denied(pr, f->rsi, 16, true) || lx_buf_denied(pr, f->rdx, 4, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   int slot = net_tcp_slot_accept(pr->ep[fd].vfd, 2000);
   if(slot < 0){ f->rax = (u64)-11; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ net_tcp_slot_free(slot); f->rax = (u64)-24; return; }
   pr->ep[ufd].kind = EP_SOCK_TCP; pr->ep[ufd].vfd = slot; pr->ep[ufd].owned = 1;
   if(f->rsi && f->rdx && lx_range_ok(pr, f->rsi, 16) && lx_range_ok(pr, f->rdx, 4)){
    u32 pip; u16 pport;
    if(net_tcp_conn_peer(slot, &pip, &pport)){
     u8* sa = (u8*)(uptr)f->rsi;
     sa[0] = 2; sa[1] = 0; sa[2] = (u8)(pport >> 8); sa[3] = (u8)(pport & 0xFF);
     sa[4] = (u8)(pip >> 24); sa[5] = (u8)(pip >> 16); sa[6] = (u8)(pip >> 8); sa[7] = (u8)pip;
     for(int i = 8; i < 16; i++) sa[i] = 0;
     *(u32*)(uptr)f->rdx = 16;
    }
   }
   f->rax = (u64)ufd; return;
  }
  case 51: {                                 /* getsockname(fd, addr, len) — O46; o93: + AF_UNIX; o94: + AF_NETLINK */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].kind == EP_NL){
    if(f->rsi && f->rdx && lx_range_ok(pr, f->rsi, 12) && lx_range_ok(pr, f->rdx, 4)){
     if(lx_buf_denied(pr, f->rsi, 12, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     nl_t* nl = &nls[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;
     sa[0] = 16; sa[1] = 0; sa[2] = 0; sa[3] = 0;
     nl_p32(sa, 4, nl->pid); nl_p32(sa, 8, nl->groups);
     *(u32*)(uptr)f->rdx = 12;
    }
    f->rax = 0; return;
   }
   if(pr->ep[fd].kind == EP_UX){
    if(f->rsi && f->rdx && lx_range_ok(pr, f->rsi, 110) && lx_range_ok(pr, f->rdx, 4)){
     if(lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     ux_t* u = &uxs[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;
     sa[0] = 1; sa[1] = 0;
     if(u->bound && u->path_valid){ int n = 0; while(u->path[n]){ sa[2 + n] = (u8)u->path[n]; n++; } *(u32*)(uptr)f->rdx = 2 + n; }
     else *(u32*)(uptr)f->rdx = 2;
    }
    f->rax = 0; return;
   }
   if(pr->ep[fd].kind == EP_UNIX && pr->ep[fd].vfd >= 0 && pr->ep[fd].vfd < UPAIR_MAX && upairs[pr->ep[fd].vfd].named){
    if(f->rsi && f->rdx && lx_range_ok(pr, f->rsi, 110) && lx_range_ok(pr, f->rdx, 4)){
     if(lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     const char* op = upairs[pr->ep[fd].vfd].own[pr->ep[fd].pipe & 1]; u8* sa = (u8*)(uptr)f->rsi;
     sa[0] = 1; sa[1] = 0; int n = 0; while(op[n]){ sa[2 + n] = (u8)op[n]; n++; }
     *(u32*)(uptr)f->rdx = 2 + n;
    }
    f->rax = 0; return;
   }
   if(f->rsi && f->rdx && lx_range_ok(pr, f->rsi, 16) && lx_range_ok(pr, f->rdx, 4)){
    u16 lp = 0;
    if(pr->ep[fd].kind == EP_SOCK_TCP) lp = net_tcp_slot_lport(pr->ep[fd].vfd);
    else if(pr->ep[fd].kind == EP_SOCK_UDP) lp = net_udp_sock_lport(pr->ep[fd].vfd);
    if(lx_buf_denied(pr, f->rsi, 16, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u8* sa = (u8*)(uptr)f->rsi;
    sa[0] = 2; sa[1] = 0; sa[2] = (u8)(lp >> 8); sa[3] = (u8)(lp & 0xFF);
    sa[4] = 0; sa[5] = 0; sa[6] = 0; sa[7] = 0;
    for(int i = 8; i < 16; i++) sa[i] = 0;
    *(u32*)(uptr)f->rdx = 16;
   }
   f->rax = 0; return;
  }
  case 23: case 270: {                       /* select / pselect6 — P1: fd_set waits over the readiness oracle */
   bool p6 = (f->rax == 270);
   int nfds = (int)f->rdi;
   if(nfds < 0 || nfds > 1024){ f->rax = (u64)-22; return; }
   u64 nw = ((u64)nfds + 63) / 64;
   u64 rin[16], win[16], ein[16];
   for(int i = 0; i < 16; i++) rin[i] = win[i] = ein[i] = 0;
   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, nw * 8) || lx_buf_denied(pr, f->rsi, nw * 8, false) || lx_buf_denied(pr, f->rsi, nw * 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ u64* q = (u64*)(uptr)f->rsi; for(u64 i = 0; i < nw; i++) rin[i] = q[i]; }
   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, nw * 8) || lx_buf_denied(pr, f->rdx, nw * 8, false) || lx_buf_denied(pr, f->rdx, nw * 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ u64* q = (u64*)(uptr)f->rdx; for(u64 i = 0; i < nw; i++) win[i] = q[i]; }
   if(f->r10){ if(!lx_range_ok(pr, f->r10, nw * 8) || lx_buf_denied(pr, f->r10, nw * 8, false) || lx_buf_denied(pr, f->r10, nw * 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ u64* q = (u64*)(uptr)f->r10; for(u64 i = 0; i < nw; i++) ein[i] = q[i]; }
   for(int fd = 0; fd < nfds; fd++){           /* Linux validates every fd named in any set (EBADF), including beyond our 32-fd table */
    bool want = ((fd < 1024) && ( ((rin[fd/64] >> (fd%64)) & 1) || ((win[fd/64] >> (fd%64)) & 1) || ((ein[fd/64] >> (fd%64)) & 1) ));
    if(want && (fd > 1023 || !pr->ep[fd].kind)){ f->rax = (u64)-9; return; }
   }
   long tms = -1;
   if(f->r8){
    if(!lx_range_ok(pr, f->r8, 16) || lx_buf_denied(pr, f->r8, 16, false) || lx_buf_denied(pr, f->r8, 16, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* tv = (u64*)(uptr)f->r8;
    tms = (long)(tv[0] * 1000 + (p6 ? tv[1] / 1000000 : tv[1] / 1000));
    if(tms < 0) tms = 0;
   }
   lxthr_t* pslt = lx_cur_thr();
   u64 oldmask = pslt ? pslt->sigmask : 0; bool masked = false;
   if(p6 && f->r9){
    if(!lx_range_ok(pr, f->r9, 16) || lx_buf_denied(pr, f->r9, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* bundle = (u64*)(uptr)f->r9;
    if(bundle[0]){ if(!lx_range_ok(pr, bundle[0], 8) || lx_buf_denied(pr, bundle[0], 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ if(pslt){ pslt->sigmask = *(u64*)(uptr)bundle[0]; masked = true; } }
   }
   u64 t0 = sched_ticks_count();
   u64 dl = (tms < 0) ? 0 : t0 + (u64)(tms / 10) + (tms ? 1 : 0);
   long res = 0;
   u64 rout[16], wout[16];
   for(;;){
    for(int i = 0; i < 16; i++) rout[i] = wout[i] = 0;
    res = 0;
    for(int fd = 0; fd < nfds && fd < 32; fd++){
     if(((rin[fd/64] >> (fd%64)) & 1) && lx_fd_readable(pr, fd)){ rout[fd/64] |= 1ULL << (fd%64); res++; }
     if(((win[fd/64] >> (fd%64)) & 1) && lx_fd_writable(pr, fd)){ wout[fd/64] |= 1ULL << (fd%64); res++; }
    }
    if(res > 0 || tms == 0) break;
    if(tms > 0 && sched_ticks_count() >= dl) break;
    if(lx_eintr_pending(pr)){ res = -4; break; }   /* EINTR; SIGCHLD alone never interrupts (house rule) */
    keyboard_irq();   /* WM batch: same 8042 self-pump as lx_kbd_fill, or EP_KBD readiness never fires while the shell pump is parked */
    net_poll(); thread_sleep_ticks(1);
   }
   if(masked && pslt) pslt->sigmask = oldmask;
   if(res < 0){ f->rax = (u64)res; return; }
   if(f->rsi){ u64* q = (u64*)(uptr)f->rsi; for(u64 i = 0; i < nw; i++) q[i] = rout[i]; }
   if(f->rdx){ u64* q = (u64*)(uptr)f->rdx; for(u64 i = 0; i < nw; i++) q[i] = wout[i]; }
   if(f->r10){ u64* q = (u64*)(uptr)f->r10; for(u64 i = 0; i < nw; i++) q[i] = 0; }   /* no exception sources modeled */
   if(!p6 && f->r8){                            /* select writes back the remaining timeout */
    u64 rem = 0;
    if(tms > 0){ u64 now = sched_ticks_count(); rem = (now < dl) ? (dl - now) * 10 : 0; if(rem > (u64)tms) rem = (u64)tms; }
    u64* tv = (u64*)(uptr)f->r8; tv[0] = rem / 1000; tv[1] = (rem % 1000) * 1000;
   }
   f->rax = (u64)res; return;
  }
  case 7: case 271: {                        /* poll / ppoll — O47 */
   int nfd = (int)f->rsi;
   if(nfd < 0 || nfd > 32){ f->rax = 0; return; }
   if(nfd > 0 && (!lx_range_ok(pr, f->rdi, (u64)nfd * 8) || lx_buf_denied(pr, f->rdi, (u64)nfd * 8, false))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   long ms;
   if(f->rax == 7){ ms = (long)f->rdx; }
   else if(!f->rdx){ ms = -1; }
   else {
    if(!lx_range_ok(pr, f->rdx, 16) || lx_buf_denied(pr, f->rdx, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    ms = (long)(*(u64*)(uptr)f->rdx) * 1000 + (long)(*(u64*)(uptr)(f->rdx + 8) / 1000000ULL);
   }
   u64 dl = (ms < 0) ? sched_ticks_count() + 6000 : sched_ticks_count() + (u64)(ms / 10) + (ms ? 1 : 0);
   for(;;){
    int ready = 0;
    for(int i = 0; i < nfd; i++){
     u8* pfd = (u8*)(uptr)(f->rdi + (u64)i * 8);
     int fd = *(int*)(pfd + 0);
     short ev = *(short*)(pfd + 4);
     short rev = 0;
     if(fd < 0){ *(short*)(pfd + 6) = 0; continue; }
     if(fd > 1023 || !pr->ep[fd].kind) rev = 0x20;                       /* POLLNVAL */
     else {
      if((ev & 1) && lx_fd_readable(pr, fd)) rev |= 1;                /* POLLIN */
      if((ev & 4) && lx_fd_writable(pr, fd)) rev |= 4;                /* POLLOUT */
     }
     *(short*)(pfd + 6) = rev;
     if(rev) ready++;
    }
    if(ready || ms == 0 || sched_ticks_count() >= dl){ f->rax = (u64)ready; return; }
    keyboard_irq();   /* WM batch: same 8042 self-pump as lx_kbd_fill */
    net_poll(); thread_sleep_ticks(1);
   }
  }
  case 291: {                                /* epoll_create1 — O47 */
   int inst = -1;
   for(int i = 0; i < 3; i++) if(!lx_epolls[i].inuse){ inst = i; break; }
   if(inst < 0){ f->rax = (u64)-24; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ f->rax = (u64)-24; return; }
   lx_epolls[inst].inuse = true; lx_epolls[inst].refs = 1;
   for(int i = 0; i < 24; i++) lx_epolls[inst].items[i].used = false;
   pr->ep[ufd].kind = EP_EPOLL; pr->ep[ufd].vfd = inst; pr->ep[ufd].owned = 1;
   f->rax = (u64)ufd; return;
  }
  case 233: {                                /* epoll_ctl(epfd, op, fd, event) — O47 */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_EPOLL){ f->rax = (u64)-9; return; }
   epinst_t* E = &lx_epolls[pr->ep[fd].vfd];
   int op = (int)f->rsi, tfd = (int)f->rdx;
   epitem_t* it = 0;
   for(int i = 0; i < 24; i++) if(E->items[i].used && E->items[i].fd == tfd){ it = &E->items[i]; break; }
   if(op == 2){ if(it) it->used = false; f->rax = 0; return; }         /* DEL */
   /* o90: Linux returns EPERM when epoll_ctl targets a fd that does not
      support polling (regular files/dirs). Returning 0 made Go's runtime
      register every file it opened with the netpoller (its isBlocking
      probe expects EPERM for files); our epoll_wait then reported those
      fds permanently ready (EP_VFS always readable) and the netpoller
      spun forever on phantom events, starving the loader. */
   if(tfd < 0 || tfd > 1023 || !pr->ep[tfd].kind){ f->rax = (u64)-9; return; }
   { u32 tk = pr->ep[tfd].kind;
     if(tk == EP_VFS || tk == EP_SYNTH){ f->rax = (u64)-1; return; } }   /* EPERM */
   if(!f->r10 || !lx_range_ok(pr, f->r10, 12) || lx_buf_denied(pr, f->r10, 12, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u32 ev = *(u32*)(uptr)f->r10;
   u64 dat = *(u64*)(uptr)(f->r10 + 4);
   if(!it){
    if(op != 1){ f->rax = (u64)-2; return; }
    for(int i = 0; i < 24; i++) if(!E->items[i].used){ it = &E->items[i]; break; }
    if(!it){ f->rax = (u64)-28; return; }
    it->used = true; it->fd = tfd; it->prev = false;
   }
   it->events = ev; it->data = dat;
   f->rax = 0; return;
  }
  case 232: case 281: {                      /* epoll_wait / epoll_pwait — O47 */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_EPOLL){ f->rax = (u64)-9; return; }
   int maxev = (int)f->rdx;
   if(maxev <= 0){ f->rax = (u64)-22; return; }
   if(!lx_range_ok(pr, f->rsi, (u64)maxev * 12) || lx_buf_denied(pr, f->rsi, (u64)maxev * 12, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   epinst_t* E = &lx_epolls[pr->ep[fd].vfd];
   long ms = (long)f->r10;
   u64 dl = (ms < 0) ? sched_ticks_count() + 6000 : sched_ticks_count() + (u64)(ms / 10) + (ms ? 1 : 0);
   for(;;){
    int out = 0;
    for(int i = 0; i < 24 && out < maxev; i++){
     epitem_t* it = &E->items[i];
     if(!it->used) continue;
     u32 rev = 0;
     if((it->events & 1) && lx_fd_readable(pr, it->fd)) rev |= 1;
     if((it->events & 4) && lx_fd_writable(pr, it->fd)) rev |= 4;
     bool ready = rev != 0;
     bool report = (it->events & 0x80000000u) ? (ready && !it->prev) : ready;   /* EPOLLET */
     it->prev = ready;
     if(report){
      u8* dst = (u8*)(uptr)(f->rsi + (u64)out * 12);
      *(u32*)(dst + 0) = rev;
      *(u64*)(dst + 4) = it->data;
      out++;
     }
    }
    if(out || ms == 0 || sched_ticks_count() >= dl){ f->rax = (u64)out; return; }
    keyboard_irq();   /* WM batch: same 8042 self-pump as lx_kbd_fill */
    net_poll(); thread_sleep_ticks(1);
   }
  }
  case 290: {                                /* eventfd2(initval, flags) — O47 */
   int inst = -1;
   for(int i = 0; i < 4; i++) if(!lx_efds[i].inuse){ inst = i; break; }
   if(inst < 0){ f->rax = (u64)-24; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ f->rax = (u64)-24; return; }
   lx_efds[inst].inuse = true; lx_efds[inst].refs = 1; lx_efds[inst].counter = f->rdi;
   pr->ep[ufd].kind = EP_EVENTFD; pr->ep[ufd].vfd = inst; pr->ep[ufd].owned = 1;
   if(f->rsi & 0x800) pr->ep[ufd].nb = 1;                               /* EFD_NONBLOCK */
   f->rax = (u64)ufd; return;
  }
  case 319: {                                /* memfd_create(name, flags) — P1 */
   if(f->rsi & ~3ULL){ f->rax = (u64)-22; return; }            /* only MFD_CLOEXEC(1) | MFD_ALLOW_SEALING(2) */
   int inst = -1;
   for(int i = 0; i < LX_MFD_MAX; i++) if(!lx_mfds[i].inuse){ inst = i; break; }
   if(inst < 0){ f->rax = (u64)-24; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ f->rax = (u64)-24; return; }
   lxmfd_t* m = &lx_mfds[inst];
   m->inuse = true; m->refs = 1; m->buf = 0; m->cap = 0; m->size = 0; m->pos = 0; m->frames = 0; m->nframes = 0;
   m->sealing = (f->rsi & 2) != 0;
   m->seals = m->sealing ? 0 : 1;                              /* F_SEAL_SEAL when sealing not allowed */
   m->name[0] = 0;
   lx_copy_str(pr, m->name, f->rdi, sizeof(m->name));
   pr->ep[ufd].kind = EP_MEMFD; pr->ep[ufd].vfd = inst; pr->ep[ufd].owned = 1;
   if(f->rsi & 1) pr->ep[ufd].cx = 1;                          /* MFD_CLOEXEC */
   f->rax = (u64)ufd; return;
  }
  case 253: case 294: {                      /* inotify_init / inotify_init1 — P1 basic */
   u64 fl = (f->rax == 294) ? f->rdi : 0;
   int inst = -1;
   for(int i = 0; i < 3; i++) if(!lx_inos[i].inuse){ inst = i; break; }
   if(inst < 0){ f->rax = (u64)-24; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ f->rax = (u64)-24; return; }
   inoinst_t* I = &lx_inos[inst];
   I->inuse = true; I->refs = 1; I->qh = 0; I->qt = 0; I->ovf = false;
   for(int wi = 0; wi < INO_NWATCH; wi++) I->w[wi].used = false;
   pr->ep[ufd].kind = EP_INOTIFY; pr->ep[ufd].vfd = inst; pr->ep[ufd].owned = 1;
   if(fl & 0x800) pr->ep[ufd].nb = 1;         /* IN_NONBLOCK */
   if(fl & 0x80000) pr->ep[ufd].cx = 1;       /* IN_CLOEXEC */
   f->rax = (u64)ufd; return;
  }
  case 254: {                                /* inotify_add_watch(fd, path, mask) */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_INOTIFY){ f->rax = (u64)-9; return; }
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, f->rsi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
   char* apath = lx_pscratch(pr, 1); { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   vfs_stat_t st;
   if(vfs_stat(apath, &st) != 0){ f->rax = (u64)-2; return; }
   inoinst_t* I = &lx_inos[pr->ep[fd].vfd];
   for(int wi = 0; wi < INO_NWATCH; wi++) if(I->w[wi].used && ino_streq(I->w[wi].path, apath)){
    if(f->rdx & 0x20000000u) I->w[wi].mask |= (u32)f->rdx; else I->w[wi].mask = (u32)f->rdx;   /* IN_MASK_ADD */
    I->w[wi].mask &= ~0x20000000u;
    f->rax = (u64)I->w[wi].wd; return;
   }
   int wi = -1;
   for(int i = 0; i < INO_NWATCH; i++) if(!I->w[i].used){ wi = i; break; }
   if(wi < 0){ f->rax = (u64)-24; return; }
   I->w[wi].used = true; I->w[wi].wd = wi + 1;
   int k = 0; while(apath[k]){ I->w[wi].path[k] = apath[k]; k++; } I->w[wi].path[k] = 0;
   I->w[wi].mask = (u32)f->rdx & ~0x20000000u;
   f->rax = (u64)I->w[wi].wd; return;
  }
  case 255: {                                /* inotify_rm_watch(fd, wd) */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_INOTIFY){ f->rax = (u64)-9; return; }
   inoinst_t* I = &lx_inos[pr->ep[fd].vfd];
   for(int wi = 0; wi < INO_NWATCH; wi++) if(I->w[wi].used && I->w[wi].wd == (int)f->rsi){
    ino_push(I, I->w[wi].wd, 0x8000u, 0, 0);   /* IN_IGNORED */
    I->w[wi].used = false;
    f->rax = 0; return;
   }
   f->rax = (u64)-22; return;
  }
  case 282: case 289: {                      /* signalfd / signalfd4 — P1 basic; o131: 282's rdx is FLAGS, 289's rdx is sizemask */
   u64 sfd_flags;
   if(f->rax == 289){
    if(f->rdx != 8){ f->rax = (u64)-22; return; }   /* signalfd4 sizemask must be sizeof(sigset_t) */
    sfd_flags = f->r10;
   } else {
    sfd_flags = f->rdx;                             /* signalfd has no sizemask; rdx is flags */
   }
   if(sfd_flags & ~(0x80000u | 0x800u)){ f->rax = (u64)-22; return; }   /* kernel do_signalfd: only SFD_CLOEXEC|SFD_NONBLOCK */
   if(!lx_range_ok(pr, f->rsi, 8) || lx_buf_denied(pr, f->rsi, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64 mask = *(u64*)(uptr)f->rsi;
   int fd = (int)f->rdi;
   if(fd >= 0){                              /* update an existing signalfd's mask */
    if(fd > 1023 || pr->ep[fd].kind != EP_SIGNALFD){ f->rax = (u64)-9; return; }
    lx_sfds[pr->ep[fd].vfd].mask = mask;
    f->rax = (u64)fd; return;
   }
   int inst = -1;
   for(int i = 0; i < 4; i++) if(!lx_sfds[i].inuse){ inst = i; break; }
   if(inst < 0){ f->rax = (u64)-24; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ f->rax = (u64)-24; return; }
   lx_sfds[inst].inuse = true; lx_sfds[inst].refs = 1; lx_sfds[inst].mask = mask;
   pr->ep[ufd].kind = EP_SIGNALFD; pr->ep[ufd].vfd = inst; pr->ep[ufd].owned = 1;
   if(sfd_flags & 0x800) pr->ep[ufd].nb = 1;   /* SFD_NONBLOCK */
   if(sfd_flags & 0x80000) pr->ep[ufd].cx = 1; /* SFD_CLOEXEC */
   f->rax = (u64)ufd; return;
  }
  case 285: {                                /* fallocate(fd, mode, off, len) — P1 basic */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   u32 mode = (u32)f->rsi;
   long off = (long)f->rdx, len = (long)f->r10;
   if(off < 0 || len <= 0){ f->rax = (u64)-22; return; }
   if(mode & ~1u){ f->rax = (u64)-95; return; }            /* only mode 0 / FALLOC_FL_KEEP_SIZE(1) */
   ep_t* e = &pr->ep[fd];
   u64 end = (u64)off + (u64)len;
   if(e->kind == EP_MEMFD){
    lxmfd_t* m = &lx_mfds[e->vfd];
    if(end > m->size){
     if(m->seals & 0x004u){ f->rax = (u64)-1; return; }    /* F_SEAL_GROW */
     if(!mfd_grow(m, end)){ f->rax = (u64)-28; return; }
     if(!(mode & 1)) m->size = end;
    }
    f->rax = 0; return;
   }
   if(e->kind != EP_VFS){ f->rax = (u64)-95; return; }
   vfs_stat_t st;
   if(vfs_fstat(e->vfd, &st) != 0){ f->rax = (u64)-9; return; }
   if(st.is_dir){ f->rax = (u64)-21; return; }
   if(fs_is_ext2()){                          /* o120: real fallocate on ext2 - sparse-grow via truncate machinery (was: open-coded zero-writes with a 256MB cap that made LTP's 300MB test device fail ENOSPC on an empty volume); KEEP_SIZE reserves notionally (no separate reservation state) */
    if(!(mode & 1) && end > st.size){
     const char* fp = vfs_fd_path(e->vfd);
     if(!fp || !fs_truncate_file(fp, end)){ f->rax = (u64)-28; return; }
    }
    f->rax = 0; return;
   }
   if(!(mode & 1) && end > st.size){         /* mode 0 extends with zeros; KEEP_SIZE only reserves (FAT has no split allocation state) */
    if(end - st.size > 256ULL * 1024 * 1024){ f->rax = (u64)-28; return; }
    static const u8 zeros[8192];
    if(vfs_lseek(e->vfd, (long)st.size, 0) < 0){ f->rax = (u64)-9; return; }
    u64 left = end - st.size;
    while(left){
     u64 chunk = left > 8192 ? 8192 : left;
     long w = vfs_write(e->vfd, zeros, chunk);
     if(w <= 0){ f->rax = (u64)-28; return; }
     left -= (u64)w;
    }
   }
   f->rax = 0; return;
  }
  case 283: {                                /* timerfd_create(clockid, flags) — O47 */
   int inst = -1;
   for(int i = 0; i < 4; i++) if(!lx_tfds[i].inuse){ inst = i; break; }
   if(inst < 0){ f->rax = (u64)-24; return; }
   int ufd = ep_alloc(pr);
   if(ufd < 0){ f->rax = (u64)-24; return; }
   lx_tfds[inst].inuse = true; lx_tfds[inst].refs = 1; lx_tfds[inst].expiry = 0; lx_tfds[inst].interval = 0;
   pr->ep[ufd].kind = EP_TIMERFD; pr->ep[ufd].vfd = inst; pr->ep[ufd].owned = 1;
   if(f->rsi & 0x800) pr->ep[ufd].nb = 1;
   f->rax = (u64)ufd; return;
  }
  case 286: {                                /* timerfd_settime(fd, flags, new, old) - real Linux number; the O47-era 297 alias was WRONG (297 is rt_tgsigqueueinfo) and made bionic abort() undeliverable, fixed 2026-10-26 */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_TIMERFD){ f->rax = (u64)-9; return; }
   if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   lxtfd_t* tf = &lx_tfds[pr->ep[fd].vfd];
   u64 isec = *(u64*)(uptr)f->rdx, insec = *(u64*)(uptr)(f->rdx + 8);
   u64 vsec = *(u64*)(uptr)(f->rdx + 16), vnsec = *(u64*)(uptr)(f->rdx + 24);
   tf->interval = isec * 100 + insec / 10000000ULL;
   u64 vt = vsec * 100 + vnsec / 10000000ULL;
   tf->expiry = vt ? sched_ticks_count() + (vt ? vt : 1) : 0;
   f->rax = 0; return;
  }
  case 202: {                                /* futex(uaddr, op, val, timeout, uaddr2, val3) — O47 */
   if(!lx_range_ok(pr, f->rdi, 4) || lx_buf_denied(pr, f->rdi, 4, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u32 fop = (u32)f->rsi & 0x7F;
   volatile u32* ua = (volatile u32*)(uptr)f->rdi;
   if(fop == 0){                                                         /* FUTEX_WAIT */
    if(*ua != (u32)f->rdx){ f->rax = (u64)-11; return; }
    u64 dl = (u64)-1;
    if(f->r10 && (!lx_range_ok(pr, f->r10, 16) || lx_buf_denied(pr, f->r10, 16, false))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ /* o129: a bad timeout pointer is EFAULT at entry (Linux get_timespec64), not an infinite wait */
    if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, false)){
     u64 sec = *(u64*)(uptr)f->r10, nsec = *(u64*)(uptr)(f->r10 + 8);
     dl = sched_ticks_count() + sec * 100 + nsec / 10000000ULL + 1;
    }
    int fsi = lx_futex_slot(lx_futex_key(pr, (u64)f->rdi), true);   /* o120: register so WAKE can count + credit us */
    u32 fsnap = fsi >= 0 ? lx_futex_tab[fsi].gen : 0;
    if(fsi >= 0) lx_futex_tab[fsi].waiters++;
    int frc = 0;
    while(*ua == (u32)f->rdx){
     if(fsi >= 0 && lx_futex_tab[fsi].gen != fsnap){
      if(lx_futex_tab[fsi].credit > 0){ lx_futex_tab[fsi].credit--; break; }   /* a WAKE released us */
      fsnap = lx_futex_tab[fsi].gen;
     }
     if(sched_ticks_count() >= dl){ frc = -110; break; }
     if(lx_eintr_pending(pr)){ frc = -4; break; }   /* o90 EINTR: a signal must be able to interrupt a futex wait - Go's SIGQUIT world-stop and SIGURG preemption both depend on it; without this a parked thread never reaches a syscall boundary and signals pend forever (SIGCHLD alone never EINTRs, house rule) */
     net_poll(); thread_sleep_ticks(1);
    }
    if(fsi >= 0) lx_futex_tab[fsi].waiters--;
    f->rax = (u64)(long)frc; return;
   }
   if(fop == 1 || fop == 10){ f->rax = (u64)lx_futex_do_wake(pr, (u64)f->rdi, (int)f->rdx); return; }   /* FUTEX_WAKE / WAKE_BITSET (o120: real accounting - was a stub returning 0, which made count-based wakers like tst_checkpoint_wake loop to their own timeout) */
   if(fop == 9){                                                         /* o91: FUTEX_WAIT_BITSET - like WAIT but the timeout is ABSOLUTE (monotonic, or realtime with op bit 0x100). Rust std's park_timeout and glibc's pthread_cond both wait this way; returning ENOSYS here made rustc abort with 'The futex facility returned an unexpected error code.' Bitset matching is implicit: our waiters poll the word every tick, so any wake (or word change) is seen. */
    if(*ua != (u32)f->rdx){ f->rax = (u64)-11; return; }
    u64 dl = (u64)-1;
    if(f->r10 && (!lx_range_ok(pr, f->r10, 16) || lx_buf_denied(pr, f->r10, 16, false))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ /* o129: a bad timeout pointer is EFAULT at entry (Linux get_timespec64), not an infinite wait */
    if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, false)){
     u64 sec = *(u64*)(uptr)f->r10, nsec = *(u64*)(uptr)(f->r10 + 8);
     if((u32)f->rsi & 0x100){          /* FUTEX_CLOCK_REALTIME: absolute epoch deadline -> ticks-from-now */
      u64 now = rtc_epoch_now();
      if(sec > now) dl = sched_ticks_count() + (sec - now) * 100 + nsec / 10000000ULL;
      else if(nsec) dl = sched_ticks_count();
      else { f->rax = (u64)-110; return; }
     } else {                          /* CLOCK_MONOTONIC absolute, same tick scale as clock_gettime */
      dl = sec * 100 + nsec / 10000000ULL;
      if(dl <= sched_ticks_count()){ f->rax = (u64)-110; return; }
     }
    }
    int fsi = lx_futex_slot(lx_futex_key(pr, (u64)f->rdi), true);   /* o120: same wake accounting as FUTEX_WAIT */
    u32 fsnap = fsi >= 0 ? lx_futex_tab[fsi].gen : 0;
    if(fsi >= 0) lx_futex_tab[fsi].waiters++;
    int frc = 0;
    while(*ua == (u32)f->rdx){
     if(fsi >= 0 && lx_futex_tab[fsi].gen != fsnap){
      if(lx_futex_tab[fsi].credit > 0){ lx_futex_tab[fsi].credit--; break; }
      fsnap = lx_futex_tab[fsi].gen;
     }
     if(sched_ticks_count() >= dl){ frc = -110; break; }
     if(lx_eintr_pending(pr)){ frc = -4; break; }
     net_poll(); thread_sleep_ticks(1);
    }
    if(fsi >= 0) lx_futex_tab[fsi].waiters--;
    f->rax = (u64)(long)frc; return;
   }
   f->rax = (u64)-38; return;
  }
  case 17: case 18: {                        /* pread64 / pwrite64(fd, buf, len, off) */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || (pr->ep[fd].kind != EP_VFS && pr->ep[fd].kind != EP_MEMFD)){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH */
   if(pr->ep[fd].kind == EP_MEMFD){
    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rsi, f->rdx, f->rax == 17)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    lxmfd_t* m = &lx_mfds[pr->ep[fd].vfd];
    f->rax = (f->rax == 17) ? (u64)mfd_read_at(m, f->r10, (u8*)(uptr)f->rsi, f->rdx)
                            : (u64)mfd_write_at(m, f->r10, (const u8*)(uptr)f->rsi, f->rdx);
    return;
   }
   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
   if(lx_buf_denied(pr, f->rsi, f->rdx, f->rax == 17)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   int vfd = pr->ep[fd].vfd;
   { int vf = vfs_fd_flags(vfd); if(vf >= 0 && ((f->rax == 17 && (vf & 3) == 1) || (f->rax == 18 && (vf & 3) == 0))){ f->rax = (u64)-9; return; } }   /* o120: pread/pwrite honor the fd access mode */
   long saved = vfs_lseek(vfd, 0, 1);
   vfs_lseek(vfd, (long)f->r10, 0);
   long n = (f->rax == 17) ? vfs_read(vfd, (void*)(uptr)f->rsi, f->rdx)
                           : vfs_write(vfd, (const void*)(uptr)f->rsi, f->rdx);
   if(saved >= 0) vfs_lseek(vfd, saved, 0);
   f->rax = (u64)n; return;
  }
  case 73: f->rax = 0; return;               /* o90: flock - accept as a no-op. Advisory locks are per-open-file-description and only matter between concurrent processes; the guest runs one go build at a time and Go's go.mod RLock just needs success. Real cross-process exclusion is NOT tracked - documented boundary, same accept class as msync/mprotect. */
  case 74: case 75: f->rax = 0; return;       /* fsync / fdatasync: accepted (WAL is the durability layer) */
  case 77: {                                 /* ftruncate: real for memfd; accepted (no-op) for other kinds, as before */
   int fd = (int)f->rdi;
   if(fd >= 0 && fd <= 1023 && pr->ep[fd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH */
   if(fd >= 0 && fd <= 1023 && pr->ep[fd].kind == EP_MEMFD){
    lxmfd_t* m = &lx_mfds[pr->ep[fd].vfd];
    long ns = (long)f->rsi;
    if(ns < 0){ f->rax = (u64)-22; return; }
    if((u64)ns < m->size && (m->seals & 0x002u)){ f->rax = (u64)-1; return; }   /* F_SEAL_SHRINK */
    if((u64)ns > m->size && (m->seals & 0x004u)){ f->rax = (u64)-1; return; }   /* F_SEAL_GROW */
    if((u64)ns > m->size && !mfd_grow(m, (u64)ns)){ f->rax = (u64)-28; return; }
    m->size = (u64)ns;
    f->rax = 0; return;
   }
   if(fd >= 0 && fd <= 1023 && pr->ep[fd].kind == EP_VFS && fs_is_ext2()){
    if((long)f->rsi < 0){ f->rax = (u64)-22; return; }
    const char* fp = vfs_fd_path(pr->ep[fd].vfd);
    if(fp){ long lbr = lx_lease_break_wait(pr, fp, 1, true); if(lbr < 0){ f->rax = (u64)lbr; return; } }   /* o128 */
    f->rax = (fp && fs_truncate_file(fp, f->rsi)) ? 0 : (u64)-2; return;
   }
   f->rax = 0; return;
  }
  case 133: case 259: {                      /* mknod / mknodat - o120: S_IFIFO (mkfifo) is real on ext2; device nodes have no registry -> EPERM */
   u64 pva = (f->rax == 133) ? f->rdi : f->rsi;
   u32 mmode = (u32)((f->rax == 133) ? f->rsi : f->rdx);
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, pva, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
   char* apath = lx_pscratch(pr, 1);
   if(f->rax == 259 && path[0] != '/' && (int)f->rdi != -100 && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){
    int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; }
   } else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   if((mmode & 0xF000) != 0x1000){ f->rax = (u64)-1; return; }
   if(!fs_is_ext2()){ f->rax = (u64)-1; return; }
   { vfs_stat_t st; if(vfs_stat_nofollow(apath, &st) == 0){ f->rax = (u64)-17; return; } }
   f->rax = fs_create_fifo(apath, (mmode & 0777) & ~(u32)pr->lx_umask) ? 0 : (u64)-28; return;
  }
  case 83: case 258: {                       /* mkdir / mkdirat(dirfd, path, mode) */
   u64 pathva = (f->rax == 83) ? f->rdi : f->rsi;
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, pathva, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o104hunt; o228: buffer PATH_MAX */
   char* apath = lx_pscratch(pr, 1);
   if(f->rax == 258 && path[0] != '/' && (int)f->rdi != -100 && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){ int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }   /* o81: mkdirat dfd */
   else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   { vfs_stat_t st; int src = vfs_stat_nofollow(apath, &st);   /* o104hunt: any existing node is EEXIST (was: dirs only); a parent that is a regular file surfaces ENOTDIR from the walk (mkdir04) */
     if(src == 0){ f->rax = (u64)-17; return; }
     if(src == -20 || src == -40){ f->rax = (u64)(long)src; return; } }
   if(!lx_parent_writable(pr, apath)){ f->rax = (u64)-13; return; }   /* o104hunt: mkdir04 - creating in a foreign 0700 directory is EACCES */
   bool isdir = false; u32 sz = 0;
   if(fs_path_info(apath, &isdir, &sz) && isdir){ f->rax = (u64)-17; return; }
   bool mok = fs_mkdir(apath);
   if(mok && fs_is_ext2()){
    /* o120perm: the mode argument was silently dropped (ext2_mkdir
     * hardcodes 0755 - a requested 0700 directory landed world-readable
     * and rmdir03's sticky 1777 never materialized). Land it the way
     * open-create lands its mode. FAT keeps its attr approximation. */
    u32 mmode = (u32)((f->rax == 83) ? f->rsi : f->rdx) & 07777;
    mmode &= ~(u32)pr->lx_umask;
    vfs_chmod(apath, mmode);
   }
   if(mok && (pr->lx_euid || pr->lx_egid)) vfs_chown(apath, true, (u32)pr->lx_euid, (u32)pr->lx_egid);   /* o104hunt: creator stamp, as in open */
   if(mok){
    /* o120perm: setgid parent - the new directory takes the parent's
     * group AND inherits the setgid bit itself (mkdir02) */
    vfs_stat_t pst;
    if(lx_parent_stat(pr, apath, &pst) && (pst.mode & 02000)){
     vfs_chown(apath, true, (u32)-1, pst.gid);
     vfs_stat_t nst;
     if(vfs_stat(apath, &nst) == 0 && !(nst.mode & 02000)) vfs_chmod(apath, (nst.mode & 07777) | 02000);
    }
   }
   f->rax = mok ? 0 : (u64)-2; return;
  }
  case 87: case 263: case 84: {              /* unlink / unlinkat / rmdir - o82: rmdir was missing entirely; dpkg's secure-remove cleanup calls rmdir() even on plain files and treats ENOSYS as fatal */
   u64 pathva = (f->rax == 263) ? f->rsi : f->rdi;
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, pathva, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o104hunt; o228: buffer PATH_MAX */
   char* apath = lx_pscratch(pr, 1);
   if(f->rax == 263 && path[0] != '/' && (int)f->rdi != -100 && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){ int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }   /* o81: unlinkat dfd */
   else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   if(path[0] == 0){ f->rax = (u64)-2; return; }   /* o120perm: unlink("") is ENOENT, not the cwd's EISDIR (unlink07) */
   bool is_rmdir = (f->rax == 84) || (f->rax == 263 && (f->rdx & 0x200));   /* AT_REMOVEDIR is unlinkat's 3rd argument (rdx) */   /* o104hunt: type/errno pre-check for the whole family - unlink of a directory was silently succeeding (unlink08), and every failure collapsed to ENOENT */
   { vfs_stat_t st; int src = vfs_stat_nofollow(apath, &st);
     if(src != 0){ f->rax = (u64)(long)src; return; }
     if(is_rmdir){ if(!st.is_dir){ f->rax = (u64)-20; return; } }
     else if(st.is_dir){ f->rax = (u64)-21; return; } }   /* EISDIR */
   if(!lx_parent_writable(pr, apath)){ f->rax = (u64)-13; return; }   /* o104hunt: removing a name needs write+search on the containing directory (unlink08) */
   { vfs_stat_t pst, est;
     if(pr->lx_euid != 0 && lx_parent_stat(pr, apath, &pst) && (pst.mode & 01000) && vfs_stat_nofollow(apath, &est) == 0 && pr->lx_euid != (int)est.uid && pr->lx_euid != (int)pst.uid){ f->rax = (u64)-1; return; } }   /* o120perm: sticky directory - only the entry's owner, the directory's owner or root may remove the name (EPERM; rmdir03) */
   bool unl_ok = fs_unlink(apath);
   if(unl_ok) ux_path_unlinked(apath);
   if(lx_is_cache_path(apath)){ serial_text("[LX] unlink path="); serial_text(apath); serial_text(" ok="); serial_hex32(unl_ok ? 1 : 0); serial_text("\r\n"); }
   f->rax = unl_ok ? 0 : (is_rmdir ? (u64)-39 : (u64)-2); return;   /* o104hunt: a dir that passed the checks but refuses unlink is non-empty */
  }
  case 82: {                                 /* rename(old, new) */
   char* p1 = lx_pscratch(pr, 0); char* p2 = lx_pscratch(pr, 1);
   { int c1 = lx_copy_path(pr, p1, f->rdi, LX_PATH_BUF); if(c1){ f->rax = (u64)(long)c1; return; } int c2 = lx_copy_path(pr, p2, f->rsi, LX_PATH_BUF); if(c2){ f->rax = (u64)(long)c2; return; } }   /* o228 */
   char* a1 = lx_pscratch(pr, 2); char* a2 = lx_pscratch(pr, 3); { int r1 = resolve_into_big(pr, p1, a1); if(r1){ f->rax = (u64)(long)r1; return; } int r2 = resolve_into_big(pr, p2, a2); if(r2){ f->rax = (u64)(long)r2; return; } }
   f->rax = fs_rename(a1, a2) ? 0 : (u64)-2; return;
  }
  case 264: case 316: {                      /* renameat / renameat2 — P1 (dirfd: AT_FDCWD or a VFS dir fd) */
   int dfd1 = (int)f->rdi, dfd2 = (int)f->rdx;
   char* p1 = lx_pscratch(pr, 0); char* p2 = lx_pscratch(pr, 1);
   { int c1 = lx_copy_path(pr, p1, f->rsi, LX_PATH_BUF); if(c1){ f->rax = (u64)(long)c1; return; } int c2 = lx_copy_path(pr, p2, f->r10, LX_PATH_BUF); if(c2){ f->rax = (u64)(long)c2; return; } }   /* o228 */
   char* a1 = lx_pscratch(pr, 2); char* a2 = lx_pscratch(pr, 3);
   { int r1 = lx_at_resolve_big(pr, dfd1, p1, a1); if(r1){ f->rax = (u64)(long)r1; return; } int r2 = lx_at_resolve_big(pr, dfd2, p2, a2); if(r2){ f->rax = (u64)(long)r2; return; } }
   if(f->rax == 316 && f->r8){                                  /* renameat2 flags (arg5) */
    if(f->r8 == 1){ bool d = false; u64 sz = 0; if(fs_path_info64(a2, &d, &sz)){ f->rax = (u64)-17; return; } }   /* RENAME_NOREPLACE */
    else { f->rax = (u64)-22; return; }                          /* EXCHANGE/WHITEOUT unsupported */
   }
   f->rax = fs_rename(a1, a2) ? 0 : (u64)-2; return;
  }
  case 265: case 266: {                     /* linkat / symlinkat - o80 (glibc coreutils route here, not 86/88) */
   if(f->rax == 266){                        /* symlinkat(target, newdirfd, linkpath) */
    char tgt[1025], p2[LX_PATH_BUF];
    if(!lx_copy_str(pr, tgt, f->rdi, sizeof(tgt))){ f->rax = (u64)-14; return; }   /* o228: target cap is the ext2 single-block limit (1024), not 128 */
    { int cpr = lx_copy_path(pr, p2, f->rdx, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o104hunt */
    if(p2[0] == 0){ f->rax = (u64)-2; return; }
    char* a2 = lx_pscratch(pr, 3);
    { int rr = lx_at_resolve_big(pr, (int)f->rsi, p2, a2); if(rr){ f->rax = (u64)(long)rr; return; } }
    { vfs_stat_t st; int src = vfs_stat_nofollow(a2, &st);   /* o104hunt: EEXIST/ENOTDIR/EACCES pre-checks, as in symlink */
      if(src == 0){ f->rax = (u64)-17; return; }
      if(src == -20 || src == -40){ f->rax = (u64)(long)src; return; }
      if(src == -2 && !lx_parent_writable(pr, a2)){ f->rax = (u64)-13; return; } }
    bool sok = fs_symlink(tgt, a2);
    if(sok && (pr->lx_euid || pr->lx_egid)) vfs_chown(a2, false, (u32)pr->lx_euid, (u32)pr->lx_egid);
    if(sok) lx_inherit_gid(pr, a2, false);   /* o120perm: setgid parent group, as for files */
    f->rax = sok ? 0 : (u64)-2; return;
   }                                         /* linkat(olddirfd, old, newdirfd, new, flags) */
   char* p1 = lx_pscratch(pr, 0); char* p2 = lx_pscratch(pr, 1);
   { int c1 = lx_copy_path(pr, p1, f->rsi, LX_PATH_BUF); if(c1){ f->rax = (u64)(long)c1; return; } int c2 = lx_copy_path(pr, p2, f->r10, LX_PATH_BUF); if(c2){ f->rax = (u64)(long)c2; return; } }   /* o228 */
   char* a1 = lx_pscratch(pr, 2); char* a2 = lx_pscratch(pr, 3);
   { int r1 = lx_at_resolve_big(pr, (int)f->rdi, p1, a1); if(r1){ f->rax = (u64)(long)r1; return; } int r2 = lx_at_resolve_big(pr, (int)f->rdx, p2, a2); if(r2){ f->rax = (u64)(long)r2; return; } }
   f->rax = fs_link(a1, a2) ? 0 : (u64)-2; return;
  }
  case 261: {                                /* futimens(fd, times) - o80: same times rules as utimensat */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_VFS){ f->rax = (u64)-9; return; }
   const char* fp = vfs_fd_path(pr->ep[fd].vfd);
   if(!fp){ f->rax = (u64)-9; return; }
   { char* vc = lx_pscratch(pr, 1); if(lx_canon_path(pr, fp, vc)) fp = vc; }   /* o228b: same canonicalization as chdir */
   char* apath = lx_pscratch(pr, 1); u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228 */
   u64 a = (u64)-1, m = (u64)-1;
   if(f->rsi){
    if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    const u64* ts = (const u64*)(uptr)f->rsi;
    u64 now = rtc_epoch_now();
    if(ts[1] == 0x3ffffffeULL) a = (u64)-1; else if(ts[1] == 0x3fffffffULL) a = now; else a = ts[0];
    if(ts[3] == 0x3ffffffeULL) m = (u64)-1; else if(ts[3] == 0x3fffffffULL) m = now; else m = ts[2];
   } else { a = m = rtc_epoch_now(); }
   if(!fs_is_ext2()){ f->rax = 0; return; }
   f->rax = fs_utimens(apath, true, a, m) ? 0 : (u64)-2; return;
  }
  case 76: {                                 /* truncate(path, len) - o80: real on ext2 */
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, f->rdi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o104hunt; o228: buffer PATH_MAX */
   if(path[0] == 0){ f->rax = (u64)-2; return; }   /* o104hunt: empty path is ENOENT, not the cwd directory's EISDIR */
   if(!fs_is_ext2()){ f->rax = (u64)-38; return; }
   if((long)f->rsi < 0){ f->rax = (u64)-22; return; }
   char* apath = lx_pscratch(pr, 1); { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   { long lbr = lx_lease_break_wait(pr, apath, 1, true); if(lbr < 0){ f->rax = (u64)lbr; return; } }   /* o128: truncate breaks leases (fcntl33) */
   { vfs_stat_t st; int src = vfs_stat(apath, &st);   /* o104hunt: invalid targets were succeeding or collapsing to ENOENT (truncate03) */
     if(src != 0){ f->rax = (u64)(long)src; return; }
     if(st.is_dir){ f->rax = (u64)-21; return; }   /* EISDIR */
     if(pr->lx_euid != 0){ u32 m = st.mode & 0777; u32 bits = (pr->lx_euid == (int)st.uid) ? (m >> 6) : (pr->lx_egid == (int)st.gid) ? (m >> 3) : m; if(!(bits & 2)){ f->rax = (u64)-13; return; } }   /* o104hunt: truncate needs write permission on the file itself (0444 file as nobody) */
     if((u64)(long)f->rsi > pr->lx_rlim_fsize){ f->rax = (u64)-27; return; } }   /* o104hunt: EFBIG past RLIMIT_FSIZE (the test blocks SIGXFSZ; signal delivery itself is not modeled) */
   f->rax = fs_truncate_file(apath, f->rsi) ? 0 : (u64)-2; return;
  }
  case 86: {                                 /* link(old, new) - o80: ext2 hard links */
   char* p1 = lx_pscratch(pr, 0); char* p2 = lx_pscratch(pr, 1);
   { int c1 = lx_copy_path(pr, p1, f->rdi, LX_PATH_BUF); if(c1){ f->rax = (u64)(long)c1; return; } int c2 = lx_copy_path(pr, p2, f->rsi, LX_PATH_BUF); if(c2){ f->rax = (u64)(long)c2; return; } }   /* o228 */
   char* a1 = lx_pscratch(pr, 2); char* a2 = lx_pscratch(pr, 3); { int r1 = resolve_into_big(pr, p1, a1); if(r1){ f->rax = (u64)(long)r1; return; } int r2 = resolve_into_big(pr, p2, a2); if(r2){ f->rax = (u64)(long)r2; return; } }
   f->rax = fs_link(a1, a2) ? 0 : (u64)-2; return;
  }
  case 88: {                                 /* symlink(target, linkpath) - o80 */
   char tgt[1025], p2[LX_PATH_BUF];
   if(!lx_copy_str(pr, tgt, f->rdi, sizeof(tgt))){ f->rax = (u64)-14; return; }   /* bad target stays EFAULT, judged first (symlink03); o228: target cap is the ext2 single-block limit */
   { int cpr = lx_copy_path(pr, p2, f->rsi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o104hunt */
   if(p2[0] == 0){ f->rax = (u64)-2; return; }
   char* a2 = lx_pscratch(pr, 3); { int rr = resolve_into_big(pr, p2, a2); if(rr){ f->rax = (u64)(long)rr; return; } }
   { vfs_stat_t st; int src = vfs_stat_nofollow(a2, &st);   /* o104hunt: every failure used to collapse to ENOENT - EEXIST, ENOTDIR (linkpath through a file) and EACCES (0444 parent, nobody) were all unreachable */
     if(src == 0){ f->rax = (u64)-17; return; }
     if(src == -20 || src == -40){ f->rax = (u64)(long)src; return; }
     if(src == -2 && !lx_parent_writable(pr, a2)){ f->rax = (u64)-13; return; } }
   bool sok = fs_symlink(tgt, a2);
   if(sok && (pr->lx_euid || pr->lx_egid)) vfs_chown(a2, false, (u32)pr->lx_euid, (u32)pr->lx_egid);
   if(sok) lx_inherit_gid(pr, a2, false);   /* o120perm: setgid parent group, as for files */
   f->rax = sok ? 0 : (u64)-2; return;
  }
  case 92: case 94: case 93: case 260: {     /* chown / lchown / fchown / fchownat - o82: tar-as-root and dpkg chown extracted files; ENOSYS here is fatal to tar */
   char* apath = lx_pscratch(pr, 1);   /* o228: was [128] */
   if(f->rax == 93){
    int fd = (int)f->rdi;
    if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
    if(pr->ep[fd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH fchown */
    if(pr->ep[fd].kind != EP_VFS){ f->rax = 0; return; }
    const char* fp = vfs_fd_path(pr->ep[fd].vfd);
    if(!fp){ f->rax = (u64)-9; return; }
    u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228: bound follows the widened apath */
    f->rax = (u64)lx_do_chown(pr, apath, true, (u32)f->rsi, (u32)f->rdx); return;
   }
   u64 pva = (f->rax == 260) ? f->rsi : f->rdi;
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, pva, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
   u32 uid, gid; bool follow = f->rax != 94;
   if(f->rax == 260){
    uid = (u32)f->rdx; gid = (u32)f->r10;
    if(f->r8 & 0x100) follow = false;                       /* AT_SYMLINK_NOFOLLOW */
    if(path[0] == 0 && (f->r8 & 0x1000)){                   /* AT_EMPTY_PATH: the dfd itself */
     int fd = (int)f->rdi;
     if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_VFS){ f->rax = (u64)-9; return; }
     const char* fp = vfs_fd_path(pr->ep[fd].vfd);
     if(!fp){ f->rax = (u64)-9; return; }
     u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228: bound follows the widened apath */
     f->rax = (u64)lx_do_chown(pr, apath, true, uid, gid); return;
    }
    int pfd = lx_proc_fd_num(path);   /* o104hunt: musl fchown() fallback form, as in fchmodat */
    if(pfd >= 0){
     if(pfd > 1023 || !pr->ep[pfd].kind || pr->ep[pfd].opath || pr->ep[pfd].kind != EP_VFS){ f->rax = (u64)-9; return; }
     const char* fp = vfs_fd_path(pr->ep[pfd].vfd);
     if(!fp){ f->rax = (u64)-9; return; }
     u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228: bound follows the widened apath */
    }
    else if(path[0] != '/' && (int)f->rdi != -100 && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){ int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
    else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   } else {
    uid = (u32)f->rsi; gid = (u32)f->rdx;
    int pfd = lx_proc_fd_num(path);   /* o104hunt: musl fchown() fallback is plain chown("/proc/self/fd/N") (open13) */
    if(pfd >= 0){
     if(pfd > 1023 || !pr->ep[pfd].kind || pr->ep[pfd].opath || pr->ep[pfd].kind != EP_VFS){ f->rax = (u64)-9; return; }
     const char* fp = vfs_fd_path(pr->ep[pfd].vfd);
     if(!fp){ f->rax = (u64)-9; return; }
     u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228: bound follows the widened apath */
    }
    else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   }
   f->rax = (u64)lx_do_chown(pr, apath, follow, uid, gid); return;
  }
  case 90: case 91: case 268: case 452: {    /* chmod / fchmod / fchmodat / fchmodat2 - o80; 452 o82 (dpkg-deb extraction sets modes with it; flags arg accepted, our chmod has no follow distinction to apply) */
   char* apath = lx_pscratch(pr, 1);   /* o228: was [128] */
   u32 mode;
   if(f->rax == 90){
    char* path = lx_pscratch(pr, 0);
    { int cpr = lx_copy_path(pr, path, f->rdi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
    int pfd = lx_proc_fd_num(path);   /* o104hunt: musl fchmod() fallback is plain chmod("/proc/self/fd/N") - same ep resolution as the *at form (open13) */
    if(pfd >= 0){
     if(pfd > 1023 || !pr->ep[pfd].kind || pr->ep[pfd].opath || pr->ep[pfd].kind != EP_VFS){ f->rax = (u64)-9; return; }
     const char* fp = vfs_fd_path(pr->ep[pfd].vfd);
     if(!fp){ f->rax = (u64)-9; return; }
     u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228: bound follows the widened apath */
    }
    else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
    mode = (u32)f->rsi;
   } else if(f->rax == 91){
    int fd = (int)f->rdi;
    if(fd >= 0 && fd <= 1023 && pr->ep[fd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH fchmod */
    if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_VFS){ f->rax = (u64)-9; return; }
    const char* fp = vfs_fd_path(pr->ep[fd].vfd);
    if(!fp){ f->rax = (u64)-9; return; }
    u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228: bound follows the widened apath */
    mode = (u32)f->rsi;
   } else {
    char* path = lx_pscratch(pr, 0);
    { int cpr = lx_copy_path(pr, path, f->rsi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
    int pfd = lx_proc_fd_num(path);   /* o104hunt: musl fchmod() falls back to fchmodat("/proc/self/fd/N") when fchmod fails - resolve it against the target ep so an O_PATH fd fails EBADF here too instead of masking the error as ENOENT (open13) */
    if(pfd >= 0){
     if(pfd > 1023 || !pr->ep[pfd].kind || pr->ep[pfd].opath || pr->ep[pfd].kind != EP_VFS){ f->rax = (u64)-9; return; }
     const char* fp = vfs_fd_path(pr->ep[pfd].vfd);
     if(!fp){ f->rax = (u64)-9; return; }
     u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228: bound follows the widened apath */
    }
    else { int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
    mode = (u32)f->rdx;
   }
   /* o120perm: chmod is owner-only for non-root callers (EPERM), and a
    * non-root caller outside the file's group loses the setgid bit
    * (chmod05: 043777 landed where 041777 belongs). */
   { vfs_stat_t st;
     if(vfs_stat(apath, &st) != 0){ f->rax = (u64)-2; return; }
     if(pr->lx_euid != 0){
      if(pr->lx_euid != (int)st.uid){ f->rax = (u64)-1; return; }
      if(pr->lx_egid != (int)st.gid) mode &= ~02000u;
     }
   }
   int rc = vfs_chmod(apath, mode);
   f->rax = rc == 0 ? 0 : (u64)-2; return;
  }
  case 280: {                                /* utimensat(dirfd, path, times, flags) - o80 */
   u64 a = (u64)-1, m = (u64)-1;             /* UTIME_OMIT sentinels */
   if(f->rdx){
    if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    const u64* ts = (const u64*)(uptr)f->rdx;
    u64 now = rtc_epoch_now();
    /* timespec: {i64 sec, i64 nsec} x2; nsec 0x3ffffffe=OMIT, 0x3fffffff=NOW */
    if(ts[1] == 0x3ffffffeULL) a = (u64)-1; else if(ts[1] == 0x3fffffffULL) a = now; else a = ts[0];
    if(ts[3] == 0x3ffffffeULL) m = (u64)-1; else if(ts[3] == 0x3fffffffULL) m = now; else m = ts[2];
   } else { a = m = rtc_epoch_now(); }
   char* apath = lx_pscratch(pr, 1);   /* o228: was [128] */
   if(f->rsi){
    char* path = lx_pscratch(pr, 0);
    { int cpr = lx_copy_path(pr, path, f->rsi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
    { int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   } else {
    int fd = (int)f->rdi;
    if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_VFS){ f->rax = (u64)-9; return; }
    const char* fp = vfs_fd_path(pr->ep[fd].vfd);
    if(!fp){ f->rax = (u64)-9; return; }
    u32 i = 0; while(fp[i] && i < (u32)LX_PATH_BUF - 1){ apath[i] = fp[i]; i++; } apath[i] = 0;   /* o228: bound follows the widened apath */
   }
   if(!fs_is_ext2()){ f->rax = 0; return; }   /* legacy accept on FAT family */
   bool follow = !(f->r10 & 0x100);          /* AT_SYMLINK_NOFOLLOW */
   f->rax = fs_utimens(apath, follow, a, m) ? 0 : (u64)-2; return;
  }
  case 13: {                                  /* rt_sigaction(sig, act, oact, size) */
   if(f->r10 != 8){ f->rax = (u64)-22; return; }   /* o132: sigsetsize must be sizeof(sigset_t) */
   int sig = (int)f->rdi;
   if(sig < 1 || sig > 64){ f->rax = (u64)-22; return; }  /* o90: was 34 - Go getsig(35) in initsig threw sigaction failed */
   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* oa = (u64*)(uptr)f->rdx; oa[0] = pr->lx_sighand[sig]; oa[1] = pr->lx_sigact_flags[sig]; oa[2] = pr->lx_sigact_restorer[sig]; oa[3] = pr->lx_sigact_mask[sig]; }
   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    const u64* a = (const u64*)(uptr)f->rsi;
    pr->lx_sighand[sig] = a[0]; pr->lx_sigact_flags[sig] = a[1]; pr->lx_sigact_restorer[sig] = a[2]; pr->lx_sigact_mask[sig] = a[3]; }
   f->rax = 0; return;
  }
  case 15: {                                  /* A-4: rt_sigreturn - restore the stashed frame */
   lxthr_t* srt = lx_cur_thr();
   if(!srt || srt->sigsp <= 0){ f->rax = (u64)-38; return; }
   srt->sigsp--;
   u64 m = srt->sigstk_mask[srt->sigsp];
   u64 ssp = srt->sigstk_sp[srt->sigsp];
   *f = srt->sigstk[srt->sigsp];
   srt->sigmask = m;
   /* A-9: the handler may have EDITED the ucontext (ART's fault
      handler redirects rip/rsp to throw an exception from a fault).
      Real rt_sigreturn restores registers from the user ucontext, so
      do that; an untouched ucontext mirrors the stash exactly. */
   if(ssp && lx_range_ok(pr, ssp + 128 + 40, 18 * 8)){
    u64* g = (u64*)(uptr)(ssp + 128 + 40);
    f->r8=g[0]; f->r9=g[1]; f->r10=g[2]; f->r11=g[3]; f->r12=g[4]; f->r13=g[5]; f->r14=g[6]; f->r15=g[7];
    f->rdi=g[8]; f->rsi=g[9]; f->rbp=g[10]; f->rbx=g[11]; f->rdx=g[12]; f->rax=g[13]; f->rcx=g[14];
    f->rsp=g[15]; f->rip=g[16]; f->rflags=g[17];
   }
   return;
  }
  case 14: {                                  /* rt_sigprocmask(how, set, oset, size) - per-thread mask (o90) */
   if(f->r10 != 8){ f->rax = (u64)-22; return; }   /* o132: sigsetsize must be sizeof(sigset_t) */
   lxthr_t* pmt = lx_cur_thr();
   if(!pmt){ f->rax = (u64)-38; return; }
   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 8) || lx_buf_denied(pr, f->rdx, 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    *(u64*)(uptr)f->rdx = pmt->sigmask; }
   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 8) || lx_buf_denied(pr, f->rsi, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64 v = *(u64*)(uptr)f->rsi;
    if(f->rdi == 0) pmt->sigmask |= v; else if(f->rdi == 1) pmt->sigmask &= ~v;
    else if(f->rdi == 2) pmt->sigmask = v; else { f->rax = (u64)-22; return; } }
   f->rax = 0; return;
  }
  case 131: {                                  /* sigaltstack(ss=rdi, oss=rsi) - per-thread (o96) */
   lxthr_t* alt = lx_cur_thr();
   if(!alt){ f->rax = (u64)-38; return; }
   if(f->rsi){ if(!lx_range_ok(pr, f->rsi, 24) || lx_buf_denied(pr, f->rsi, 24, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* o = (u64*)(uptr)f->rsi; o[0] = alt->alt_sp; o[1] = alt->alt_flags; o[2] = alt->alt_size; }
   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 24) || lx_buf_denied(pr, f->rdi, 24, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* n = (u64*)(uptr)f->rdi;
    if(n[1] & 2){ alt->alt_flags = 2; }                        /* SS_DISABLE */
    else { alt->alt_sp = n[0]; alt->alt_size = n[2]; alt->alt_flags = 0; } }
   f->rax = 0; return; }
  case 125: {                                /* capget(hdr, data) - A-9: report an empty capability set (bionic's drop_capabilities only needs the call to exist) */
   if(f->rsi && (!lx_range_ok(pr, f->rsi, 24) || lx_buf_denied(pr, f->rsi, 24, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(f->rsi && lx_range_ok(pr, f->rsi, 24)){ u8* d = (u8*)(uptr)f->rsi; for(int i = 0; i < 24; i++) d[i] = 0; }
   f->rax = 0; return;
  }
  case 126: f->rax = 0; return;               /* capset: accepted (guest processes are unprivileged anyway) */
  case 62: case 200: case 234: case 297: {
   if(f->rax == 62) process_reap_detached();   /* o104: see wait4 - kill(pid, 0) existence probes should not see long-dead orphans */
   /* kill / tkill / tgkill / rt_tgsigqueueinfo - A-4: real targeting, delivery at the boundary; 297 (2026-10-26) shares tgkill's register layout (rsi=tid, rdx=sig); its siginfo payload is not carried, the signal itself is what abort() needs */
   int sig, tp; bool by_tid = false;
   if(f->rax == 234 || f->rax == 297){ tp = (int)f->rsi; sig = (int)f->rdx; by_tid = true; }
   else if(f->rax == 200){ tp = (int)f->rdi; sig = (int)f->rsi; by_tid = true; }
   else { tp = (int)f->rdi; sig = (int)f->rsi; }
   if(sig < 0 || sig > 64){ f->rax = (u64)-22; return; }
   int hit = 0;
   if(by_tid || tp > 0){
    proc_t* t = proc_by_tid(tp);
    if(t && t->linux){ hit = 1; if(sig){ if(by_tid) lx_raise_thread(tp, sig); else lx_raise(t, sig); } }   /* o90: tkill/tgkill are thread-directed (Go's SIGURG preemption targets one thread); kill(pid) stays process-directed */
   } else {
    for(int i = 0; i < MAXPROCS; i++){
     proc_t* t = &procs[i];
     if(!t->used || !t->linux) continue;
     bool m = (tp == 0) ? (t->lx_pgid == pr->lx_pgid) : (tp == -1) ? true : (t->lx_pgid == -tp);
     if(m){ hit = 1; if(sig) lx_raise(t, sig); }
    }
   }
   f->rax = hit ? 0 : (tp == 1 && !by_tid) ? 0 : (u64)-3; return;   /* o104: pid 1 is the init-equivalent - it exists and absorbs signals (kill10's orphaned managers signal it); tid 1 itself is a kernel thread here, never an LX proc */
  }
  case 22: case 293: {                        /* pipe / pipe2(fds, flags) */
   if(!lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   int pi = -1; for(int k = 0; k < LX_NPIPE; k++) if(!pipes[k].used){ pi = k; break; }
   if(pi < 0){ f->rax = (u64)-24; return; }
   int rfd = ep_alloc(pr); if(rfd < 0){ f->rax = (u64)-24; return; }
   pr->ep[rfd].kind = EP_PIPE_R; pr->ep[rfd].pipe = (u8)pi; pr->ep[rfd].nb = (f->rax == 293 && (f->rsi & 0x800));
   pr->ep[rfd].cx = (f->rax == 293 && (f->rsi & 0x80000)) ? 1 : 0;   /* A-7: pipe2 O_CLOEXEC */
   int wfd = ep_alloc(pr);
   if(wfd < 0){ pr->ep[rfd].kind = EP_EMPTY; f->rax = (u64)-24; return; }
   pr->ep[wfd].kind = EP_PIPE_W; pr->ep[wfd].pipe = (u8)pi; pr->ep[wfd].nb = pr->ep[rfd].nb; pr->ep[wfd].cx = pr->ep[rfd].cx;
   pipes[pi].used = true; pipes[pi].r = 0; pipes[pi].w = 0; pipes[pi].cnt = 0; if(!pipes[pi].buf) pipes[pi].buf = (u8*)kmalloc(PIPE_CAP); pipes[pi].readers = 1; pipes[pi].writers = 1; pipes[pi].fifo_slot = -1;
   int* o = (int*)(uptr)f->rdi; o[0] = rfd; o[1] = wfd; f->rax = 0; return;
  }
  case 228: case 229: case 403: case 404: {   /* clock_gettime / clock_getres (+ time64 twins: same 16-byte timespec here) */
   int is_res = (f->rax == 229 || f->rax == 404);
   int clk = (int)f->rdi;
   /* o127: validate the clock BEFORE touching the user pointer
      (kernel order: EINVAL precedes EFAULT; LTP clock_gettime02).
      Valid static clocks are 0..9 and 11 (TAI); dynamic cpuclock
      encodings (negative or >= MAX_CLOCKS=16) are not supported.
      Previously every nonzero id silently returned MONOTONIC, so
      bogus ids "passed unexpectedly". */
   if(!((clk >= 0 && clk <= 9) || clk == 11)){ f->rax = (u64)-22; return; }
   if(is_res && !f->rsi){ f->rax = 0; return; }          /* clock_getres may take NULL */
   if(!lx_range_ok(pr, f->rsi, 16)){ f->rax = (u64)-14; return; }
   if(lx_buf_denied(pr, f->rsi, 16, true)){ f->rax = (u64)-14; return; }   /* o127: a PROT_NONE target (LTP tst_get_bad_addr) passes the numeric range check - writing through it faulted in kernel mode and halted the machine mid-clock_gettime02 */
   u64* ts = (u64*)(uptr)f->rsi;
   if(is_res){ ts[0] = 0; ts[1] = 10000000; f->rax = 0; return; }
   if(clk == 0 || clk == 5 || clk == 8 || clk == 11){ lx_realtime_now(&ts[0], &ts[1]); }   /* REALTIME family (+COARSE/ALARM/TAI approximations), tick-resolution since o104hunt */
   else if(clk == 2 || clk == 3){                        /* PROCESS / THREAD CPUTIME: real tick accounting, not wall ticks */
    u64 tot = 0, a, b;
    if(clk == 3){ sched_tid_times(sched_current_tid(), &a, &b); tot = a + b; }
    else { sched_tid_times(pr->tid, &a, &b); tot = a + b;   /* same summation /proc/self/stat uses */
           for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr && lx_thrs[i].tid != pr->tid){ sched_tid_times(lx_thrs[i].tid, &a, &b); tot += a + b; } }
    ts[0] = tot / 100; ts[1] = (tot % 100) * 10000000ULL;
   }
   else { u64 ns = lx_mono_ns(); ts[0] = ns / 1000000000ULL; ts[1] = ns % 1000000000ULL; }   /* MONOTONIC family + BOOTTIME, HPET-interpolated since o104hunt */
   f->rax = 0; return;
  }
  case 96: {                                  /* gettimeofday(tv, tz) */
   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 16) || lx_buf_denied(pr, f->rdi, 16, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* tv = (u64*)(uptr)f->rdi; { u64 s, n; lx_realtime_now(&s, &n); tv[0] = s; tv[1] = n / 1000; } }   /* o104hunt: usec from the tick-anchored realtime source */
   f->rax = 0; return;
  }
  case 35: {                                 /* nanosleep(req=rdi, rem=rsi) - always relative */
   if(!lx_range_ok(pr, f->rdi, 16) || lx_buf_denied(pr, f->rdi, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64* tq = (u64*)(uptr)f->rdi;
   if((long)tq[0] < 0 || (long)tq[1] < 0 || tq[1] >= 1000000000ULL){ f->rax = (u64)-22; return; }   /* o104: invalid timespec is EINVAL (nanosleep04) */
   long ms = (long)(tq[0] * 1000 + tq[1] / 1000000);
   u64 dl = sched_ticks_count() + (u64)(ms / 10 + 1);
   /* o96: must poll lx_eintr_pending per tick, not sleep straight to
      the deadline (o90's shortcut). A straight deadline sleep never
      notices a timer firing mid-sleep, so interval expirations
      coalesce into one pending bit and the sleep never EINTRs -
      Python's 0.3/0.2 interval probe counted 1 instead of 3. */
   while(sched_ticks_count() < dl){
    if(lx_eintr_pending(pr)){
     if(f->rsi && (!lx_range_ok(pr, f->rsi, 16) || lx_buf_denied(pr, f->rsi, 16, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     if(f->rsi && lx_range_ok(pr, f->rsi, 16) && !lx_buf_denied(pr, f->rsi, 16, true)){
      u64 remt = dl - sched_ticks_count();
      u64* rq = (u64*)(uptr)f->rsi;
      rq[0] = (remt * 10) / 1000; rq[1] = ((remt * 10) % 1000) * 1000000ULL;
     }
     f->rax = (u64)-4; return;
    }
    net_poll(); thread_sleep_ticks(1);
   }
   f->rax = 0; return;
  }
  case 230: {                                /* clock_nanosleep(clk, flags, req, rem) - o96: TIMER_ABSTIME honored */
   int clk = (int)f->rdi;
   if(clk < 0 || clk > 10){ f->rax = (u64)-22; return; }
   if(!lx_range_ok(pr, f->rdx, 16) || lx_buf_denied(pr, f->rdx, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64* tq = (u64*)(uptr)f->rdx;
   if((long)tq[0] < 0 || (long)tq[1] < 0 || tq[1] >= 1000000000ULL){ f->rax = (u64)-22; return; }   /* o104: same EINVAL rule as nanosleep */
   u64 now = sched_ticks_count();
   u64 dl;
   if(f->rsi & 1){   /* TIMER_ABSTIME: req is absolute in the clock's base */
    if(clk == 0){   /* REALTIME abstime against the tick-anchored source (o104hunt) */
     u64 rs, rn; lx_realtime_now(&rs, &rn);
     if(tq[0] < rs || (tq[0] == rs && tq[1] <= rn)){ f->rax = 0; return; }
     u64 dsec = tq[0] - rs, dnsec;
     if(tq[1] >= rn) dnsec = tq[1] - rn; else { dsec -= 1; dnsec = tq[1] + 1000000000ULL - rn; }
     dl = now + dsec * 100 + dnsec / 10000000ULL;
    } else {   /* tick base: MONOTONIC and friends share clock_gettime's ticks */
     u64 tgt = tq[0] * 100 + tq[1] / 10000000ULL;
     if(tgt <= now){ f->rax = 0; return; }
     dl = tgt;
    }
   } else {
    long ms = (long)(tq[0] * 1000 + tq[1] / 1000000);
    dl = now + (u64)(ms / 10 + 1);
   }
   /* Same per-tick EINTR polling as nanosleep (o96). This matters
      doubly here: CPython's time.sleep uses ABSOLUTE clock_nanosleep,
      and treating the deadline as relative made every retry restart
      a ~26s sleep, hanging the probe for the whole 900s budget. */
   while(sched_ticks_count() < dl){
    if(lx_eintr_pending(pr)){
     if(f->r10 && (!lx_range_ok(pr, f->r10, 16) || lx_buf_denied(pr, f->r10, 16, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     if(f->r10 && lx_range_ok(pr, f->r10, 16) && !lx_buf_denied(pr, f->r10, 16, true)){
      u64 remt = dl - sched_ticks_count();
      u64* rq = (u64*)(uptr)f->r10;
      rq[0] = (remt * 10) / 1000; rq[1] = ((remt * 10) % 1000) * 1000000ULL;
     }
     f->rax = (u64)-4; return;
    }
    net_poll(); thread_sleep_ticks(1);
   }
   f->rax = 0; return;
  }
  case 79: {                                  /* getcwd(buf, size) */
   u64 n = 0; while(pr->cwd[n]) n++;
   if(f->rsi < n + 1){ f->rax = (u64)-34; return; }
   if(!lx_range_ok(pr, f->rdi, n + 1) || lx_buf_denied(pr, f->rdi, n + 1, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   char* b = (char*)(uptr)f->rdi; for(u64 i = 0; i <= n; i++) b[i] = pr->cwd[i];
   f->rax = n + 1; return;
  }
  case 80: {                                  /* chdir(path) */
   char* pb = lx_pscratch(pr, 0); { int cpr = lx_copy_path(pr, pb, f->rdi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
   char* g = lx_pscratch(pr, 1); { int nr = normalize_abs_wide(pr->cwd, pb, g); if(nr){ f->rax = (u64)(long)nr; return; } }   /* o83: cwd stores the GUEST path; resolve_into's volume form must not land here or the next resolve double-prefixes under chroot. o228: wide form */
   /* o228b: store the REAL directory (getcwd03): canonicalize the volume
    * form and map back to the guest view; any failure keeps the textual
    * form (this case historically does not validate existence). */
   { char* vol = lx_pscratch(pr, 2);
     if(resolve_into_big(pr, g, vol) == 0 && lx_canon_path(pr, vol, g)){
      if(pr->lx_root[0]){
       u32 rl = 0; while(pr->lx_root[rl]) rl++;
       bool pfx = true; for(u32 k = 0; k < rl; k++) if(g[k] != pr->lx_root[k]) pfx = false;
       if(rl > 1 && g[rl] == '/' && pfx){ char* dst = g; const char* srcp = g + rl; while((*dst++ = *srcp++)) {} }
       else if(pfx && g[rl] == 0){ g[0] = '/'; g[1] = 0; }
      }
     } }
   int i = 0; while(g[i]){ pr->cwd[i] = g[i]; i++; } pr->cwd[i] = 0;
   f->rax = 0; return;
  }
  case 165: {                                /* mount(source, target, fstype, flags, data) - o145: bind-only (see inventory) */
   u64 flags = f->r10;
   if(!(flags & 0x1000ULL)){               /* not MS_BIND */
    if(flags & (0x40000ULL|0x80000ULL|0x100000ULL|0x200000ULL)){ f->rax = 0; return; }   /* make private/slave/shared/unbindable: our mounts are private by construction */
    char ft[16];
    if(f->rdx && lx_copy_str(pr, ft, f->rdx, 15) && str_eq(ft, "proc")){ f->rax = 0; return; }   /* the synthetic /proc already serves every namespace */
    f->rax = (u64)-22; return;             /* a real filesystem we cannot materialize: honest EINVAL (no CAP_SYS_ADMIN check yet, same note as o144) */
   }
   char srcg[128], dstg[128];
   if(!f->rdi || !lx_copy_str(pr, srcg, f->rdi, 127) || !f->rsi || !lx_copy_str(pr, dstg, f->rsi, 127)){ f->rax = (u64)-14; return; }
   char svol[128]; resolve_into(pr, srcg, svol);
   vfs_stat_t sst; if(vfs_stat(svol, &sst) != 0){ f->rax = (u64)-2; return; }
   char dvol[128]; resolve_into(pr, dstg, dvol);
   vfs_stat_t dst2; if(vfs_stat(dvol, &dst2) != 0){ f->rax = (u64)-2; return; }
   if(sst.is_dir != dst2.is_dir){ f->rax = (u64)-20; return; }   /* dir onto file or file onto dir: ENOTDIR */
   lx_mnt_t* mt = lx_mnt_of(pr);
   if(mt->n >= LX_MNT_MAX){ f->rax = (u64)-28; return; }
   char dstn[128]; normalize_abs(pr->cwd, dstg, dstn);
   { int i = 0; while(dstn[i]){ mt->dst[mt->n][i] = dstn[i]; i++; } mt->dst[mt->n][i] = 0; }
   { int i = 0; while(svol[i]){ mt->src[mt->n][i] = svol[i]; i++; } mt->src[mt->n][i] = 0; }
   mt->n++;
   f->rax = 0; return;
  }
  case 166: {                                /* umount2(target, flags) - o145 */
   char tg[128];
   if(!f->rdi || !lx_copy_str(pr, tg, f->rdi, 127)){ f->rax = (u64)-14; return; }
   char tn[128]; normalize_abs(pr->cwd, tg, tn);
   lx_mnt_t* mt = lx_mnt_of(pr);
   for(int i = mt->n - 1; i >= 0; i--) if(str_eq(mt->dst[i], tn)){
    for(int j = i; j < mt->n - 1; j++) for(int k = 0; k < 128; k++){ mt->dst[j][k] = mt->dst[j + 1][k]; mt->src[j][k] = mt->src[j + 1][k]; }
    mt->n--; f->rax = 0; return;
   }
   f->rax = (u64)-22; return;              /* not a mountpoint in this ns */
  }
  case 155: {                                /* pivot_root(new_root, put_old) - o145 */
   char nr[128], po[128];
   if(!f->rdi || !lx_copy_str(pr, nr, f->rdi, 127) || !f->rsi || !lx_copy_str(pr, po, f->rsi, 127)){ f->rax = (u64)-14; return; }
   char nvol[128]; resolve_into(pr, nr, nvol);
   vfs_stat_t nst; if(vfs_stat(nvol, &nst) != 0 || !nst.is_dir){ f->rax = (u64)-22; return; }
   char ng[128], pg[128]; normalize_abs(pr->cwd, nr, ng); normalize_abs(pr->cwd, po, pg);
   int nl = 0; while(ng[nl]) nl++;
   bool under = nl > 1 && pg[nl] == '/';
   if(under) for(int i = 0; i < nl; i++) if(pg[i] != ng[i]){ under = false; break; }
   if(!under){ f->rax = (u64)-22; return; }   /* put_old must live under new_root (Linux) */
   char pov[140]; { int n = 0; while(nvol[n]){ pov[n] = nvol[n]; n++; } const char* rem = pg + nl; while(*rem && n < 138) pov[n++] = *rem++; pov[n] = 0; }
   vfs_stat_t pst; if(vfs_stat(pov, &pst) != 0 || !pst.is_dir){ f->rax = (u64)-22; return; }
   { int i = 0; while(nvol[i] && i < 127){ pr->lx_root[i] = nvol[i]; i++; } pr->lx_root[i] = 0; }
   lx_mnt_of(pr)->n = 0;                    /* old-root guest coordinates are meaningless under the new root; container flows remount after pivot */
   pr->cwd[0] = '/'; pr->cwd[1] = 0;
   f->rax = 0; return;
  }
  case 161: {                                 /* chroot(path) — o83: dpkg runs maintainer scripts chrooted into --root */
   char* pb = lx_pscratch(pr, 0); { int cpr = lx_copy_path(pr, pb, f->rdi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
   char* apath = lx_pscratch(pr, 1); { int rr = resolve_into_big(pr, pb, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   vfs_stat_t st; if(vfs_stat(apath, &st) != 0){ f->rax = (u64)-2; return; }
   if(!st.is_dir){ f->rax = (u64)-20; return; }
   int i = 0; while(apath[i] && i < (int)sizeof(pr->lx_root) - 1){ pr->lx_root[i] = apath[i]; i++; } pr->lx_root[i] = 0;   /* o228: bound follows the widened lx_root */
   if(i > 1 && pr->lx_root[i - 1] == '/') pr->lx_root[i - 1] = 0;   /* keep root slash-free for prefix joins */
   f->rax = 0; return;
  }
  case 81: {                                  /* fchdir(fd) — o81: coreutils mkdir -p and find traverse by fd */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_VFS){ f->rax = (u64)-9; return; }
   const char* fp = vfs_fd_path(pr->ep[fd].vfd);
   if(!fp){ f->rax = (u64)-9; return; }
   { char* vc = lx_pscratch(pr, 1); if(lx_canon_path(pr, fp, vc)) fp = vc; }   /* o228b: same canonicalization as chdir */
   /* o83: fd paths are volume paths; cwd stores the guest view, so strip the chroot prefix when the fd points inside the root */
   if(pr->lx_root[1]){ int rl = 0; while(pr->lx_root[rl]) rl++; bool inside = true; for(int k = 0; k < rl; k++) if(fp[k] != pr->lx_root[k]) inside = false; if(inside && (fp[rl] == '/' || fp[rl] == 0)) fp += rl; if(!fp[0]) fp = "/"; }
   int i = 0; while(fp[i] && i < (int)sizeof(pr->cwd) - 1){ pr->cwd[i] = fp[i]; i++; } pr->cwd[i] = 0;   /* o228 */
   f->rax = 0; return;
  }
  case 52: {                                  /* getpeername(fd, addr, alen) — o93: + AF_UNIX paths */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || (pr->ep[fd].kind != EP_SOCK_TCP && pr->ep[fd].kind != EP_SOCK_UDP && pr->ep[fd].kind != EP_UNIX && pr->ep[fd].kind != EP_UX && pr->ep[fd].kind != EP_NL)){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].kind == EP_NL){
    if(!lx_range_ok(pr, f->rsi, 12) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rsi, 12, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u8* sa = (u8*)(uptr)f->rsi;
    sa[0] = 16; sa[1] = 0; sa[2] = 0; sa[3] = 0;
    nl_p32(sa, 4, 0); nl_p32(sa, 8, 0);
    *(u32*)(uptr)f->rdx = 12; f->rax = 0; return;
   }
   if(pr->ep[fd].kind == EP_UX){
    if(!lx_range_ok(pr, f->rsi, 110) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    ux_t* u = &uxs[pr->ep[fd].vfd]; u8* sa = (u8*)(uptr)f->rsi;
    sa[0] = 1; sa[1] = 0;
    if(u->type == 2 && u->peer_ux >= 0 && uxs[u->peer_ux].used && uxs[u->peer_ux].path_valid){ int n = 0; while(u->peer_path[n]){ sa[2 + n] = (u8)u->peer_path[n]; n++; } *(u32*)(uptr)f->rdx = 2 + n; }
    else *(u32*)(uptr)f->rdx = 2;
    f->rax = 0; return;
   }
   if(pr->ep[fd].kind == EP_UNIX){
    if(!lx_range_ok(pr, f->rsi, 110) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rsi, 110, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u8* sa2 = (u8*)(uptr)f->rsi; sa2[0] = 1; sa2[1] = 0;
    if(pr->ep[fd].vfd >= 0 && pr->ep[fd].vfd < UPAIR_MAX && upairs[pr->ep[fd].vfd].named){ const char* pp = upairs[pr->ep[fd].vfd].peer[pr->ep[fd].pipe & 1]; int n = 0; while(pp[n]){ sa2[2 + n] = (u8)pp[n]; n++; } *(u32*)(uptr)f->rdx = 2 + n; }
    else { for(int i = 2; i < 16; i++) sa2[i] = 0; *(u32*)(uptr)f->rdx = 2; }
    f->rax = 0; return;
   }
   if(!lx_range_ok(pr, f->rsi, 16) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rsi, 16, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u32 ip = 0; u16 port = 0;
   if(pr->ep[fd].kind == EP_SOCK_TCP) net_tcp_conn_peer(pr->ep[fd].vfd, &ip, &port);
   else net_udp_sock_peer(pr->ep[fd].vfd, &ip, &port);
   u8* sa = (u8*)(uptr)f->rsi;
   sa[0] = 2; sa[1] = 0; sa[2] = (u8)(port >> 8); sa[3] = (u8)(port & 0xFF);
   sa[4] = (u8)(ip >> 24); sa[5] = (u8)(ip >> 16); sa[6] = (u8)(ip >> 8); sa[7] = (u8)ip;
   for(int i = 8; i < 16; i++) sa[i] = 0;
   *(u32*)(uptr)f->rdx = 16; f->rax = 0; return;
  }
  case 287: {                                /* timerfd_gettime(fd, curr) — O51 */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || pr->ep[fd].kind != EP_TIMERFD){ f->rax = (u64)-9; return; }
   if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   lxtfd_t* tf = &lx_tfds[pr->ep[fd].vfd];
   u8* o = (u8*)(uptr)f->rsi; for(int i = 0; i < 32; i++) o[i] = 0;
   *(u64*)(o + 0) = tf->interval / 100; *(u64*)(o + 8) = (tf->interval % 100) * 10000000ULL;
   u64 rem = (tf->expiry && tf->expiry > sched_ticks_count()) ? (tf->expiry - sched_ticks_count()) : 0;
   *(u64*)(o + 16) = rem / 100; *(u64*)(o + 24) = (rem % 100) * 10000000ULL;
   f->rax = 0; return;
  }
  case 34: {                                 /* pause() — o96: sleep until a wakeable signal; SA_RESTART does NOT restart pause */
   for(;;){
    lx_timer_fire(pr);
    lxthr_t* lt = lx_cur_thr();
    u64 p = lx_cur_pend(pr, lt) & ~(lt ? lt->sigmask : 0);
    bool wake = false;
    for(int s = 1; s <= 64 && !wake; s++) if(p & (1ULL << (s - 1))){
     u64 h = (s == 9) ? 0 : pr->lx_sighand[s];
     if(h > 1 || (h == 0 && lx_sig_default_term(s))) wake = true;
    }
    if(wake){ f->rax = (u64)-4; return; }
    thread_sleep_ticks(1);
   }
  }
  case 36: {                                 /* getitimer(which, curr) — o96; itimerval = {interval, value} */
   int which = (int)f->rdi;
   if(which < 0 || which > 2){ f->rax = (u64)-22; return; }
   if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   lx_itimer_t* t = &pr->lx_it[which];
   u64 now = sched_ticks_count();
   u64 rem = (t->active && t->expiry > now) ? (t->expiry - now) : 0;
   u64* o = (u64*)(uptr)f->rsi;
   o[0] = t->interval / 100; o[1] = (t->interval % 100) * 10000ULL;
   o[2] = rem / 100; o[3] = (rem % 100) * 10000ULL;
   f->rax = 0; return;
  }
  case 37: {                                 /* alarm(seconds) — o96: shares the ITIMER_REAL slot; returns ceil(remaining seconds) */
   lx_itimer_t* t = &pr->lx_it[0];
   u64 now = sched_ticks_count();
   u64 rem = (t->active && t->expiry > now) ? (t->expiry - now) : 0;
   u64 ret = (rem + 99) / 100;
   u64 sec = (u64)f->rdi;
   if(sec){ t->active = true; t->interval = 0; t->expiry = now + sec * 100; }
   else { t->active = false; t->expiry = 0; }
   f->rax = ret; return;
  }
  case 38: {                                 /* setitimer(which, new, old) — o96; NULL new = query only */
   int which = (int)f->rdi;
   if(which < 0 || which > 2){ f->rax = (u64)-22; return; }
   lx_itimer_t* t = &pr->lx_it[which];
   u64 now = sched_ticks_count();
   u64 orem = (t->active && t->expiry > now) ? (t->expiry - now) : 0;
   u64 oint = t->interval;
   if(f->rsi){
    if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* nv = (u64*)(uptr)f->rsi;
    u64 nint = lx_tv_ticks(nv[0], nv[1]);
    u64 nval = lx_tv_ticks(nv[2], nv[3]);
    if((nv[2] || nv[3]) && !nval) nval = 1;
    t->interval = nint;
    if(nval){ t->active = true; t->expiry = now + nval; }
    else { t->active = false; t->expiry = 0; }
   }
   if(f->rdx){
    if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* o = (u64*)(uptr)f->rdx;
    o[0] = oint / 100; o[1] = (oint % 100) * 10000ULL;
    o[2] = orem / 100; o[3] = (orem % 100) * 10000ULL;
   }
   f->rax = 0; return;
  }
  case 128: {                                /* rt_sigtimedwait(set, info, timeout, size) — o104: was unimplemented (ENOSYS); fcntl31's parent waits here for the FASYNC signal, and its absence made the whole protocol race */
   if(f->r10 != 8){ f->rax = (u64)-22; return; }
   if(!lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64 want = *(u64*)(uptr)f->rdi;
   long deadline = -1;
   if(f->rdx){ if(!lx_range_ok(pr, f->rdx, 16) || lx_buf_denied(pr, f->rdx, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ u64* ts = (u64*)(uptr)f->rdx; deadline = (long)(sched_ticks_count() + lx_ts_ticks(ts[0], ts[1])); }
   lxthr_t* lt = lx_cur_thr();
   for(;;){
    lx_timer_fire(pr);
    u64 p = lx_cur_pend(pr, lt) & want;
    if(p){
     int sg = 1; while(!(p & 1)){ p >>= 1; sg++; }
     lx_pend_clear(pr, lt, 1ULL << (sg - 1));
     if(f->rsi){
      if(!lx_range_ok(pr, f->rsi, 128) || lx_buf_denied(pr, f->rsi, 128, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
      u8* si = (u8*)(uptr)f->rsi; for(int i = 0; i < 128; i++) si[i] = 0;
      *(int*)(si + 0) = sg; *(int*)(si + 16) = pr->lx_sig_from[sg - 1]; *(int*)(si + 20) = 0;
     }
     f->rax = (u64)sg; return;
    }
    if(deadline >= 0 && (long)sched_ticks_count() >= deadline){ f->rax = (u64)-11; return; }   /* EAGAIN on timeout */
    thread_sleep_ticks(1);
   }
  }
  case 127: {                                /* rt_sigpending(set, size) — o96: signals raised while blocked */
   if(f->rsi != 8){ f->rax = (u64)-22; return; }
   if(!lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   lxthr_t* lt = lx_cur_thr();
   *(u64*)(uptr)f->rdi = lx_cur_pend(pr, lt) & (lt ? lt->sigmask : 0);
   f->rax = 0; return;
  }
  case 222: {                                /* timer_create(clockid, evp, timerid) — o96: SIGEV_SIGNAL + SIGEV_NONE only */
   int clockid = (int)f->rdi;
   if(clockid != 0 && clockid != 1){ f->rax = (u64)-22; return; }
   int sig = 14;
   if(f->rsi){
    if(!lx_range_ok(pr, f->rsi, 64) || lx_buf_denied(pr, f->rsi, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u32 notify = *(u32*)(uptr)f->rsi;
    u32 signo = *(u32*)(uptr)(f->rsi + 4);
    if(notify == 1) sig = 0;
    else if(notify == 0){ sig = signo ? (int)signo : 14; if(sig < 1 || sig > 64){ f->rax = (u64)-22; return; } }
    else { f->rax = (u64)-22; return; }
   }
   if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }
   int slot = -1;
   for(int i = 0; i < 8; i++) if(!pr->lx_pt[i].used){ slot = i; break; }
   if(slot < 0){ f->rax = (u64)-11; return; }
   lx_ptimer_t* t = &pr->lx_pt[slot];
   t->used = true; t->clockid = clockid; t->sig = sig; t->expiry = 0; t->interval = 0;
   if(lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   *(u32*)(uptr)f->rdx = (u32)(slot + 1);
   f->rax = 0; return;
  }
  case 223: {                                /* timer_settime(id, flags, new, old) — o96; itimerspec = {interval, value}; ABSTIME = ticks since boot (like timerfd) */
   int id = (int)f->rdi;
   if(id < 1 || id > 8 || !pr->lx_pt[id - 1].used){ f->rax = (u64)-22; return; }
   lx_ptimer_t* t = &pr->lx_pt[id - 1];
   if(!lx_range_ok(pr, f->rdx, 32) || lx_buf_denied(pr, f->rdx, 32, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64* nv = (u64*)(uptr)f->rdx;
   u64 now = sched_ticks_count();
   u64 orem = (t->expiry > now) ? (t->expiry - now) : 0;
   u64 oint = t->interval;
   u64 nint = lx_ts_ticks(nv[0], nv[1]);
   u64 nval = lx_ts_ticks(nv[2], nv[3]);
   if((nv[2] || nv[3]) && !nval) nval = 1;
   t->interval = nint;
   if(nval) t->expiry = (f->rsi & 1) ? nval : now + nval;
   else t->expiry = 0;
   if(f->r10){
    if(!lx_range_ok(pr, f->r10, 32) || lx_buf_denied(pr, f->r10, 32, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* o = (u64*)(uptr)f->r10;
    o[0] = oint / 100; o[1] = (oint % 100) * 10000000ULL;
    o[2] = orem / 100; o[3] = (orem % 100) * 10000000ULL;
   }
   f->rax = 0; return;
  }
  case 224: {                                /* timer_gettime(id, curr) — o96 */
   int id = (int)f->rdi;
   if(id < 1 || id > 8 || !pr->lx_pt[id - 1].used){ f->rax = (u64)-22; return; }
   if(!lx_range_ok(pr, f->rsi, 32) || lx_buf_denied(pr, f->rsi, 32, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   lx_ptimer_t* t = &pr->lx_pt[id - 1];
   u64 now = sched_ticks_count();
   u64 rem = (t->expiry > now) ? (t->expiry - now) : 0;
   u64* o = (u64*)(uptr)f->rsi;
   o[0] = t->interval / 100; o[1] = (t->interval % 100) * 10000000ULL;
   o[2] = rem / 100; o[3] = (rem % 100) * 10000000ULL;
   f->rax = 0; return;
  }
  case 225: {                                /* timer_getoverrun(id) — o96: 0 (matches the blocked-signal observation on the host) */
   int id = (int)f->rdi;
   if(id < 1 || id > 8 || !pr->lx_pt[id - 1].used){ f->rax = (u64)-22; return; }
   f->rax = 0; return;
  }
  case 226: {                                /* timer_delete(id) — o96 */
   int id = (int)f->rdi;
   if(id < 1 || id > 8 || !pr->lx_pt[id - 1].used){ f->rax = (u64)-22; return; }
   pr->lx_pt[id - 1].used = false;
   f->rax = 0; return;
  }
  case 201: {                                /* time(tloc) — o81: bash calls it constantly, was ENOSYS */
   u64 now = rtc_epoch_now();
   if(f->rdi){ if(!lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, true)){ f->rax = (u64)-14; return; } *(u64*)(uptr)f->rdi = now; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   f->rax = now; return;
  }
  case 203: {                                /* sched_setaffinity — O51: single CPU, accept */
   f->rax = 0; return;
  }
  case 123: case 204: {                       /* sched_getaffinity(pid, size, mask) — 123 kept for own test, real number 204 added O51 */
   u64 n = f->rsi > 16 ? 16 : f->rsi;
   if(!lx_range_ok(pr, f->rdx, n) || lx_buf_denied(pr, f->rdx, n, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u8* m = (u8*)(uptr)f->rdx;
   for(u64 i = 0; i < n; i++) m[i] = 0; if(n) m[0] = 1;         /* one online CPU */
   f->rax = 8; return;
  }
  case 99: {                                  /* sysinfo(info) — nominal memory figures */
   if(!lx_range_ok(pr, f->rdi, 112) || lx_buf_denied(pr, f->rdi, 112, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64* in = (u64*)(uptr)f->rdi; for(int i = 0; i < 14; i++) in[i] = 0;
   in[0] = sched_ticks_count() / 100;
   in[4] = 256ULL * 1024 * 1024;
   in[5] = 128ULL * 1024 * 1024;
   ((u32*)in)[20] = 1;                                         /* mem_unit lives at byte 40 in the tail padding view; keep simple below */
   in[10] = (in[10] & ~0xFFFFFFFFULL) | 4096;
   f->rax = 0; return;
  }
  case 44: {                                 /* sendto(fd, buf, len, flags=r10, addr=r8, addrlen=r9) — O44; o94: + AF_NETLINK */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023){ f->rax = (u64)-9; return; }
   if(f->rsi && lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(pr->ep[fd].kind == EP_NL){
    if(f->rdx > NL_BUF){ f->rax = (u64)-22; return; }
    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
    const u8* q = (const u8*)(uptr)f->rsi;
    u64 lf = spin_lock(&nl_lock);
    for(u64 k = 0; k < f->rdx; k++) nl_req[k] = q[k];
    nl_handle(&nls[pr->ep[fd].vfd], nl_req, (int)f->rdx);
    spin_unlock(&nl_lock, lf);
    f->rax = f->rdx; return;
   }
   if(pr->ep[fd].kind == EP_UX){
    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
    ux_t* u = &uxs[pr->ep[fd].vfd];
    ux_t* dst = 0;
    if(f->r8){
     char gpath[108]; char apath[128];
    if(f->r8 && (!lx_range_ok(pr, f->r8, f->r9) || lx_buf_denied(pr, f->r8, f->r9, false))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     if(!ux_parse_addr(pr, f->r8, f->r9, gpath)){ f->rax = (u64)-22; return; }
     resolve_into(pr, gpath, apath);
     dst = ux_by_path(apath);
     if(!dst){ if(u->type == 2 && str_eq(gpath, "/dev/log")){ syslog_sink_write((const u8*)(uptr)f->rsi, f->rdx); f->rax = f->rdx; return; } f->rax = (u64)-2; return; }
     if(dst->dead || !dst->bound){ f->rax = (u64)-111; return; }
     if(u->type == 1 || u->type == 5){
      if(dst->type != 1 && dst->type != 5){ f->rax = (u64)-111; return; }
      long cr = ux_stream_connect(pr, fd, dst);
      if(cr != 0){ f->rax = (u64)cr; return; }
      f->rax = (u64)lx_upair_write_all(pr, &pr->ep[fd], (const u8*)(uptr)f->rsi, f->rdx, (f->r10 & 0x40) != 0); return;
     }
     if(u->type != 2 || dst->type != 2){ f->rax = (u64)-111; return; }
    } else {
     if(u->type == 2 && u->sink){ syslog_sink_write((const u8*)(uptr)f->rsi, f->rdx); f->rax = f->rdx; return; }
     if(u->type != 2 || u->peer_ux < 0){ f->rax = (u64)-89; return; }
     dst = &uxs[u->peer_ux];
     if(!dst->used || dst->dead || !dst->bound || !dst->path_valid){ f->rax = (u64)-111; return; }
    }
    const char* snd = (u->bound && u->path_valid) ? u->path : 0;
    u8 sl = snd ? (u8)ux_slen(snd) : 0;
    for(;;){ long r = ux_dg_enqueue(dst, snd, sl, (const u8*)(uptr)f->rsi, f->rdx); if(r != -11){ f->rax = (u64)r; return; } if(pr->ep[fd].nb || (f->r10 & 0x40)){ f->rax = (u64)-11; return; } if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   if(pr->ep[fd].kind == EP_UNIX){ if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; } if(lx_buf_denied(pr, f->rsi, f->rdx, false)){ f->rax = (u64)-14; return; } f->rax = (u64)lx_upair_write_all(pr, &pr->ep[fd], (const u8*)(uptr)f->rsi, f->rdx, (f->r10 & 0x40) != 0); return; }   /* o91: Rust std's child writes its exec errno through sendto */
   if(pr->ep[fd].kind != EP_SOCK_TCP && pr->ep[fd].kind != EP_SOCK_UDP){ f->rax = (u64)-9; return; }
   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
   if(pr->ep[fd].kind == EP_SOCK_TCP){
    bool ok = net_tcp_conn_send(pr->ep[fd].vfd, (const u8*)(uptr)f->rsi, (u32)f->rdx);
    f->rax = ok ? f->rdx : (u64)-104; return;
   }
   u32 ip; u16 port;
   if(f->r8){
    if(!lx_range_ok(pr, f->r8, 16)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->r8, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    const u8* sa = (const u8*)(uptr)f->r8;
    if((sa[0] | (sa[1] << 8)) != 2){ f->rax = (u64)-97; return; }
    port = (u16)((sa[2] << 8) | sa[3]);
    ip = ((u32)sa[4] << 24) | ((u32)sa[5] << 16) | ((u32)sa[6] << 8) | (u32)sa[7];
   } else if(!net_udp_sock_peer(pr->ep[fd].vfd, &ip, &port)){ f->rax = (u64)-107; return; }
   bool ok = net_udp_sock_send(pr->ep[fd].vfd, ip, port, (const u8*)(uptr)f->rsi, (u32)f->rdx);
   f->rax = ok ? f->rdx : (u64)-101; return;
  }
  case 45: {                                 /* recvfrom(fd, buf, len, flags=r10, addr=r8, addrlen=r9) — O44; o94: + AF_NETLINK */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].kind == EP_NL){
    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    ep_t* e = &pr->ep[fd]; nl_t* nl = &nls[e->vfd];
    long r;
    if(e->nb || (f->r10 & 0x40)) r = nl_read(nl, (u8*)(uptr)f->rsi, f->rdx, (int)f->r10);
    else { for(;;){ r = nl_read(nl, (u8*)(uptr)f->rsi, f->rdx, (int)f->r10); if(r != -11) break; if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); } }
    if(r < 0){ f->rax = (u64)r; return; }
    if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 12) && lx_range_ok(pr, f->r9, 4)){
     if(lx_buf_denied(pr, f->r8, 12, true) || lx_buf_denied(pr, f->r9, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     u8* sa = (u8*)(uptr)f->r8;
     sa[0] = 16; sa[1] = 0; sa[2] = 0; sa[3] = 0; nl_p32(sa, 4, 0); nl_p32(sa, 8, 0);
     *(u32*)(uptr)f->r9 = 12;
    }
    f->rax = (u64)r; return;
   }
   if(pr->ep[fd].kind == EP_UNIX){   /* o91: Rust std's spawn parent reads its CLOEXEC error channel via recvfrom; was -9 EBADF -> panic */
    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    ep_t* ue = &pr->ep[fd];
   if(f->r8 && f->r9 && (!lx_range_ok(pr, f->r8, 110) || !lx_range_ok(pr, f->r9, 4) || lx_buf_denied(pr, f->r8, 110, true) || lx_buf_denied(pr, f->r9, 4, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    if(ue->nb || (f->r10 & 0x40)){ f->rax = (u64)upair_read(&upairs[ue->vfd], ue->pipe & 1, (u8*)(uptr)f->rsi, f->rdx); return; }
    for(;;){ long r = upair_read(&upairs[ue->vfd], ue->pipe & 1, (u8*)(uptr)f->rsi, f->rdx); if(r != -11){ f->rax = (u64)r; return; } if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   if(pr->ep[fd].kind == EP_UX){
    ep_t* ue = &pr->ep[fd];
    ux_t* u = &uxs[ue->vfd];
    if(u->type != 2 || u->dead){ f->rax = (u64)-107; return; }
    if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    char sender[108]; u8 slen = 0; bool tr = false;
    long r;
    if(ue->nb || (f->r10 & 0x40)){ r = ux_dg_dequeue(u, (u8*)(uptr)f->rsi, f->rdx, sender, &slen, &tr); }
    else { for(;;){ r = ux_dg_dequeue(u, (u8*)(uptr)f->rsi, f->rdx, sender, &slen, &tr); if(r != -11) break; if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); } }
    if(r < 0){ f->rax = (u64)r; return; }
    if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 110) && lx_range_ok(pr, f->r9, 4)){
     if(lx_buf_denied(pr, f->r8, 110, true) || lx_buf_denied(pr, f->r9, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     u8* sa = (u8*)(uptr)f->r8;
     if(slen){ sa[0] = 1; sa[1] = 0; int n = 0; while(sender[n]){ sa[2 + n] = (u8)sender[n]; n++; } *(u32*)(uptr)f->r9 = slen; }
     else *(u32*)(uptr)f->r9 = 0;
    }
    f->rax = (u64)r; return;
   }
   if(pr->ep[fd].kind != EP_SOCK_TCP && pr->ep[fd].kind != EP_SOCK_UDP){ f->rax = (u64)-9; return; }
   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
   if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(pr->ep[fd].kind == EP_SOCK_TCP){
    f->rax = (u64)lx_tcp_recv_wait(pr, &pr->ep[fd], (u8*)(uptr)f->rsi, (u32)f->rdx, (f->r10 & 0x40) != 0); return;   /* o225: MSG_DONTWAIT honored */
   }
   u32 sip = 0; u16 sport = 0;
   long n = lx_udp_recv_wait(pr, &pr->ep[fd], (u8*)(uptr)f->rsi, (u32)f->rdx, &sip, &sport, (f->r10 & 0x40) != 0);   /* o225 */
   if(n < 0){ f->rax = (u64)n; return; }
   if(f->r8 && f->r9 && lx_range_ok(pr, f->r8, 16) && lx_range_ok(pr, f->r9, 4)){
    if(lx_buf_denied(pr, f->r8, 16, true) || lx_buf_denied(pr, f->r9, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u8* sa = (u8*)(uptr)f->r8;
    sa[0] = 2; sa[1] = 0; sa[2] = (u8)(sport >> 8); sa[3] = (u8)(sport & 0xFF);
    sa[4] = (u8)(sip >> 24); sa[5] = (u8)(sip >> 16); sa[6] = (u8)(sip >> 8); sa[7] = (u8)sip;
    for(int i = 8; i < 16; i++) sa[i] = 0;
    *(u32*)(uptr)f->r9 = 16;
   }
   f->rax = (u64)n; return;
  }
  case 46: {                                 /* sendmsg(fd, msghdr, flags) — o93 */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(!lx_range_ok(pr, f->rsi, 56) || lx_buf_denied(pr, f->rsi, 56, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   const u64* mh = (const u64*)(uptr)f->rsi;
   u64 nameva = mh[0]; u32 namelen = (u32)mh[1];
   if(nameva && (!lx_range_ok(pr, nameva, namelen) || lx_buf_denied(pr, nameva, namelen, false))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64 iovva = mh[2]; u64 niov = mh[3];
   u64 ctlva = mh[4]; u64 ctllen = mh[5];
   if(niov > 16){ f->rax = (u64)-22; return; }
   u64 iovp[16]; u64 iovl[16]; u64 total = 0;
   for(u64 i = 0; i < niov; i++){
    if(!lx_range_ok(pr, iovva + i * 16, 16) || lx_buf_denied(pr, iovva + i * 16, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    const u64* iv = (const u64*)(uptr)(iovva + i * 16);
    iovp[i] = iv[0]; iovl[i] = iv[1]; total += iv[1];
   }
   for(u64 i = 0; i < niov; i++) if(lx_buf_denied(pr, iovp[i], iovl[i], false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   ep_t* e = &pr->ep[fd];
   /* o98: SCM_RIGHTS, socketpair ends only (v1). Validate the whole
      cmsghdr before writing any byte; other kinds keep the old -22. */
   int pass_pair[8]; int pass_end[8]; int pass_nb[8]; int pass_kind[8]; int npass = 0;
   if(ctlva && ctllen){
    if(e->kind != EP_UNIX){ f->rax = (u64)-22; return; }
    if(!lx_range_ok(pr, ctlva, 16) || lx_buf_denied(pr, ctlva, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64 clen = *(u64*)(uptr)ctlva; u32 lvl = *(u32*)(uptr)(ctlva + 8); u32 typ = *(u32*)(uptr)(ctlva + 12);
    if(lvl != 1 || typ != 1 || clen < 20 || clen > ctllen){ f->rax = (u64)-22; return; }
    npass = (int)((clen - 16) / 4); if(npass > 8){ f->rax = (u64)-22; return; }
    if(!lx_range_ok(pr, ctlva + 16, (u64)npass * 4) || lx_buf_denied(pr, ctlva + 16, (u64)npass * 4, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    for(int k = 0; k < npass; k++){
     int sfd = *(int*)(uptr)(ctlva + 16 + (u64)k * 4);
     if(sfd < 0 || sfd > 1023){ f->rax = (u64)-22; return; }
     if(pr->ep[sfd].kind == EP_UNIX){ pass_kind[k] = 0; pass_pair[k] = pr->ep[sfd].vfd; pass_end[k] = pr->ep[sfd].pipe & 1; pass_nb[k] = pr->ep[sfd].nb; }
     else if(pr->ep[sfd].kind == EP_MEMFD){ pass_kind[k] = 1; pass_pair[k] = pr->ep[sfd].vfd; pass_end[k] = 0; pass_nb[k] = pr->ep[sfd].nb; }
     else { f->rax = (u64)-22; return; }
    }
   }
   if(e->kind == EP_UNIX){
    u64 done = 0;
    for(u64 i = 0; i < niov; i++){
     u64 off = 0;
     while(off < iovl[i]){
      if(!lx_range_ok(pr, iovp[i] + off, iovl[i] - off)){ f->rax = (u64)-14; return; }
      long r = upair_write(&upairs[e->vfd], e->pipe & 1, (const u8*)(uptr)(iovp[i] + off), iovl[i] - off);
      if(r > 0){ off += (u64)r; done += (u64)r; continue; }
      if(r == -11 && !e->nb && !(f->rdx & 0x40)){ if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); continue; }
      if(done){ f->rax = done; return; }
      f->rax = (u64)r; return;
     }
    }
    if(npass && done == total){   /* queue the passed fds with the message; a full queue drops (refs untouched) */
     upair_t* up = &upairs[e->vfd]; int recv = 1 - (e->pipe & 1);
     for(int k = 0; k < npass; k++){
      if(up->fdqn[recv] < 8){
       int nq = up->fdqn[recv]++;
       up->fdq_pair[recv][nq] = pass_pair[k]; up->fdq_end[recv][nq] = pass_end[k]; up->fdq_nb[recv][nq] = pass_nb[k]; up->fdq_kind[recv][nq] = pass_kind[k];
       if(pass_kind[k] == 0) upairs[pass_pair[k]].refs[pass_end[k]]++;
       else lx_mfds[pass_pair[k]].refs++;
      }
     }
    }
    f->rax = done; return;
   }
   if(e->kind == EP_UX){
    if(ctlva && ctllen){ f->rax = (u64)-22; return; }   /* o98: control only on EP_UNIX */
    ux_t* u = &uxs[e->vfd];
    if(u->type != 2){ f->rax = (u64)-107; return; }
    ux_t* dst = 0;
    if(nameva){
     char gpath[108]; char apath[128];
     if(!ux_parse_addr(pr, nameva, namelen, gpath)){ f->rax = (u64)-22; return; }
     resolve_into(pr, gpath, apath);
     dst = ux_by_path(apath);
     if(!dst && !str_eq(gpath, "/dev/log")){ f->rax = (u64)-2; return; }
     if(dst && (dst->dead || !dst->bound)){ f->rax = (u64)-111; return; }
     if(dst && dst->type != 2){ f->rax = (u64)-111; return; }
    } else {
     if(u->sink){ dst = 0; }
     else {
      if(u->peer_ux < 0){ f->rax = (u64)-89; return; }
      dst = &uxs[u->peer_ux];
      if(!dst->used || dst->dead || !dst->bound || !dst->path_valid){ f->rax = (u64)-111; return; }
     }
    }
    if(total > UX_DG_CAP){ f->rax = (u64)-90; return; }
    u64 off = 0;
    for(u64 i = 0; i < niov; i++){
     if(!lx_range_ok(pr, iovp[i], iovl[i])){ f->rax = (u64)-14; return; }
     for(u64 k = 0; k < iovl[i]; k++) ux_scratch[off + k] = ((const u8*)(uptr)iovp[i])[k];
     off += iovl[i];
    }
    const char* snd = (u->bound && u->path_valid) ? u->path : 0;
    u8 sl = snd ? (u8)ux_slen(snd) : 0;
    if(!dst){ syslog_sink_write(ux_scratch, total); f->rax = total; return; }
    for(;;){ long r = ux_dg_enqueue(dst, snd, sl, ux_scratch, total); if(r != -11){ f->rax = (u64)r; return; } if(e->nb || (f->rdx & 0x40)){ f->rax = (u64)-11; return; } if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
   }
   if(e->kind == EP_NL){
    if(ctlva && ctllen){ f->rax = (u64)-22; return; }   /* o98: control only on EP_UNIX */
    if(total > NL_BUF){ f->rax = (u64)-22; return; }
    for(u64 i = 0; i < niov; i++) if(!lx_range_ok(pr, iovp[i], iovl[i])){ f->rax = (u64)-14; return; }
    u64 off = 0;
    u64 lf = spin_lock(&nl_lock);
    for(u64 i = 0; i < niov; i++){
     const u8* q = (const u8*)(uptr)iovp[i];
     for(u64 k = 0; k < iovl[i]; k++) nl_req[off + k] = q[k];
     off += iovl[i];
    }
    nl_handle(&nls[e->vfd], nl_req, (int)off);
    spin_unlock(&nl_lock, lf);
    f->rax = off; return;
   }
   f->rax = (u64)-9; return;
  }
  case 47: {                                 /* recvmsg(fd, msghdr, flags) — o93 */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(!lx_range_ok(pr, f->rsi, 56) || lx_buf_denied(pr, f->rsi, 56, false) || lx_buf_denied(pr, f->rsi, 56, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64* mh = (u64*)(uptr)f->rsi;
   u64 nameva = mh[0]; u32 namelen = (u32)mh[1];
   if(nameva && namelen && (!lx_range_ok(pr, nameva, namelen) || lx_buf_denied(pr, nameva, namelen, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64 iovva = mh[2]; u64 niov = mh[3];
   u64 ctlva = mh[4]; u64 ctllen = mh[5];
   if(niov > 16){ f->rax = (u64)-22; return; }
   u64 iovp[16]; u64 iovl[16]; u64 total = 0;
   for(u64 i = 0; i < niov; i++){
    if(!lx_range_ok(pr, iovva + i * 16, 16) || lx_buf_denied(pr, iovva + i * 16, 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    const u64* iv = (const u64*)(uptr)(iovva + i * 16);
    iovp[i] = iv[0]; iovl[i] = iv[1]; total += iv[1];
   }
   for(u64 i = 0; i < niov; i++) if(lx_buf_denied(pr, iovp[i], iovl[i], true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   ep_t* e = &pr->ep[fd];
   long n = -9; u32 outflags = 0;
   char sender[108]; u8 slen = 0; bool tr = false; bool have_sender = false;
   if(e->kind == EP_UNIX){
    u64 done = 0; bool first = true;
    for(u64 i = 0; i < niov && (done > 0 || first); i++){
     u64 off = 0;
     while(off < iovl[i]){
      if(!lx_range_ok(pr, iovp[i] + off, iovl[i] - off)){ f->rax = (u64)-14; return; }
      long r;
      if(first && !e->nb && !(f->rdx & 0x40)){ for(;;){ r = upair_read(&upairs[e->vfd], e->pipe & 1, (u8*)(uptr)(iovp[i] + off), iovl[i] - off); if(r != -11) break; if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); } }
      else r = upair_read(&upairs[e->vfd], e->pipe & 1, (u8*)(uptr)(iovp[i] + off), iovl[i] - off);
      if(r <= 0){ off = iovl[i]; if(done == 0) n = r; break; }
      off += (u64)r; done += (u64)r; first = false;
     }
     if(done == 0 && n != -9) break;
    }
    if(n == -9) n = (long)done;
    if(upairs[e->vfd].named){ const char* pp = upairs[e->vfd].peer[e->pipe & 1]; int k = 0; while(pp[k]){ sender[k] = pp[k]; k++; } sender[k] = 0; slen = (u8)ux_slen(pp); have_sender = true; }
    /* o98: SCM_RIGHTS delivery on socketpair ends. Caller buffer + queued
       fd -> install + cmsghdr; caller buffer + empty queue -> controllen 0
       (the old code failed every such read, which broke nginx's channel);
       no caller buffer -> drop queued fds (Linux discard); MSG_PEEK leaves
       the queue untouched (v1 gap: peek reports no ancillary data). */
    if(!(f->rdx & 0x2) && n > 0){
     upair_t* up = &upairs[e->vfd]; int en = e->pipe & 1;
     if(ctlva && ctllen){
      if(up->fdqn[en] > 0){
       int pp = up->fdq_pair[en][0]; int pe = up->fdq_end[en][0]; int pnb = up->fdq_nb[en][0]; int pk = up->fdq_kind[en][0];
       for(int q = 1; q < up->fdqn[en]; q++){ up->fdq_pair[en][q-1] = up->fdq_pair[en][q]; up->fdq_end[en][q-1] = up->fdq_end[en][q]; up->fdq_nb[en][q-1] = up->fdq_nb[en][q]; up->fdq_kind[en][q-1] = up->fdq_kind[en][q]; }
       up->fdqn[en]--;
       if(ctllen < 20){ if(pk == 0) upairs[pp].refs[pe]--; else lx_mfd_unref(pp); outflags |= 0x08; mh[5] = 0; }
       else {
        int nfd = ep_alloc(pr);
        if(nfd < 0){ if(pk == 0) upairs[pp].refs[pe]--; else lx_mfd_unref(pp); outflags |= 0x08; mh[5] = 0; }
        else if(!lx_range_ok(pr, ctlva, 20) || lx_buf_denied(pr, ctlva, 20, true)){ if(pk == 0) upairs[pp].refs[pe]--; else lx_mfd_unref(pp); pr->ep[nfd].kind = EP_EMPTY; outflags |= 0x08; mh[5] = 0; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
        else {
         if(pk == 0){ pr->ep[nfd].kind = EP_UNIX; pr->ep[nfd].vfd = pp; pr->ep[nfd].pipe = pe; }
         else { pr->ep[nfd].kind = EP_MEMFD; pr->ep[nfd].vfd = pp; pr->ep[nfd].pipe = 0; }
         pr->ep[nfd].owned = 1; pr->ep[nfd].nb = (u8)pnb;
         *(u64*)(uptr)ctlva = 20; *(u32*)(uptr)(ctlva + 8) = 1; *(u32*)(uptr)(ctlva + 12) = 1; *(int*)(uptr)(ctlva + 16) = nfd;
         mh[5] = 20;
        }
       }
      } else mh[5] = 0;
     } else {
      while(up->fdqn[en] > 0){ int pp = up->fdq_pair[en][0]; int pe = up->fdq_end[en][0]; int pk = up->fdq_kind[en][0]; for(int q = 1; q < up->fdqn[en]; q++){ up->fdq_pair[en][q-1] = up->fdq_pair[en][q]; up->fdq_end[en][q-1] = up->fdq_end[en][q]; up->fdq_nb[en][q-1] = up->fdq_nb[en][q]; up->fdq_kind[en][q-1] = up->fdq_kind[en][q]; } up->fdqn[en]--; if(pk == 0) upairs[pp].refs[pe]--; else lx_mfd_unref(pp); }
     }
    }
   } else if(e->kind == EP_UX){
    if(ctlva && ctllen){ f->rax = (u64)-22; return; }   /* o98: control only on EP_UNIX */
    ux_t* u = &uxs[e->vfd];
    if(u->type != 2 || u->dead){ f->rax = (u64)-107; return; }
    u64 cap = total < UX_DG_CAP ? total : UX_DG_CAP;
    if(e->nb || (f->rdx & 0x40)){ n = ux_dg_dequeue(u, ux_scratch, cap, sender, &slen, &tr); }
    else { for(;;){ n = ux_dg_dequeue(u, ux_scratch, cap, sender, &slen, &tr); if(n != -11) break; if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); } }
    if(n >= 0){
     if(tr) outflags |= 0x20;   /* MSG_TRUNC */
     have_sender = true;
     u64 off = 0;
     for(u64 i = 0; i < niov && off < (u64)n; i++){
      u64 take = iovl[i] < (u64)n - off ? iovl[i] : (u64)n - off;
      if(!lx_range_ok(pr, iovp[i], take) || lx_buf_denied(pr, iovp[i], take, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
      for(u64 k = 0; k < take; k++) ((u8*)(uptr)iovp[i])[k] = ux_scratch[off + k];
      off += take;
     }
    }
   } else if(e->kind == EP_NL){
    if(ctlva && ctllen){ f->rax = (u64)-22; return; }   /* o98: control only on EP_UNIX */
    nl_t* nl = &nls[e->vfd];
    int rf = (int)f->rdx;
    int avail = nl->len - nl->off;
    if(avail <= 0 && !e->nb && !(rf & 0x40)){
     for(;;){ avail = nl->len - nl->off; if(avail > 0) break; if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; } net_poll(); thread_sleep_ticks(1); }
    }
    if(avail <= 0) n = -11;
    else {
     int cursor = nl->off; u64 copied = 0;
     for(u64 i = 0; i < niov; i++){
      int rem = nl->len - cursor; if(rem <= 0) break;
      u64 take = iovl[i] < (u64)rem ? iovl[i] : (u64)rem;
      if(!lx_range_ok(pr, iovp[i], take) || lx_buf_denied(pr, iovp[i], take, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
      u8* q = (u8*)(uptr)iovp[i];
      for(u64 k = 0; k < take; k++) q[k] = nl->buf[cursor + (int)k];
      cursor += (int)take; copied += take;
     }
     if(copied < (u64)avail) outflags |= 0x20;   /* MSG_TRUNC */
     if(!(rf & 0x2)){ nl->off = cursor; if(nl->off >= nl->len){ nl->len = 0; nl->off = 0; } }   /* MSG_PEEK keeps the queue */
     n = (rf & 0x20) ? avail : (long)copied;   /* MSG_TRUNC: report the full pending size */
     slen = 0;
     if(nameva && namelen && lx_range_ok(pr, nameva, 12) && !lx_buf_denied(pr, nameva, 12, true)){
      u8* sa = (u8*)(uptr)nameva;
      sa[0] = 16; sa[1] = 0; sa[2] = 0; sa[3] = 0; nl_p32(sa, 4, 0); nl_p32(sa, 8, 0);
      mh[1] = 12;
     }
     nameva = 0;   /* name already written; the common tail must not overwrite it */
    }
   } else { f->rax = (u64)-9; return; }
   if(n < 0){ f->rax = (u64)n; return; }
   if(nameva && namelen && lx_range_ok(pr, nameva, namelen) && !lx_buf_denied(pr, nameva, namelen, true)){
    u8* sa = (u8*)(uptr)nameva;
    if(have_sender && slen){ u32 need = slen; u32 w = namelen < need ? namelen : need; sa[0] = 1; sa[1] = 0; int k = 0; while(sender[k] && (u32)(2 + k) < w){ sa[2 + k] = (u8)sender[k]; k++; } mh[1] = need; }
    else mh[1] = 0;
   }
   mh[6] = outflags;
   f->rax = (u64)n; return;
  }
  case 48: {                                 /* shutdown(fd, how) — o93 */
   int fd = (int)f->rdi; int how = (int)f->rsi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].kind == EP_UNIX){
    if(pr->ep[fd].vfd < 0 || pr->ep[fd].vfd >= UPAIR_MAX){ f->rax = (u64)-9; return; }
    upair_t* up = &upairs[pr->ep[fd].vfd]; int en = pr->ep[fd].pipe & 1;
    if(how == 0){ up->shut_rd[en] = true; up->cnt[en] = 0; up->r[en] = 0; up->w[en] = 0; }
    else if(how == 1){ up->shut_wr[en] = true; }
    else if(how == 2){ up->shut_rd[en] = true; up->cnt[en] = 0; up->r[en] = 0; up->w[en] = 0; up->shut_wr[en] = true; }
    else { f->rax = (u64)-22; return; }
    f->rax = 0; return;
   }
   if(pr->ep[fd].kind == EP_UX){ f->rax = 0; return; }
   if(pr->ep[fd].kind == EP_NL){ f->rax = 0; return; }   /* o94 */
   f->rax = (u64)-38; return;   /* TCP/UDP: preserve the old unimplemented result */
  }
  case 54: {                                  /* setsockopt — o225: SO_RCVTIMEO is really stored for inet sockets; everything else still accept-and-ignore (O44) */
   int fd = (int)f->rdi;
   if(fd >= 0 && fd <= 1023 && (pr->ep[fd].kind == EP_SOCK_TCP || pr->ep[fd].kind == EP_SOCK_UDP)
      && (int)f->rsi == 1 && (int)f->rdx == 20 && f->r10 && f->r8 >= 16){
    if(!lx_range_ok(pr, f->r10, 16) || lx_buf_denied(pr, f->r10, 16, false)){ f->rax = (u64)-14; return; }
    const u64* tv = (const u64*)(uptr)f->r10;
    long long sec = (long long)tv[0]; long long usec = (long long)tv[1];
    if(sec < 0 || usec < 0 || usec >= 1000000){ f->rax = (u64)-22; return; }
    u64 ticks = (u64)sec * 100 + ((u64)usec + 9999) / 10000;   /* 100 ticks/s; sub-tick rounds up */
    if(ticks > 0xFFFFFFFFull) ticks = 0xFFFFFFFFull;
    if(pr->ep[fd].kind == EP_SOCK_TCP) net_tcp_conn_set_rcvtimeo(pr->ep[fd].vfd, (u32)ticks);
    else net_udp_sock_set_rcvtimeo(pr->ep[fd].vfd, (u32)ticks);
   }
   f->rax = 0; return;
  }
  case 55: {                                 /* getsockopt(fd, level, name, val=r10, len=r8): report no error pending (O44); o225: SO_RCVTIMEO reads back the stored value */
   int fd = (int)f->rdi;
   if(fd >= 0 && fd <= 1023 && (pr->ep[fd].kind == EP_SOCK_TCP || pr->ep[fd].kind == EP_SOCK_UDP)
      && (int)f->rsi == 1 && (int)f->rdx == 20 && f->r10 && f->r8){
    if(!lx_range_ok(pr, f->r8, 4) || lx_buf_denied(pr, f->r8, 4, false) || lx_buf_denied(pr, f->r8, 4, true)){ f->rax = (u64)-14; return; }
    u32* optlen = (u32*)(uptr)f->r8;
    if(*optlen >= 16){
     if(!lx_range_ok(pr, f->r10, 16) || lx_buf_denied(pr, f->r10, 16, true)){ f->rax = (u64)-14; return; }
     u32 ticks = (pr->ep[fd].kind == EP_SOCK_TCP) ? net_tcp_conn_rcvtimeo(pr->ep[fd].vfd) : net_udp_sock_rcvtimeo(pr->ep[fd].vfd);
     u64* tv = (u64*)(uptr)f->r10;
     tv[0] = ticks / 100; tv[1] = (u64)(ticks % 100) * 10000;
     *optlen = 16;
     f->rax = 0; return;
    }
   }
   if(f->r8 && (!lx_range_ok(pr, f->r8, 4) || lx_buf_denied(pr, f->r8, 4, false) || lx_buf_denied(pr, f->r8, 4, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(f->r8 && lx_range_ok(pr, f->r8, 4)){
    u32* optlen = (u32*)(uptr)f->r8;
    if(*optlen >= 4 && f->r10 && (!lx_range_ok(pr, f->r10, 4) || lx_buf_denied(pr, f->r10, 4, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    if(*optlen >= 4 && f->r10 && lx_range_ok(pr, f->r10, 4)){ *(u32*)(uptr)f->r10 = 0; *optlen = 4; }
   }
   f->rax = 0; return;
  }
  case 272: {                                /* unshare(flags) - o144: UTS only */
   u64 fl = f->rdi;
   const u64 NEWOTH = 0x2000000ULL|0x8000000ULL|0x10000000ULL|0x20000000ULL|0x40000000ULL;
   const u64 TOGGLE = 0x100ULL|0x200ULL|0x400ULL|0x800ULL|0x10000ULL|0x40000ULL;   /* VM/FS/FILES/SIGHAND/THREAD/SYSVSEM detaches: no-ops in our per-proc model */
   if(fl & ~(NEWOTH|0x4000000ULL|0x20000ULL|TOGGLE)){ f->rax = (u64)-22; return; }
   if(fl & NEWOTH){ f->rax = (u64)-22; return; }              /* unimplemented namespaces: honest EINVAL */
   if(fl & 0x4000000ULL){ int nu = lx_uts_clone_new(pr); if(nu < 0){ f->rax = (u64)-12; return; } lx_uts_put(pr); pr->lx_uts = nu; }
   if(fl & 0x20000ULL){ int nu = lx_mnt_clone_new(pr); if(nu < 0){ f->rax = (u64)-12; return; } lx_mnt_put(pr); pr->lx_mnt = nu; }   /* o145: unshare NEWNS detaches to a private copy of the bind table */
   f->rax = 0; return;
  }
  case 170: case 171: {                      /* sethostname / setdomainname - o144 (no CAP_SYS_ADMIN check yet: permission enforcement is the o120 long tail, recorded not faked) */
   u64 len = f->rsi;
   if(len > 64){ f->rax = (u64)-22; return; }
   if(len && (!lx_range_ok(pr, f->rdi, len) || lx_buf_denied(pr, f->rdi, len, false))){ f->rax = (u64)-14; return; }
   lx_uts_t* uu = lx_uts_of(pr);
   char* dst = (f->rax == 170) ? uu->nodename : uu->domainname;
   const char* src = (const char*)(uptr)f->rdi;
   for(u64 i = 0; i < len; i++) dst[i] = src[i];
   dst[len] = 0;
   f->rax = 0; return;
  }
  case 63: {                                 /* uname */
   if(!lx_range_ok(pr, f->rdi, 390) || lx_buf_denied(pr, f->rdi, 390, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   char* u = (char*)(uptr)f->rdi;
   lx_uts_t* uu = lx_uts_of(pr);   /* o144: nodename/domainname come from the caller's UTS ns */
   const char* fields[6] = { "Linux", uu->nodename, LONGOS_VERSION, "Alex OS", "x86_64", uu->domainname };
   for(int k = 0; k < 6; k++){
    char* d = u + k * 65; int i = 0;
    while(fields[k][i] && i < 64){ d[i] = fields[k][i]; i++; }
    while(i < 65) d[i++] = 0;
   }
   f->rax = 0; return;
  }
  case 60: {                                 /* exit: thread scope */
   lxthr_t* lt = lx_thr_find(sched_current_tid());
   if(lt){
    int code = (int)f->rdi;
    if(lt->ctid && lx_range_ok(pr, lt->ctid, 4)) *(volatile u32*)(uptr)lt->ctid = 0;
    lt->used = false;                          /* kstack reclaimed in process_wait */
    serial_text("[LX] thread exit code="); serial_hex32((u32)code); serial_text("\r\n");
    lx_gs_restore(); sched_exit_frame(f, code);
   }
   /* main thread: fall through to group exit below */
   int code = (int)f->rdi;
   if(pr->lx_tid_addr && lx_range_ok(pr, pr->lx_tid_addr, 4) && !lx_buf_denied(pr, pr->lx_tid_addr, 4, true)) *(volatile u32*)(uptr)pr->lx_tid_addr = 0;   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr) sched_kill(lx_thrs[i].tid, code);
   serial_text("[LX] exit code="); serial_hex32((u32)code); serial_text("\r\n");
   lx_child_exited(pr, (code & 0xFF) << 8); lx_reparent_children(pr);
   proc_close_all(pr);
   lx_gs_restore();
   sched_exit_frame(f, code);
   return;
  }
  case 231: {                                /* exit_group */
   int code = (int)f->rdi;
   if(pr->lx_tid_addr && lx_range_ok(pr, pr->lx_tid_addr, 4) && !lx_buf_denied(pr, pr->lx_tid_addr, 4, true)) *(volatile u32*)(uptr)pr->lx_tid_addr = 0;   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr){ if(lx_thrs[i].ctid && lx_range_ok(pr, lx_thrs[i].ctid, 4) && !lx_buf_denied(pr, lx_thrs[i].ctid, 4, true)) *(volatile u32*)(uptr)lx_thrs[i].ctid = 0; sched_kill(lx_thrs[i].tid, code); }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   serial_text("[LX] exit code="); serial_hex32((u32)code); serial_text("\r\n");
   lx_child_exited(pr, (code & 0xFF) << 8); lx_reparent_children(pr);
   proc_close_all(pr);
   lx_gs_restore();
   sched_exit_frame(f, code);
   return;
  }

  case 56: {                                 /* clone(flags=rdi, stack=rsi, ptid=rdx, ctid=r10, tls=r8) */
   { u64 nfl = f->rdi; const u64 NEWOTH = 0x2000000ULL|0x8000000ULL|0x10000000ULL|0x20000000ULL|0x40000000ULL;
     if(nfl & NEWOTH){ f->rax = (u64)-22; return; }              /* o144/o145: CGROUP/IPC/USER/PID/NET unimplemented - honest EINVAL; NEWUTS + NEWNS pass through */
     if((nfl & 0x10000) && (nfl & (0x4000000ULL|0x20000ULL))){ f->rax = (u64)-22; return; } }   /* o144/o145: CLONE_THREAD with NEWUTS/NEWNS is EINVAL (threads share the group ns in our model) */
   process_reap_detached();   /* o104: collect orphaned zombies before allocating - a parent that exited with unreaped zombies (registry overflow + a desktop-side reaper that may not tick during lx sessions) used to leak proc slots until every fork returned EAGAIN (LTP b1, post-kill02) */
   u64 flags = f->rdi;
   if(!(flags & 0x10000)){ int rc = lx_fork_impl(pr, f, flags, f->rdx, f->r10, f->rsi); f->rax = (u64)(long)rc; return; }   /* o90: the thread/process discriminator is CLONE_THREAD (0x10000), NOT CLONE_VM - Go's ForkExec clones with CLONE_VM|CLONE_VFORK|SIGCHLD and expects a real child process; the old VM test made it an lxthr, so go's wait4 on it returned ECHILD ("wait: no child processes") and every subprocess spawn broke. Deep-copy fork serves vfork callers: the child reads argv/env through copied pages and reports exec errors over the inherited pipe, exactly like a private fork. */
   { int rc = lx_clone_thread(pr, f, flags, f->rsi, f->rdx, f->r10, f->r8); f->rax = (u64)(long)rc; return; }
  }
  case 57: case 58: {                        /* fork / vfork (vfork served as fork) — A-7 */
   int rc = lx_fork_impl(pr, f, 17, 0, 0, 0);
   f->rax = (u64)(long)rc; return;
  }
  case 59: {                                 /* execve(path, argv, envp) — A-7 */
   char* path = lx_pscratch(pr, 0);
   if(!f->rdi){ f->rax = (u64)-14; return; }
   { int cpr = lx_copy_path(pr, path, f->rdi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228: was lx_copy_str(...,127) */
   char* apath = lx_pscratch(pr, 1);
   { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   lx_shm_flush_all(pr); lx_shm_clear(pr); pr->lx_nmshm = 0;   /* o90: the old image's shared mappings flush before teardown (execve does its own frame teardown, not proc_free_frames); o107: memfd shared records die with the old image too */
   /* Read argv BEFORE the old image is torn down. o81: tokens are
      joined with \x01 (a separator that cannot be typed at the ush
      prompt and virtually never appears in a real argument) and
      build_stack_linux_sep splits on it, so arguments containing
      spaces now survive execve intact (grep '2 x', tr '\n' ' ').
      Empty-string arguments still collapse - documented limit.
      envp is read the same way, right after argv (o87) — it must be
      copied before the old image is torn down, like argv. */
   /* o89: was joined[1024] / 16 pointers / 1000 bytes - gcc's
      collect2 execs ld with 50 argv / 1182 bytes, so the join
      truncated the tail before build_stack ever saw it. */
   static char joined[32768]; int jn = 0; joined[0] = 0;   /* o90: static - Go's compile line is ~180 tokens / 8 KB; the o89 4096/128 caps silently truncated its file list (undefined: mspan) */
   if(f->rsi && lx_range_ok(pr, f->rsi, 8)){
    const u64* arr = (const u64*)(const void*)(uptr)f->rsi;
    for(int i = 0; i < 1024; i++){
     if(!lx_range_ok(pr, f->rsi + (u64)i * 8, 8) || lx_buf_denied(pr, f->rsi + (u64)i * 8, 8, false)) break;   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     u64 pva = arr[i]; if(!pva) break;
     char tok[1024];
     if(!lx_copy_str(pr, tok, pva, 1000)) break;   /* A-9: was 120 - truncated long argv entries */
     /* ALL tokens join the new command line, argv[0] included:
        build_stack_linux treats the first token as argv[0] (the
        spawn path's contract — cf. geph's "/GEPH.BIN --config ...").
        Dropping argv[0] here shifted every execve'd program's argv
        left by one (masked for years by toybox applet dispatch). */
     int q = 0; while(tok[q] && jn < 32760){ joined[jn++] = tok[q++]; }
     if(jn < 32767) joined[jn++] = '\x01';
    }
   }
   if(jn && joined[jn - 1] == '\x01') jn--;
   joined[jn] = 0;
   /* o87: honor envp (rdx). git prepends its exec dir to PATH for its
      shell-spawned helpers (git-upload-pack); dropping envp made every
      such helper unfindable (clone died 127). NULL/unreadable envp
      falls back to the synthesized spawn environment in the stack
      builder. Same \x01 join, same 250-char token cap as argv. */
   static char joined_env[8192]; int en = 0; joined_env[0] = 0;   /* o90: static, matches the widened argv join */
   if(f->rdx && lx_range_ok(pr, f->rdx, 8)){
    const u64* earr = (const u64*)(const void*)(uptr)f->rdx;
    for(int i = 0; i < 256; i++){
     if(!lx_range_ok(pr, f->rdx + (u64)i * 8, 8) || lx_buf_denied(pr, f->rdx + (u64)i * 8, 8, false)) break;   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     u64 pva = earr[i]; if(!pva) break;
     char tok[1024];
     if(!lx_copy_str(pr, tok, pva, 1000)) break;
     int q = 0; while(tok[q] && en < 8180){ joined_env[en++] = tok[q++]; }
     if(en < 8191) joined_env[en++] = '\x01';
    }
   }
   if(en && joined_env[en - 1] == '\x01') en--;
   joined_env[en] = 0;
   /* o83 binfmt_script: a "#!" file re-execs through its interpreter -
      argv becomes [interp, opt-arg?, script-as-spelled, args[1..]] and
      apath re-resolves to the interpreter (a guest path, so a chrooted
      caller's /bin/sh is the root's own). Up to 4 levels. A file that is
      neither ELF nor script is ENOEXEC, on which bash falls back to
      interpreting the file itself. dpkg maintainer scripts need this. */
   for(int lvl = 0; lvl < 4; lvl++){
    u8 hdr[256]; int hn = 0;
    { int fd = vfs_open(apath, 0, 0); if(fd < 0){ f->rax = (u64)-2; return; } hn = (int)vfs_read(fd, hdr, 255); vfs_close(fd); if(hn < 0) hn = 0; hdr[hn] = 0; }
    if(hn >= 4 && hdr[0] == 0x7F && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F') break;
    if(!(hn >= 2 && hdr[0] == '#' && hdr[1] == '!')){ f->rax = (u64)-8; return; }
    int p = 2; while(p < hn && (hdr[p] == ' ' || hdr[p] == '\t')) p++;
    char interp[128]; int ii = 0; while(p < hn && hdr[p] != ' ' && hdr[p] != '\t' && hdr[p] != '\n' && hdr[p] != '\r' && ii < 120) interp[ii++] = (char)hdr[p++]; interp[ii] = 0;
    while(p < hn && (hdr[p] == ' ' || hdr[p] == '\t')) p++;
    char optarg[128]; int oi = 0; while(p < hn && hdr[p] != '\n' && hdr[p] != '\r' && oi < 120) optarg[oi++] = (char)hdr[p++]; while(oi && (optarg[oi - 1] == ' ' || optarg[oi - 1] == '\t')) optarg[--oi] = 0; optarg[oi] = 0;
    if(!interp[0]){ f->rax = (u64)-8; return; }
    char nj[4096]; int nn = 0;   /* o89: match the widened joined[] */
    for(int q = 0; interp[q] && nn < 4090; q++) nj[nn++] = interp[q];
    if(oi){ if(nn < 4095) nj[nn++] = '\x01'; for(int q = 0; optarg[q] && nn < 4090; q++) nj[nn++] = optarg[q]; }
    if(nn < 4095) nj[nn++] = '\x01';
    for(int q = 0; path[q] && nn < 4090; q++) nj[nn++] = path[q];
    int sep = 0; while(joined[sep] && joined[sep] != '\x01') sep++;
    if(joined[sep] == '\x01'){ sep++; if(nn < 4095) nj[nn++] = '\x01'; for(int q = sep; joined[q] && nn < 4090; q++) nj[nn++] = joined[q]; }
    nj[nn] = 0;
    for(int q = 0; q <= nn; q++) joined[q] = nj[q];
    jn = nn;
    { int rr = resolve_into_big(pr, interp, apath); if(rr){ f->rax = (u64)(long)rr; return; } }   /* o228 */
   }
   elf_src_t es;
   if(!elf_src_for_path(apath, &es)){ f->rax = (u64)-2; return; }   /* ENOENT: caller stays alive */
   for(int i = 3; i < 1024; i++) if(pr->ep[i].kind && pr->ep[i].cx) ep_release(pr, i);
   for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr && lx_thrs[i].tid != sched_current_tid()) sched_kill(lx_thrs[i].tid, 9);   /* de-thread */
   /* RACE-FIX (2026-10-26): the old image's frames must NOT be freed
      here. This thread keeps running under the OLD CR3 until
      sched_set_cr3 below, and every kernel access in between (the
      loader reading the master table through identity VA, fs reads,
      staging) walks the old table's full PML4->PDPT->PD->PT chain.
      Freeing the sub-table frames let the PMM reissue them to the
      staging buffer and the new image, which overwrote the live
      chain mid-walk: the loader's master-table read then faulted
      not-present, and fault delivery under the same broken CR3
      escalated to a triple fault (deterministic for low-band procs,
      whose private slot-0 subtree is registered; the old comment's
      "keep the pml4 page" was not enough — the whole chain is live).
      Snapshot the old registry span instead; the frames are freed
      after the CR3 switch, once nothing walks the old table. */
   u64 old_pml4 = pr->pml4; u32 old_nframes = pr->nframes; (void)old_pml4;
   pr->lx_nrsv = 0; pr->lx_nvma = 0; pr->lx_tid_addr = 0;   /* execing thread's handler nesting resets; its mask is preserved (Linux) */
   { lxthr_t* ext = lx_cur_thr(); if(ext){ ext->sigsp = 0; ext->susp_pend = false; } }
   pr->lx_interp_base = 0; pr->lx_exe_entry = 0;
   for(int si = 0; si < 65; si++) if(pr->lx_sighand[si] > 1){ pr->lx_sighand[si] = 0; pr->lx_sigact_flags[si] = 0; pr->lx_sigact_restorer[si] = 0; pr->lx_sigact_mask[si] = 0; }
   { int q = 0; while(apath[q] && q < (int)sizeof(pr->lx_path) - 1){ pr->lx_path[q] = apath[q]; q++; } pr->lx_path[q] = 0; }   /* o228 */
   { int q = 0; while(apath[q] && q < 63){ pr->lx_exe[q] = apath[q]; q++; } pr->lx_exe[q] = 0; }   /* o91: execve must refresh /proc/self/exe too - it was only set at the initial spawn and inherited across fork, so every later program (rustc) read back the launcher's first target and derived a bogus sysroot ("/") from it */
   /* Stage the image in RAM first (like spawn-by-path): the loader's
      per-page vfs reads through the FAT layer take minutes otherwise. */
   elf_src_t use = es; u8* stage = 0; u64 stage_pg = 0;
   if(es.len && es.len <= 0x800000ULL){
    /* PMM-direct staging: a large kmalloc from an lx thread after a
       fork was observed to wedge the kernel heap (root cause TBD);
       raw frames sidestep it and are freed right after the load. */
    stage_pg = pmm_alloc_frames((u32)((es.len + 4095) / 4096));
    if(stage_pg){
     stage = (u8*)(uptr)stage_pg;
     int fd = vfs_open(apath, 0, 0); bool ok = false;
     if(fd >= 0){ u64 off = 0; ok = true; while(off < es.len){ u32 chunk = (es.len - off > 16384) ? 16384 : (u32)(es.len - off); long r = vfs_read(fd, stage + off, chunk); if(r != (long)chunk){ ok = false; break; } off += chunk; } vfs_close(fd); }
     if(ok){ use.mem = stage; use.path = 0; use.len = es.len; } else { pmm_free_frames(stage_pg, (u32)((es.len + 4095) / 4096)); stage = 0; stage_pg = 0; }
    }
   }
   int rc = load_elf_src(pr, &use);
   if(pr->pml4) sched_set_cr3(sched_current_tid(), pr->pml4);
   if(stage_pg) pmm_free_frames(stage_pg, (u32)((es.len + 4095) / 4096));
   if(!rc){
    /* Deferred teardown: the CR3 switch is done, so the old table's
       frames (registry span [0, old_nframes), including the old pml4
       page itself) are unreachable now. The new image's frames were
       appended after that span and are disjoint — the PMM could not
       reissue old frames while they were still registered. Compact
       the registry down to just the new span. On load failure the
       process exits and proc_free_frames reclaims everything. */
    for(u32 i = 0; i < old_nframes && i < pr->nframes; i++) pmm_free_frames(pr->frames[i], 1);
    u32 w = 0;
    for(u32 i = old_nframes; i < pr->nframes; i++) pr->frames[w++] = pr->frames[i];
    pr->nframes = w; pr->fr_alloc = w; pr->fr_freed = 0;  /* o90: counters follow the compacted registry across execve */
   }
   if(rc){ serial_text("[LX] execve load failed\r\n"); sched_exit_frame(f, 127); return; }
   pr->lx_brk_cur = pr->lx_brk; pr->lx_mmap_next = pr->lx_low ? (pr->lx_stack_top - LX_LOW_MMAP_SPAN) : LX_ARENA_BASE; pr->lx_nfva = 0;   /* o108: the new image starts with an empty VA free list */
   pr->bnd_va = 0; pr->bnd_len = 0; pr->bnd_cur = -1; pr->bnd_looper = false; pr->bnd_slotmask = 0; pr->bnd_nh = 0;   /* A-8: execve drops binder registrations (fds close via cloexec sweep; buffer belongs to the old image) */
   if(!pr->lx_brk_cap) pr->lx_brk_cap = pr->lx_brk + 0x800000ULL;
   u64 rsp = build_stack_linux_sep(pr, joined, joined_env, apath, '\x01');
   u64* fw = (u64*)(void*)f;
   for(int i = 0; i < 22; i++) fw[i] = 0;
   fw[17] = pr->entry; fw[18] = 0x1B; fw[19] = 0x202; fw[20] = rsp; fw[21] = 0x23;
   return;
  }
  case 130: {                                /* rt_sigsuspend(mask, len) — A-7 */
   if(f->rsi != 8){ f->rax = (u64)-22; return; }   /* o132: sigsetsize must be sizeof(sigset_t) (2nd arg); checked before blocking (kernel order) */
   if(!f->rdi || !lx_range_ok(pr, f->rdi, 8) || lx_buf_denied(pr, f->rdi, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u64 want = *(const u64*)(const void*)(uptr)f->rdi;
   lxthr_t* spt = lx_cur_thr();
   u64 saved = spt ? spt->sigmask : 0;
   if(spt) spt->sigmask = want & ~((1ULL << 8) | (1ULL << 18));   /* SIGKILL/SIGSTOP unmaskable-proof */
   while(spt && !(lx_cur_pend(pr, spt) & ~spt->sigmask)){ net_poll(); thread_sleep_ticks(1); }
   /* Do NOT restore the pre-suspend mask here: in Linux the catching
      handler is delivered while the suspend mask is still in effect
      (SIGCHLD is typically blocked outside the suspend, so restoring
      first would make the handler undeliverable and livelock the
      waiter in a suspend-spin). The wrapper pass runs with the suspend
      mask in force; it either delivers a handler (rt_sigreturn then
      restores lx_susp_saved via the frame's saved mask) or, when it
      finishes without delivering, restores the mask itself. */
   if(spt){ spt->susp_saved = saved; spt->susp_pend = true; }
   f->rax = (u64)-4; return;                                /* always EINTR */
  }
  case 61: {                                 /* wait4(pid, status, options, rusage) — A-7 */
   process_reap_detached();   /* o104: opportunistic orphan sweep (Linux reaps orphans via init continuously; our reaper is call-driven, so also collect at wait4/kill observation points, not only at fork/ush poll) */
   int wpid = (int)f->rdi;
   proc_t* zc = 0;
   for(;;){
    bool any = false; zc = 0;
    for(int i = 0; i < MAXPROCS; i++){
     proc_t* c = &procs[i];
     if(!c->used || !c->linux || c->lx_ppid != pr->tid) continue;
     bool match = (wpid == -1) || (wpid == c->tid) || (wpid == 0 && c->lx_pgid == pr->lx_pgid) || (wpid < -1 && c->lx_pgid == -wpid);
     if(!match) continue;
     any = true;
     if(c->lx_zombie){ zc = c; break; }
    }
    if(zc) break;
    if(!any){ f->rax = (u64)-10; return; }                       /* ECHILD */
    if(f->rdx & 1){ f->rax = 0; return; }                        /* WNOHANG */
    u64 pend = lx_eintr_pending(pr); /* SIGCHLD alone never EINTRs */
    if(pend){ f->rax = (u64)-4; return; }
    net_poll(); thread_sleep_ticks(1);
   }
   int ctid = zc->tid; int wst = zc->lx_wstatus;
   while(sched_state_of(ctid) != 2 && sched_state_of(ctid) != 0) thread_sleep_ticks(1);   /* o90 close: state 0 = already collected elsewhere (done); sleep-wait, never an unbounded yield spin */
   { int code = 0; sched_collect(ctid, &code); }
   for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == zc){ int tr = 0; while(sched_state_of(lx_thrs[i].tid) != 2 && sched_state_of(lx_thrs[i].tid) != 0 && tr++ < 300000) thread_yield(); int cc = 0; sched_collect(lx_thrs[i].tid, &cc); if(lx_thrs[i].kstack){ kfree(lx_thrs[i].kstack); lx_thrs[i].kstack = 0; } nv_thr_stack_release(zc, &lx_thrs[i]); lx_thrs[i].used = false; }   /* o90: state 0 (already collected - the main thread was just collected by sched_collect(ctid) above) is done too; without this the main slot spun the full 300000-yield cap (~50 min at 10 ms/yield) per wait4 */
   proc_close_all(zc); proc_free_frames(zc);
   if(zc->lx_kstack){ lx_kstack_hwm(zc); kfree(zc->lx_kstack); zc->lx_kstack = 0; }
   lx_uts_put(zc); lx_mnt_put(zc);   /* o144/o145: drop the UTS + mount ns references */
   zc->used = false; zc->lx_zombie = false;
   if(f->rsi && (!lx_range_ok(pr, f->rsi, 4) || lx_buf_denied(pr, f->rsi, 4, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(f->rsi && lx_range_ok(pr, f->rsi, 4)) *(u32*)(uptr)f->rsi = (u32)wst;
   if(f->r10 && (!lx_range_ok(pr, f->r10, 144) || lx_buf_denied(pr, f->r10, 144, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(f->r10 && lx_range_ok(pr, f->r10, 144)){ u8* rb = (u8*)(uptr)f->r10; for(int i = 0; i < 144; i++) rb[i] = 0; }
   f->rax = (u64)ctid; return;
  }
  case 435: {                                /* clone3(args=rdi, size=rsi) - o126 (was ENOSYS: glibc fell back to clone) */
   process_reap_detached();
   u64 size = f->rsi;
   if(size < 64){ f->rax = (u64)-22; return; }                                    /* sizeof(clone_args) v0 = 64 */
   if(size > 4096){ f->rax = (u64)-7; return; }                                   /* > PAGE_SIZE: E2BIG (copy_clone_args_from_user) */
   if(!f->rdi || !lx_range_ok(pr, f->rdi, size) || lx_buf_denied(pr, f->rdi, size, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ /* o129: the tail-zero loop reads bytes 88..size, so a partial range check left the tail faulting */
   u64 a[11]; for(int i = 0; i < 11; i++) a[i] = 0;
   { const u64* src = (const u64*)(const void*)(uptr)f->rdi; u64 nw = (size < 88 ? size : 88) / 8; for(u64 i = 0; i < nw; i++) a[i] = src[i]; }
   if(size > 88){ const u8* tail = (const u8*)(uptr)f->rdi; for(u64 i = 88; i < size; i++) if(tail[i]){ f->rax = (u64)-7; return; } }   /* fields past the known struct must be zero (nonzero: E2BIG, copy_struct_from_user) */
   u64 cflags = a[0];
   const u64 NEWXX = 0x20000ULL | 0x2000000ULL | 0x4000000ULL | 0x8000000ULL | 0x10000000ULL | 0x20000000ULL | 0x40000000ULL;   /* CLONE_NEWNS/CGROUP/UTS/IPC/USER/PID/NET: no namespaces exist */
   if(cflags & (NEWXX & ~(0x4000000ULL|0x20000ULL))){ f->rax = (u64)-22; return; }   /* o144/o145: CLONE_NEWUTS + CLONE_NEWNS are implemented in lx_fork_impl; the other namespaces stay EINVAL */
   if(cflags & 0x200000000ULL){ f->rax = (u64)-22; return; }                     /* CLONE_INTO_CGROUP: no cgroups */
   if(cflags & 0x1000){ f->rax = (u64)-22; return; }                              /* CLONE_PIDFD: pidfd not implemented yet (v1 boundary) */
   if(size >= 80 && a[9]){ f->rax = (u64)-22; return; }                           /* set_tid_size > 0: no set_tid support */
   if(a[4] > 64){ f->rax = (u64)-22; return; }                                    /* exit_signal must be a valid signal number or 0 */
   u64 stack = a[5], stack_size = a[6];
   if(stack_size && !stack){ f->rax = (u64)-22; return; }
   if(stack && !stack_size){ f->rax = (u64)-22; return; }                         /* clone3: stack and stack_size come as a pair (the clone difference) */
   u64 stack_top = stack ? stack + stack_size : 0;                                /* args.stack is the LOW end; child SP is its top */
   u64 eflags = (cflags & ~0xFFULL) | (a[4] & 0xFF);                              /* exit_signal rides the low byte, as in legacy clone */
   if(cflags & 0x10000){ int rc = lx_clone_thread(pr, f, eflags, stack_top, a[3], a[2], a[7]); f->rax = (u64)(long)rc; return; }
   { int rc = lx_fork_impl(pr, f, eflags, a[3], a[2], stack_top); f->rax = (u64)(long)rc; return; }
  }
  case 97: case 160: case 302: {             /* getrlimit / setrlimit / prlimit64 — A-9: bionic pthread_getattr_np calls getrlimit first; ENOSYS killed ART Thread::Init */
   if(f->rax == 160){ if((int)f->rdi == 1 && lx_range_ok(pr, f->rsi, 16) && !lx_buf_denied(pr, f->rsi, 16, false)){ const u64* nl = (const u64*)(uptr)f->rsi; if(nl[0] <= nl[1]) pr->lx_rlim_fsize = nl[0]; } f->rax = 0; return; }   /* o104hunt: RLIMIT_FSIZE really stored; other resources stay accept-only */
   u64 res = (f->rax == 302) ? f->rsi : f->rdi;
   u64 out = (f->rax == 302) ? f->r10 : f->rsi;   /* prlimit64(pid, res, new, old) */
   if(f->rax == 302 && f->rdx){ if((int)f->rsi == 1 && lx_range_ok(pr, f->rdx, 16) && !lx_buf_denied(pr, f->rdx, 16, false)){ const u64* nl = (const u64*)(uptr)f->rdx; if(nl[0] <= nl[1]) pr->lx_rlim_fsize = nl[0]; } }   /* o104hunt: prlimit64 FSIZE set */
   if(out){
    if(!lx_range_ok(pr, out, 16) || lx_buf_denied(pr, out, 16, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u64* rl = (u64*)(uptr)out;
    u64 cur = 0xFFFFFFFFFFFFFFFFULL, max = 0xFFFFFFFFFFFFFFFFULL;
    if(res == 1){ cur = pr->lx_rlim_fsize; max = pr->lx_rlim_fsize; }   /* o104hunt: RLIMIT_FSIZE */
    else if(res == 3){ cur = 0x800000ULL; max = 0x800000ULL; }            /* RLIMIT_STACK: 8 MiB */
    else if(res == 7){ cur = 1024; max = 4096; }                    /* RLIMIT_NOFILE */
    else if(res == 4){ cur = 0; }                                   /* RLIMIT_CORE */
    rl[0] = cur; rl[1] = max;
   }
   f->rax = 0; return;
  }
  case 98: {                                 /* getrusage(who, ru) — no accounting yet: zeroed usage */
   if(f->rsi && (!lx_range_ok(pr, f->rsi, 144) || lx_buf_denied(pr, f->rsi, 144, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(f->rsi && lx_range_ok(pr, f->rsi, 144)){ u8* rb = (u8*)(uptr)f->rsi; for(int i = 0; i < 144; i++) rb[i] = 0; }
   f->rax = 0; return;
  }
  case 9: {                                  /* mmap */
   u64 len = f->rsi;
   if(!len){ f->rax = (u64)-22; return; }
   { u32 mtype = (u32)f->r10 & 0x0F; if(mtype != 1 && mtype != 2 && mtype != 3){ f->rax = (u64)-22; return; } }   /* o104hunt: MAP_TYPE must be MAP_SHARED/PRIVATE/SHARED_VALIDATE - flags carrying neither (mmap06's MAP_FILE-only case) are EINVAL */
   u64 pages = (len + 4095) / 4096;
   u64 base;
   if((f->r10 & 0x10) && f->rdi){ base = f->rdi & ~0xFFFULL; lx_va_carve(pr, base, pages * 4096); }   /* o108: FIXED takes the address as-is; punch it out of the free list */
   else { base = lx_va_alloc(pr, pages * 4096); if(!base){ f->rax = (u64)-12; return; } }   /* o108: recycled free range first, bump second (was bump-only: the o105 VA exhaustion) */
   if(!lx_range_ok(pr, base, pages * 4096)){ f->rax = (u64)-12; return; }
   if((f->r10 & 0x40) && base + pages * 4096 > 0x80000000ULL){ lx_va_free(pr, base, pages * 4096); f->rax = (u64)-12; return; }   /* o104hunt: MAP_32BIT - a mapping that cannot fit under 2 GiB is ENOMEM (mmap23 asks for exactly 2 GiB; the arena lives above 1 GiB) */
   { u64 _fx0 = base, _fx1 = base + pages * 4096; lx_rsv_split(pr, _fx0); lx_rsv_split(pr, _fx1); for(int i = 0; i < pr->lx_nrsv;){ u64 va = pr->lx_rsv_va[i], vl = pr->lx_rsv_len[i]; if(va >= _fx0 && va + vl <= _fx1){ pr->lx_nrsv--; pr->lx_rsv_va[i] = pr->lx_rsv_va[pr->lx_nrsv]; pr->lx_rsv_len[i] = pr->lx_rsv_len[pr->lx_nrsv]; pr->lx_rsv_prot[i] = pr->lx_rsv_prot[pr->lx_nrsv]; continue; } i++; } }   /* o90fix: retire reservations overlapped by the new mapping (MAP_FIXED over a PROT_NONE arena reservation left a stale prot-0 entry covering live RW pages, and lx_buf_denied denied them; Go sigaltstack then EFAULTed and suicided to 0xF1). Split at both edges first, as mprotect does. */
   /* O59: large anonymous mappings become lazy reservations, paged in
      on first touch by fault_dispatch. Bionic's scudo allocator
      reserves ~8 GiB up front; it only ever touches a few MiB. */
   if((int)f->r8 == -1 && !(f->r10 & 0x10) && pages >= 1024){
    if(pr->lx_nrsv >= 512){ f->rax = (u64)-12; return; }
    pr->lx_rsv_va[pr->lx_nrsv] = base; pr->lx_rsv_len[pr->lx_nrsv] = pages * 4096; pr->lx_rsv_prot[pr->lx_nrsv] = (u8)(f->rdx & 7); pr->lx_nrsv++;
    lx_vma_add(pr, base, pages * 4096, 3, (f->r10 & 1) != 0);
    f->rax = base; return;
   }
   /* O58: file-backed private mmap (copy-in) - the dynamic loader
      maps shared libraries this way. Pages are filled eagerly from
      the file, like the ELF loader does (no demand paging in this
      kernel). Regular VFS files only; MAP_SHARED is served as
      private (the loader uses PRIVATE for libraries anyway). */
   int mfd = (int)f->r8;
   if(f->r10 & 0x20) mfd = -1;   /* o120: MAP_ANONYMOUS ignores the fd argument entirely (read02 mmaps a PROT_NONE bad-address page with fd 0 and got ENODEV) */
   ep_t* me = 0; bool bmap = false; lxmfd_t* mm = 0; int mslot = -1; bool zdev = false; int zacc = 0;
   if(mfd >= 0 && mfd <= 1023 && pr->ep[mfd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH mmap (MAP_ANONYMOUS has already reset mfd to -1 above - Linux ignores the fd there too) */
   if(mfd != -1){
    if(mfd < 0 || mfd > 1023){ f->rax = (u64)-9; return; }
    me = &pr->ep[mfd];
    if(me->kind == EP_BINDER){ bmap = true; me = 0; }        /* A-8: binder mmap = the receive buffer (plain pages) */
    else if(me->kind == EP_MEMFD){ mslot = me->vfd; mm = &lx_mfds[me->vfd]; me = 0; }   /* P1: memfd mmap = copy-in from the slot buffer (MAP_SHARED served as private, same as VFS); o107: MAP_SHARED now maps the frames themselves */
    else if(me->kind == EP_NULL && me->vfd == 1){ zdev = true; zacc = me->pipe & 3; me = 0; }   /* o104: /dev/zero mmaps as anonymous zero pages (was ENODEV; LTP mprotect01 setup3); its open mode still caps the VMA max-prot */
    else if(me->kind != EP_VFS){ f->rax = (u64)-19; return; }   /* ENODEV */
   }
   if(me){ int acc = vfs_fd_flags(me->vfd) & 3; if(acc == 1 || ((f->r10 & 1) && (f->rdx & 2) && acc == 0)){ lx_va_free(pr, base, pages * 4096); f->rax = (u64)-13; return; } }   /* o104hunt: mmap06 - a write-only fd supports NO file mapping (EACCES for every prot/type pair), and MAP_SHARED+PROT_WRITE on a read-only fd is EACCES */
   if(zdev && (zacc == 1 || ((f->r10 & 1) && (f->rdx & 2) && zacc == 0))){ lx_va_free(pr, base, pages * 4096); f->rax = (u64)-13; return; }   /* o104hunt: /dev/zero obeys the same access rules */
   long saved = -1;
   if(me){ saved = vfs_lseek(me->vfd, 0, 1); if(saved >= 0) vfs_lseek(me->vfd, (long)f->r9, 0); }
   if(mm && (f->r10 & 1)){   /* o107: MAP_SHARED on a memfd maps the slot's OWN frames - the Wayland shm-pool semantic. No copy-in, no flush: every mapper (this process, fork children, SCM_RIGHTS receivers) reads and writes the same physical pages. Pages past the current size map a shared zero page (Linux would SIGBUS on touch; pools are always ftruncate-sized first, so this is a documented v1 approximation). */
    if(!mfd_ensure(mm, mm->size)){ f->rax = (u64)-12; return; }
    static u64 mfd_zpage;
    if(!mfd_zpage){ mfd_zpage = pmm_alloc_frames(1); if(mfd_zpage){ u8* z = (u8*)(uptr)mfd_zpage; for(int k = 0; k < 4096; k++) z[k] = 0; } }
    for(u64 i = 0; i < pages; i++){
     u64 idx = f->r9 / 4096 + i;
     u64 phys = idx < mm->nframes ? mm->frames[idx] : mfd_zpage;
     if(!phys || !map_user_prot(pr, base + i * 4096, phys, (f->rdx & 2) != 0)){ f->rax = (u64)-12; return; }
     if(!(f->rdx & 7)){   /* o133: memfd-SHARED PROT_NONE also born in the marker encoding (frame retained for mprotect restore, same as the main loop) */
      u64* pte = lx_pte_of(pr, base + i * 4096);
      if(pte && (*pte & 1ULL)){ *pte = (*pte & ~1ULL & ~2ULL) | 0x200ULL; __asm__ volatile("invlpg (%0)"::"r"(base + i * 4096):"memory"); }
     }
    }
    if(pr->lx_nmshm < 8){ int si = pr->lx_nmshm++; pr->lx_mshm_va[si] = base; pr->lx_mshm_len[si] = pages * 4096; pr->lx_mshm_slot[si] = mslot; pr->lx_mshm_off[si] = f->r9; }   /* o107: registered so fork shares the PTEs and munmap can retire the record */
    lx_vma_add(pr, base, pages * 4096, 3, true);
    f->rax = base; return;
   }
   for(u64 i = 0; i < pages; i++){
    u64 phys = proc_new_frame(pr);
    if(!phys){ if(me && saved >= 0) vfs_lseek(me->vfd, saved, 0); f->rax = (u64)-12; return; }
    if(me){
     u64 want = len - i * 4096; if(want > 4096) want = 4096;
     vfs_read(me->vfd, (void*)(uptr)phys, want);   /* short read at EOF: page tail stays zeroed */
    }
    else if(mm){
     u64 off = f->r9 + i * 4096;
     u64 want = len - i * 4096; if(want > 4096) want = 4096;
     if(off < mm->size){ u64 avail = mm->size - off; if(want > avail) want = avail; u8* dp = (u8*)(uptr)phys; mfd_read_at(mm, off, dp, want); }   /* o107: private copy-in now reads the slot's frames (was the kmalloc buffer) */
    }
    if(!map_user_prot(pr, base + i * 4096, phys, (f->rdx & 2) != 0)){ if(me && saved >= 0) vfs_lseek(me->vfd, saved, 0); f->rax = (u64)-12; return; }   /* o104: honor the mmap prot on eager pages (was always RW: a PROT_READ MAP_SHARED page accepted writes - mprotect02) */
    if(!(f->rdx & 7) && !bmap){   /* o128: a fresh PROT_NONE page must be born in the marker encoding (non-present + bit 9, frame retained) - mapping it present+U+RO made it readable by the guest AND by kernel copy-in (probe159: user read succeeded, fcntl13 read a zero flock). mprotect's restore path already understands the marker. o133: extended from anonymous-only to file- and memfd-backed pages (binder stays excluded: its receive buffer is kernel-accessed). */
     u64* pte = lx_pte_of(pr, base + i * 4096);
     if(pte && (*pte & 1ULL)){ *pte = (*pte & ~1ULL & ~2ULL) | 0x200ULL; __asm__ volatile("invlpg (%0)"::"r"(base + i * 4096):"memory"); }
    }
   }
   if(me && saved >= 0) vfs_lseek(me->vfd, saved, 0);
   if(me && (f->r10 & 1) && (f->rdx & 2) && pr->lx_nshm < 32){ int si = pr->lx_nshm++; pr->lx_shm_va[si] = base; pr->lx_shm_len[si] = len; pr->lx_shm_vfd[si] = me->vfd; pr->lx_shm_off[si] = f->r9; vfs_pin(me->vfd); }   /* o90: MAP_SHARED + PROT_WRITE only - the linker's ~30 PROT_READ input mappings filled the first 8-slot table and starved its one writable output mapping (r11: zero flushes, hello stayed zeros) */
   if(bmap){ pr->bnd_va = base; pr->bnd_len = pages * 4096; pr->bnd_slotmask = 0; }   /* A-8 */
   { int maxp = 3; bool shr = (f->r10 & 1) != 0;
     if(shr && me){ int acc = vfs_fd_flags(me->vfd) & 3; maxp = (acc == 0) ? 1 : 3; }
     if(shr && zdev) maxp = (zacc == 0) ? 1 : 3;
     lx_vma_add(pr, base, pages * 4096, maxp, shr); }
   f->rax = base; return;
  }
  case 28: f->rax = 0; return;               /* madvise: accept */
  case 10: {                                 /* mprotect - o104: real validation + PTE enforcement (was accept-only; LTP mprotect01-04, munmap04) */
   u64 addr = f->rdi; u64 len = f->rsi; int prot = (int)f->rdx & 7;
   if(addr & 0xFFFULL){ f->rax = (u64)-22; return; }
   if(!len){ f->rax = 0; return; }
   u64 end = addr + ((len + 4095) & ~0xFFFULL);
   if(end < addr){ f->rax = (u64)-12; return; }
   for(u64 pg = addr; pg < end; pg += 4096){
    bool cov = false;
    for(int i = 0; i < pr->lx_nvma && !cov; i++) if(pg >= pr->lx_vma_va[i] && pg < pr->lx_vma_va[i] + pr->lx_vma_len[i]) cov = true;
    for(int i = 0; i < pr->lx_nrsv && !cov; i++) if(pg >= pr->lx_rsv_va[i] && pg < pr->lx_rsv_va[i] + pr->lx_rsv_len[i]) cov = true;   /* o104 fix: a lazy reservation is real coverage - Go mprotects arena reservations before any page materializes; the 64-entry VMA table alone misses them once full */
    if(!cov){ u64* pte = lx_pte_of(pr, pg); if(pte && ((*pte & 1ULL) || (*pte & 0x200ULL))) cov = true; }   /* kernel-loader mappings (ELF segments) are not mmap VMAs, but ld.so legitimately mprotects them (RELRO) */
    if(!cov){ f->rax = (u64)-12; return; }
   }
   if(prot & 2){
    for(int i = 0; i < pr->lx_nvma; i++){
     if(!pr->lx_vma_shr[i] || (pr->lx_vma_maxp[i] & 2)) continue;
     if(pr->lx_vma_va[i] < end && addr < pr->lx_vma_va[i] + pr->lx_vma_len[i]){ f->rax = (u64)-13; return; }
    }
   }
   lx_rsv_split(pr, addr); lx_rsv_split(pr, end);
   for(int i = 0; i < pr->lx_nrsv; i++) if(pr->lx_rsv_va[i] >= addr && pr->lx_rsv_va[i] < end) pr->lx_rsv_prot[i] = (u8)prot;
   for(u64 pg = addr; pg < end; pg += 4096){
    u64* pte = lx_pte_of(pr, pg); if(!pte) continue;
    u64 e = *pte;
    if(e & 1ULL){ if(prot == 0) *pte = (e & ~1ULL & ~2ULL) | 0x200ULL; else *pte = (e & ~0x200ULL & ~2ULL) | 1ULL | ((prot & 2) ? 2ULL : 0ULL); }
    else if((e & 0x200ULL) && prot != 0) *pte = (e & ~0x200ULL & ~2ULL) | 1ULL | ((prot & 2) ? 2ULL : 0ULL);
    __asm__ volatile("invlpg (%0)"::"r"(pg):"memory");
   }
   f->rax = 0; return;
  }
  case 26: lx_shm_flush_range(pr, f->rdi, f->rsi); f->rax = 0; return;   /* msync: o90 - flush registered MAP_SHARED ranges (was accept-only; Go's linker relies on the write-back) */
  case 11: {                                 /* munmap: A-9 - release lazy reservations so their slots recycle (materialized pages stay mapped; bookkeeping only) */
   if((f->rdi & 0xFFFULL) || !f->rsi || (f->rsi + 4095) < f->rsi || (f->rdi + ((f->rsi + 4095) & ~0xFFFULL)) < f->rdi){ f->rax = (u64)-22; return; }   /* o104hunt: munmap03 - unaligned addr, zero length and wrapping lengths are EINVAL; the address used to be silently aligned (unmapping the wrong range and reporting success) and the rest collapsed to ENOMEM */
   u64 ua = f->rdi & ~0xFFFULL, ul = (f->rsi + 4095) & ~0xFFFULL;
   { bool any = false; for(u64 pg = ua; pg < ua + ul && !any; pg += 4096){ for(int i = 0; i < pr->lx_nvma && !any; i++) if(pg >= pr->lx_vma_va[i] && pg < pr->lx_vma_va[i] + pr->lx_vma_len[i]) any = true; for(int i = 0; i < pr->lx_nrsv && !any; i++) if(pg >= pr->lx_rsv_va[i] && pg < pr->lx_rsv_va[i] + pr->lx_rsv_len[i]) any = true; for(int i = 0; i < pr->lx_nshm && !any; i++) if(pg >= pr->lx_shm_va[i] && pg < pr->lx_shm_va[i] + pr->lx_shm_len[i]) any = true; if(!any){ u64* pte = lx_pte_of(pr, pg); if(pte && ((*pte & 1ULL) || (*pte & 0x200ULL))) any = true; } } if(!any){ f->rax = (u64)-12; return; } }   /* o104: a range with no mapped page at all is ENOMEM on Linux (munmap04). Coverage counts VMAs, lazy reservations AND shared records - the 64-entry VMA table fills up in real programs (Go!) and an rsv-only arena range must still munmap fine; returning ENOMEM there makes Go's runtime deliberately crash on address 0xF1 (its syscall-failure marker), which is how this was found. */
   lx_shm_flush_range(pr, ua, ul);   /* o90: shared mappings reach the file before their frames are freed below */
   for(int i = 0; i < pr->lx_nshm;){ u64 rva = pr->lx_shm_va[i], rlen = pr->lx_shm_len[i]; if(rva >= ua && rva + rlen <= ua + ul){ vfs_unpin(pr->lx_shm_vfd[i]); pr->lx_nshm--; pr->lx_shm_va[i] = pr->lx_shm_va[pr->lx_nshm]; pr->lx_shm_len[i] = pr->lx_shm_len[pr->lx_nshm]; pr->lx_shm_vfd[i] = pr->lx_shm_vfd[pr->lx_nshm]; pr->lx_shm_off[i] = pr->lx_shm_off[pr->lx_nshm]; continue; } i++; }   /* drop fully-unmapped records so a recycled vfd never receives a stale flush */
   for(int i = 0; i < pr->lx_nrsv;){
    u64 va = pr->lx_rsv_va[i], vl = pr->lx_rsv_len[i];
    if(va >= ua && va + vl <= ua + ul){ pr->lx_nrsv--; pr->lx_rsv_va[i] = pr->lx_rsv_va[pr->lx_nrsv]; pr->lx_rsv_len[i] = pr->lx_rsv_len[pr->lx_nrsv]; pr->lx_rsv_prot[i] = pr->lx_rsv_prot[pr->lx_nrsv]; continue; }
    if(va < ua && va + vl > ua && va + vl <= ua + ul){ pr->lx_rsv_len[i] = ua - va; i++; continue; }
    if(va >= ua && va < ua + ul && va + vl > ua + ul){ pr->lx_rsv_len[i] = (va + vl) - (ua + ul); pr->lx_rsv_va[i] = ua + ul; i++; continue; }
    i++;
   }
   /* o90: previously munmap never touched eager pages, so every
      mmap/munmap cycle leaked a frame-registry slot. A long-lived
      Go build process (goroutine stack growth, heap arena
      recycling) exhausted the 16384 slots mid-build and every later
      frame allocation failed ("frame registry full", then silence).
      Free only frames registered to this process; identity
      placeholder PTEs in the low band (never materialized through
      map_user) are not in the registry and are left alone. */
   for(u64 pg = ua; pg < ua + ul; pg += 4096){
    { u64* mp = lx_pte_of(pr, pg);   /* o135: marker-encoded PROT_NONE pages are non-present, so proc_va_ptr below skips them and their frames leaked until exit (and the stale PTE made a second munmap wrongly succeed). Reclaim here, mirroring the present-page branch. */
      if(mp && (*mp & 0x200ULL) && !(*mp & 1ULL)){
       u64 phys = *mp & ~0xFFFULL;
       bool found = false;
       for(u32 i = 0; i < pr->nframes; i++) if(pr->frames[i] == phys){ pr->nframes--; pr->frames[i] = pr->frames[pr->nframes]; found = true; break; }
       if(found){ lx_unmap_page(pr, pg); pmm_free_frames(phys, 1); pr->fr_freed++; __asm__ volatile("invlpg (%0)"::"r"(pg):"memory"); }
       else { bool inshr = false; for(int i = 0; i < pr->lx_nmshm; i++) if(pg >= pr->lx_mshm_va[i] && pg < pr->lx_mshm_len[i]){ inshr = true; break; } if(inshr){ lx_unmap_page(pr, pg); __asm__ volatile("invlpg (%0)"::"r"(pg):"memory"); } }   /* memfd-shared frame belongs to the slot: unmap only, never free */
       continue;
      } }
    u8* ptr = proc_va_ptr(pr, pg);
    if(!ptr) continue;
    u64 phys = (u64)(uptr)ptr & ~0xFFFULL;
    bool found = false;
    for(u32 i = 0; i < pr->nframes; i++) if(pr->frames[i] == phys){ pr->nframes--; pr->frames[i] = pr->frames[pr->nframes]; found = true; break; }
    if(found){ lx_unmap_page(pr, pg); pmm_free_frames(phys, 1); pr->fr_freed++; __asm__ volatile("invlpg (%0)"::"r"(pg):"memory"); }
    else { bool inshr = false; for(int i = 0; i < pr->lx_nmshm; i++) if(pg >= pr->lx_mshm_va[i] && pg < pr->lx_mshm_va[i] + pr->lx_mshm_len[i]){ inshr = true; break; } if(inshr){ lx_unmap_page(pr, pg); __asm__ volatile("invlpg (%0)"::"r"(pg):"memory"); } }   /* o107: a shared-memfd page is unmapped but NEVER freed - the frame belongs to the memfd slot, other mappers keep it */
   }
   for(int i = 0; i < pr->lx_nmshm;){ u64 rva = pr->lx_mshm_va[i], rlen = pr->lx_mshm_len[i]; if(rva >= ua && rva + rlen <= ua + ul){ pr->lx_nmshm--; pr->lx_mshm_va[i] = pr->lx_mshm_va[pr->lx_nmshm]; pr->lx_mshm_len[i] = pr->lx_mshm_len[pr->lx_nmshm]; pr->lx_mshm_slot[i] = pr->lx_mshm_slot[pr->lx_nmshm]; pr->lx_mshm_off[i] = pr->lx_mshm_off[pr->lx_nmshm]; continue; } i++; }   /* o107: record hygiene for memfd shared mappings (after the frame loop, which still needs the records) */
   for(int i = 0; i < pr->lx_nvma;){   /* o104: VMA bookkeeping follows the unmap (full remove / edge trims; interior holes keep the entry - documented approximation) */
    u64 va = pr->lx_vma_va[i], vl = pr->lx_vma_len[i];
    if(va >= ua && va + vl <= ua + ul){ pr->lx_nvma--; pr->lx_vma_va[i] = pr->lx_vma_va[pr->lx_nvma]; pr->lx_vma_len[i] = pr->lx_vma_len[pr->lx_nvma]; pr->lx_vma_maxp[i] = pr->lx_vma_maxp[pr->lx_nvma]; pr->lx_vma_shr[i] = pr->lx_vma_shr[pr->lx_nvma]; continue; }
    if(va < ua && va + vl > ua && va + vl <= ua + ul){ pr->lx_vma_len[i] = ua - va; i++; continue; }
    if(va >= ua && va < ua + ul && va + vl > ua + ul){ pr->lx_vma_len[i] = (va + vl) - (ua + ul); pr->lx_vma_va[i] = ua + ul; i++; continue; }
    i++;
   }
   lx_va_free(pr, ua, ul);   /* o108: the unmapped range goes back to the free list for reuse */
   f->rax = 0; return;
  }
  case 25: {                                 /* mremap(old, oldsz, newsz, flags, newaddr) — A-8 stage 2 */
   /* The bionic linker's CFI ShadowWrite commits an edited shadow
      page with mremap(temp, n, n, MAYMOVE|FIXED, shadow_va): the
      temp page's frame must land on the target VA and the source
      mapping must go away. Frames are MOVED (never copied), so the
      frame registry stays valid; a frame displaced at the target
      leaks until exit, like mmap MAP_FIXED overwrites here. */
   u64 old = f->rdi & ~0xFFFULL, osz = (f->rsi + 4095) & ~0xFFFULL, nsz = (f->rdx + 4095) & ~0xFFFULL;
   u32 fl = (u32)f->r10; u64 dst = f->r8 & ~0xFFFULL;
   if(!old || !osz || !nsz || !lx_range_ok(pr, old, osz)){ f->rax = (u64)-14; return; }
   if(!(fl & 2)){                             /* no MREMAP_FIXED */
    if(nsz <= osz){ f->rax = old; return; }
    if(!(fl & 1)){ f->rax = (u64)-12; return; }
    dst = lx_va_alloc(pr, nsz);               /* grow-by-move: fresh region (o108: recycled range or bump) */
    if(!dst){ f->rax = (u64)-12; return; }
   }
   if(fl & 2){ if(!dst){ f->rax = (u64)-22; return; } }
   else if(dst == old){ f->rax = old; return; }
   if(!lx_range_ok(pr, dst, nsz)){ f->rax = (u64)-12; return; }
   u64 move = osz < nsz ? osz : nsz;
   bool disjoint = (dst + move <= old) || (old + move <= dst);
   if(!disjoint && dst != old){
    /* overlapping move (not the linker pattern): stage via frames table */
    if(move > 4096ULL * 4096){ f->rax = (u64)-12; return; }
    u64* tmp = (u64*)kmalloc(move / 4096 * 8); if(!tmp){ f->rax = (u64)-12; return; }
    for(u64 i = 0; i < move / 4096; i++){ tmp[i] = lx_page_phys(pr, old + i * 4096, true); if(!tmp[i]){ kfree(tmp); f->rax = (u64)-14; return; } }
    for(u64 i = 0; i < move / 4096; i++) map_user(pr, dst + i * 4096, tmp[i]);
    for(u64 i = 0; i < osz / 4096; i++) lx_unmap_page(pr, old + i * 4096);
    kfree(tmp);
   } else {
    for(u64 i = 0; i < move / 4096; i++){
     u64 phys = lx_page_phys(pr, old + i * 4096, true);
     if(!phys){ f->rax = (u64)-14; return; }
     if(!map_user(pr, dst + i * 4096, phys)){ f->rax = (u64)-12; return; }
     lx_unmap_page(pr, old + i * 4096);
    }
    for(u64 i = move / 4096; i < osz / 4096; i++) lx_unmap_page(pr, old + i * 4096);
   }
   /* growth tail (grow-by-move only): fresh zero pages */
   for(u64 i = move / 4096; i < nsz / 4096; i++){
    u64 phys = proc_new_frame(pr); if(!phys){ f->rax = (u64)-12; return; }
    if(!map_user(pr, dst + i * 4096, phys)){ f->rax = (u64)-12; return; }
   }
   if(fl & 2) lx_va_carve(pr, dst, nsz);   /* o108: FIXED target punched out of the free list; lx_va_alloc already accounted the move case */
   if(dst != old) lx_va_free(pr, old, osz);   /* o108: the vacated source range is reusable */
   f->rax = dst; return;
  }
  case 12: {                                 /* brk (real growth, 8 MiB cap) */
   u64 want = f->rdi;
   if(!want){ f->rax = pr->lx_brk_cur; return; }
   if(want < pr->lx_brk || want > pr->lx_brk_cap){ f->rax = pr->lx_brk_cur; return; }
   u64 from = (pr->lx_brk_cur + 4095) & ~0xFFFULL;
   u64 to = (want + 4095) & ~0xFFFULL;
   for(u64 va = from; va < to; va += 4096){
    u64 phys = proc_new_frame(pr);
    if(!phys){ f->rax = pr->lx_brk_cur; return; }
    if(!map_user(pr, va, phys)){ f->rax = pr->lx_brk_cur; return; }
   }
   pr->lx_brk_cur = want;
   f->rax = want; return;
  }
  case 16: {                                 /* ioctl */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH - was ENOTTY from the device handlers (open13) */
   if(pr->ep[fd].kind == EP_BINDER){ f->rax = (u64)lx_binder_ioctl(pr, (u32)f->rsi, f->rdx); return; }   /* A-8 */
   if(pr->ep[fd].kind == EP_MEMFD && (f->rsi == 0xA100 || f->rsi == 0xA101 || f->rsi == 0xA102)){   /* o110: pixel PRESENT / REFRESH on a memfd; P6b step 4: SEAT_POLL */
    ep_t* e = &pr->ep[fd];
    if(e->vfd < 0 || e->vfd >= 8 || !lx_mfds[e->vfd].inuse){ f->rax = (u64)-9; return; }
    lxmfd_t* m = &lx_mfds[e->vfd];
    if(f->rsi == 0xA102){   /* SEAT_POLL: arg (80B) = {u32 px, py, buttons, nkeys; 16 x {u16 code, u8 mods, u8 pressed}}; returns nkeys */
     if(!wm_gui_owned(pr->tid, pr->lx_pres_win) || pr->lx_pres_mfd != e->vfd){ f->rax = (u64)-22; return; }
     if(!lx_range_ok(pr, f->rdx, 80)){ f->rax = (u64)-14; return; }
     if(lx_buf_denied(pr, f->rdx, 80, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     u8* s = (u8*)(uptr)f->rdx;
     virtio_input_poll();   /* o138: same rule as mouse_poll above —
        the shell pump is parked inside lxrun, so the seat consumer
        must drain virtio-input events itself; otherwise the event
        queue fills and QEMU drops later batches (o138 first run:
        the GHELLO button click never arrived). */
     ehci_intr_poll();      /* o139: same rule for EHCI interrupt reports */
     uhci_intr_poll();      /* o140: same rule for UHCI interrupt reports */
     uhci_bulk_poll();      /* o141: same rule for FTDI bulk IN */
     mouse_poll();   /* P6b step 4: apply pending motion at read time. The
        usual pump (shell thread) parks inside the kernel shell's
        synchronous lxrun wait for the whole lifetime of a program
        launched from that shell, so a seat consumer must not depend
        on it; IRQ accumulation is always live. */
     wm_poll();   /* WM batch: mouse_poll only moves the cursor - the
        press edges that drive wm_press (title-bar hit test, close
        box, drag) are consumed solely by wm_poll, which otherwise
        runs only on the parked shell thread. A seat app polling at
        any rate therefore starved its own window controls (L1
        observation: close box unreachable while the app polls).
        Pump the WM dispatch here too, same self-pump rule as
        gui_event_wait's input_dev_gui_pump. A press on this
        window's close box closes it inside wm_poll; this poll
        still completes normally and the NEXT poll reports EINVAL
        (WINDOW-GONE), exactly like `gui close`. */
     *(u32*)(s + 0) = (u32)mouse_x();
     *(u32*)(s + 4) = (u32)mouse_y();
     *(u32*)(s + 8) = (u32)mouse_buttons();
     seat_key_t ev[16];
     int n = input_dev_seat_drain(pr->tid, ev, 16);
     *(u32*)(s + 12) = (u32)n;
     for(int i = 0; i < 16; i++){ u8* q = s + 16 + i * 4; if(i < n){ *(u16*)(q + 0) = ev[i].code; q[2] = ev[i].mods; q[3] = ev[i].pressed; } else *(u32*)q = 0; }
     f->rax = (u64)n; return;
    }
    if(f->rsi == 0xA101){   /* REFRESH: re-copy the bound memfd into the existing canvas */
     if(!wm_gui_owned(pr->tid, pr->lx_pres_win) || pr->lx_pres_mfd != e->vfd){ f->rax = (u64)-22; return; }
     int cw = 0, ch = 0; u32* cv = wm_gui_canvas(pr->lx_pres_win, &cw, &ch);
     if(!cv){ f->rax = (u64)-22; return; }
     for(int row = 0; row < ch; row++) mfd_read_at(m, (u64)row * (u64)pr->lx_pres_stride, (u8*)(cv + (u64)row * (u64)cw), (u64)cw * 4);
     wm_gui_canvas_show(pr->lx_pres_win);
     f->rax = 0; return;
    }
    /* PRESENT: arg (64B) = {u32 w, h, stride, fmt, x, y; char title[28]}; fmt 1 = XRGB8888 (0x00RRGGBB words) */
    if(!lx_range_ok(pr, f->rdx, 64)){ f->rax = (u64)-14; return; }
     if(lx_buf_denied(pr, f->rdx, 64, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u8* a = (u8*)(uptr)f->rdx;
    u32 w = *(u32*)(a + 0), h = *(u32*)(a + 4), stride = *(u32*)(a + 8), fmt = *(u32*)(a + 12);
    int px = (int)*(u32*)(a + 16), py = (int)*(u32*)(a + 20);
    if(fmt != 1 || w < 16 || w > 1024 || h < 16 || h > 768 || stride < w * 4 || stride > 16384 || (u64)stride * (u64)h > m->size){ f->rax = (u64)-22; return; }
    char title[28]; for(int i = 0; i < 27; i++){ u8 c = a[24 + i]; title[i] = (c >= 32 && c < 127) ? (char)c : 0; } title[27] = 0;
    if(wm_gui_owned(pr->tid, pr->lx_pres_win)) wm_gui_close(pr->tid, pr->lx_pres_win);   /* one surface per process: replace the old one */
    int hd = wm_gui_open(pr->tid, title, px, py, (int)w, (int)h + 24);
    if(hd < 0){ f->rax = (u64)-24; return; }
    if(!wm_gui_canvas_set(hd, (int)w, (int)h)){ wm_gui_close(pr->tid, hd); f->rax = (u64)-12; return; }
    int cw = 0, ch = 0; u32* cv = wm_gui_canvas(hd, &cw, &ch);
    for(u32 row = 0; row < h; row++) mfd_read_at(m, (u64)row * (u64)stride, (u8*)(cv + (u64)row * (u64)cw), (u64)cw * 4);
    pr->lx_pres_win = hd; pr->lx_pres_mfd = e->vfd; pr->lx_pres_stride = stride;
    input_dev_seat_register(pr->tid);   /* P6b step 4: seat queue live from the moment the window exists */
    wm_gui_canvas_show(hd);
    serial_text("[LX] present win="); serial_hex32((u32)hd); serial_text(" w="); serial_hex32(w); serial_text(" h="); serial_hex32(h); serial_text("\r\n");
    f->rax = (u64)hd; return;
   }
   if(pr->ep[fd].kind == EP_PTYM || pr->ep[fd].kind == EP_PTYS){   /* o123: pty ioctls - termios/winsize live in the slot, shared by both ends */
    ep_t* e = &pr->ep[fd]; lxpty_t* P = &lx_ptys[e->vfd];
    u32 rq = (u32)f->rsi;
    if(rq == 0x80045430){                                     /* TIOCGPTN */
     if(e->kind != EP_PTYM){ f->rax = (u64)-25; return; }
     if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }
     if(lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     *(u32*)(uptr)f->rdx = (u32)e->vfd; f->rax = 0; return;
    }
    if(rq == 0x40045431){                                     /* TIOCSPTLCK */
     if(e->kind != EP_PTYM){ f->rax = (u64)-25; return; }
     if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }
     if(lx_buf_denied(pr, f->rdx, 4, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     P->unlocked = (*(int*)(uptr)f->rdx == 0); f->rax = 0; return;
    }
    if(rq == 0x5401){                                         /* TCGETS on a pty: slot blob or the cooked default */
     if(!lx_range_ok(pr, f->rdx, 36) || lx_buf_denied(pr, f->rdx, 36, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     u8* t = (u8*)(uptr)f->rdx;
     if(P->termios_set){ for(int i = 0; i < 36; i++) t[i] = P->termios[i]; }
     else {
      for(int i = 0; i < 36; i++) t[i] = 0;
      *(u32*)(t + 0) = 0x0502; *(u32*)(t + 4) = 0x0005; *(u32*)(t + 8) = 0x08B0; *(u32*)(t + 12) = 0x001B;
      t[17 + 0] = 3; t[17 + 1] = 0x1C; t[17 + 2] = 0x7F; t[17 + 3] = 0x15; t[17 + 4] = 4; t[17 + 6] = 1; t[17 + 8] = 0x11; t[17 + 9] = 0x13; t[17 + 10] = 0x1A;
     }
     f->rax = 0; return;
    }
    if(rq == 0x5402 || rq == 0x5403 || rq == 0x5404){         /* TCSETS[W/F] on a pty */
     if(!lx_range_ok(pr, f->rdx, 36) || lx_buf_denied(pr, f->rdx, 36, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     u8* t = (u8*)(uptr)f->rdx; for(int i = 0; i < 36; i++) P->termios[i] = t[i];
     P->termios_set = true; f->rax = 0; return;
    }
    if(rq == 0x5413){                                         /* TIOCGWINSZ on a pty */
     if(!lx_range_ok(pr, f->rdx, 8)){ f->rax = (u64)-14; return; }
     if(lx_buf_denied(pr, f->rdx, 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u16* ws = (u16*)(uptr)f->rdx; ws[0] = P->ws_row ? P->ws_row : 24; ws[1] = P->ws_col ? P->ws_col : 80; ws[2] = 0; ws[3] = 0;
     f->rax = 0; return;
    }
    if(rq == 0x5414){                                         /* TIOCSWINSZ on a pty */
     if(!lx_range_ok(pr, f->rdx, 8)){ f->rax = (u64)-14; return; }
     if(lx_buf_denied(pr, f->rdx, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u16* ws = (u16*)(uptr)f->rdx; P->ws_row = ws[0]; P->ws_col = ws[1];
     f->rax = 0; return;
    }
    if(rq == 0x540E){ f->rax = 0; return; }                   /* TIOCSCTTY: accept - the slave is a tty for isatty purposes; fg-group signalling is not modelled on ptys in v1 */
    if(rq == 0x540F){                                         /* TIOCGPGRP on a pty */
     if(!lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     *(int*)(uptr)f->rdx = pr->lx_pgid; f->rax = 0; return;
    }
    f->rax = (u64)-25; return;
   }
   if(f->rsi == 0x5401){                                       /* TCGETS */
    ep_t* e = &pr->ep[fd];
    if(e->kind != EP_KBD && e->kind != EP_TTY){ f->rax = (u64)-25; return; }
    if(!lx_range_ok(pr, f->rdx, 36) || lx_buf_denied(pr, f->rdx, 36, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    if(pr->lx_termios_set){ u8* t = (u8*)(uptr)f->rdx; for(int i = 0; i < 36; i++) t[i] = pr->lx_termios[i]; f->rax = 0; return; }   /* o121: read back what TCSETS set */
    /* A-3: stdin/stdout ARE ttys now. asm-generic kernel termios:
       cooked mode, echo, signals; bionic converts this form itself. */
    u8* t = (u8*)(uptr)f->rdx;
    for(int i = 0; i < 36; i++) t[i] = 0;
    *(u32*)(t + 0) = 0x0502;        /* c_iflag: BRKINT|ICRNL|IXON */
    *(u32*)(t + 4) = 0x0005;        /* c_oflag: OPOST|ONLCR */
    *(u32*)(t + 8) = 0x08B0;        /* c_cflag: CS8|CREAD|HUPCL */
    *(u32*)(t + 12) = 0x001B;       /* c_lflag: ISIG|ICANON|ECHO|ECHOE */
    t[17 + 0] = 3;                  /* VINTR ^C */
    t[17 + 1] = 0x1C;               /* VQUIT */
    t[17 + 2] = 0x7F;               /* VERASE */
    t[17 + 3] = 0x15;               /* VKILL */
    t[17 + 4] = 4;                  /* VEOF ^D */
    t[17 + 6] = 1;                  /* VMIN */
    t[17 + 8] = 0x11;               /* VSTART */
    t[17 + 9] = 0x13;               /* VSTOP */
    t[17 + 10] = 0x1A;              /* VSUSP */
    f->rax = 0; return;
   }
   if(f->rsi == 0x5402 || f->rsi == 0x5403 || f->rsi == 0x5404){   /* TCSETS[W/F]: o121: store the blob so TCGETS round-trips; line discipline itself is still not modelled (input stays cooked at the keyboard layer) */
    ep_t* e = &pr->ep[fd];
    if(e->kind != EP_KBD && e->kind != EP_TTY){ f->rax = (u64)-25; return; }
    if(!lx_range_ok(pr, f->rdx, 36) || lx_buf_denied(pr, f->rdx, 36, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u8* t = (u8*)(uptr)f->rdx; for(int i = 0; i < 36; i++) pr->lx_termios[i] = t[i];
    pr->lx_termios_set = true;
    f->rax = 0; return;
   }
   if(f->rsi == 0x540F){                                       /* A-4: TIOCGPGRP */
    ep_t* e = &pr->ep[fd];
    if(e->kind != EP_KBD && e->kind != EP_TTY){ f->rax = (u64)-25; return; }
    if(!lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    *(int*)(uptr)f->rdx = pr->lx_pgid; f->rax = 0; return;
   }
   if(f->rsi == 0x5410){                                       /* A-4: TIOCSPGRP: accept */
    ep_t* e = &pr->ep[fd];
    f->rax = (e->kind == EP_KBD || e->kind == EP_TTY) ? 0 : (u64)-25; return;
   }
   if(f->rsi == 0x5421){                                       /* FIONBIO */
    if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rdx, 4, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    pr->ep[fd].nb = (*(int*)(uptr)f->rdx != 0); f->rax = 0; return;
   }
   if(f->rsi == 0x5452){                                       /* o98: FIOASYNC - accept on sockets; nginx sets it on the master/worker channel at spawn and treats failure as fatal. The guest has no SIGIO delivery; the channel is epoll-monitored, so arming async notification is a no-op here. Other kinds keep -25. */
    ep_t* e = &pr->ep[fd];
    f->rax = (e->kind == EP_UNIX || e->kind == EP_SOCK_TCP || e->kind == EP_SOCK_UDP) ? 0 : (u64)-25; return;
   }
   if(f->rsi == 0x541B){                                       /* FIONREAD */
    if(!lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    int av = 0; ep_t* e = &pr->ep[fd];
    if(e->kind == EP_PIPE_R || e->kind == EP_PIPE_W) av = pipes[e->pipe].cnt;   /* o104hunt: FIONREAD on the WRITE end reports the same count (pipe12 asks fds[1]); the write end used to fall through to 0 */
    else if(e->kind == EP_UNIX) av = (e->vfd >= 0 && e->vfd < UPAIR_MAX) ? (int)upairs[e->vfd].cnt[e->pipe & 1] : 0;
    else if(e->kind == EP_UX && e->vfd >= 0 && e->vfd < UX_MAX && uxs[e->vfd].type == 2 && uxs[e->vfd].dcnt > 0) av = uxs[e->vfd].dg[uxs[e->vfd].dh].len;
    else if(e->kind == EP_NL && e->vfd >= 0 && e->vfd < NL_MAX) av = nls[e->vfd].len - nls[e->vfd].off;   /* o94 */
    else if(e->kind == EP_EVENTFD) av = lx_efds[e->vfd].counter ? 8 : 0;
    else if(e->kind == EP_PTYM) av = (int)lx_ptys[e->vfd].s2m.cnt;   /* o123 */
    else if(e->kind == EP_PTYS) av = (int)lx_ptys[e->vfd].m2s.cnt;
    *(int*)(uptr)f->rdx = av; f->rax = 0; return;
   }
   if(f->rsi == 0x5413){                                       /* TIOCGWINSZ: o121: ttys only (was: any fd, hardcoded), size from TIOCSWINSZ state */
    ep_t* e = &pr->ep[fd];
    if(e->kind != EP_KBD && e->kind != EP_TTY){ f->rax = (u64)-25; return; }
    if(!lx_range_ok(pr, f->rdx, 8)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rdx, 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u16* ws = (u16*)(uptr)f->rdx; ws[0] = pr->lx_ws_row ? pr->lx_ws_row : 24; ws[1] = pr->lx_ws_col ? pr->lx_ws_col : 80; ws[2] = 0; ws[3] = 0;
    f->rax = 0; return;
   }
   if(f->rsi == 0x5414){                                       /* o121: TIOCSWINSZ */
    ep_t* e = &pr->ep[fd];
    if(e->kind != EP_KBD && e->kind != EP_TTY){ f->rax = (u64)-25; return; }
    if(!lx_range_ok(pr, f->rdx, 8)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rdx, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u16* ws = (u16*)(uptr)f->rdx; pr->lx_ws_row = ws[0]; pr->lx_ws_col = ws[1];
    f->rax = 0; return;
   }
   if(f->rsi == 0x5411){                                       /* o121: TIOCOUTQ - nothing is ever queued unsent on the console */
    ep_t* e = &pr->ep[fd];
    if(e->kind != EP_KBD && e->kind != EP_TTY){ f->rax = (u64)-25; return; }
    if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    *(int*)(uptr)f->rdx = 0; f->rax = 0; return;
   }
   if(f->rsi == 0x5451 || f->rsi == 0x5450){                   /* o121: FIOCLEX / FIONCLEX - the ep cx flag is the same one exec honors */
    pr->ep[fd].cx = (f->rsi == 0x5451) ? 1 : 0;
    f->rax = 0; return;
   }
   if((u32)f->rsi >= 0x8910 && (u32)f->rsi <= 0x8936){         /* o121: SIOC* interface ioctls - sockets only; two interfaces exist: lo + eth0 with live net-layer values */
    ep_t* e = &pr->ep[fd];
    if(e->kind != EP_SOCK_UDP && e->kind != EP_SOCK_TCP && e->kind != EP_UNIX && e->kind != EP_UX){ f->rax = (u64)-25; return; }
    u32 req = (u32)f->rsi;
    if(req == 0x8912){                                        /* SIOCGIFCONF */
     if(!lx_range_ok(pr, f->rdx, 16) || lx_buf_denied(pr, f->rdx, 16, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     u8* c = (u8*)(uptr)f->rdx;
     int cap = *(int*)(c + 0); u8* bufp = *(u8**)(c + 8);
     int entries = 0;
     if(bufp){
      if(cap < 0 || (cap && !lx_range_ok(pr, (u64)bufp, (u64)cap)) || (cap && lx_buf_denied(pr, (u64)bufp, (u64)cap, true))){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
      u32 ips[2]; ips[0] = 0x7F000001u; ips[1] = net_my_ip();
      const char* nms[2] = { "lo", "eth0" };
      for(int i = 0; i < 2 && (entries + 1) * 40 <= cap; i++){
       u8* r = bufp + (u64)entries * 40;
       for(int k = 0; k < 40; k++) r[k] = 0;
       for(int k = 0; nms[i][k]; k++) r[k] = (u8)nms[i][k];
       *(u16*)(r + 16) = 2;                                   /* AF_INET */
       r[20] = (u8)(ips[i] >> 24); r[21] = (u8)(ips[i] >> 16); r[22] = (u8)(ips[i] >> 8); r[23] = (u8)ips[i];
       entries++;
      }
     }
     *(int*)(c + 0) = entries * 40;
     f->rax = 0; return;
    }
    /* name-based requests share the ifreq head */
    if(!lx_range_ok(pr, f->rdx, 40) || lx_buf_denied(pr, f->rdx, 40, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u8* r = (u8*)(uptr)f->rdx;
    char nm[17]; for(int k = 0; k < 16; k++) nm[k] = (char)r[k]; nm[16] = 0;
    int islo = (nm[0] == 'l' && nm[1] == 'o' && nm[2] == 0);
    int iseth = (nm[0] == 'e' && nm[1] == 't' && nm[2] == 'h' && nm[3] == '0' && nm[4] == 0);
    if(!islo && !iseth){ f->rax = (u64)-19; return; }         /* ENODEV */
    u32 ip = islo ? 0x7F000001u : net_my_ip();
    u32 mask = islo ? 0xFF000000u : net_netmask();
    if(req == 0x8915 || req == 0x8919 || req == 0x891b){      /* ADDR / BRDADDR / NETMASK */
     u32 v = (req == 0x8915) ? ip : (req == 0x891b) ? mask : (ip | ~mask);
     *(u16*)(r + 16) = 2;
     r[20] = (u8)(v >> 24); r[21] = (u8)(v >> 16); r[22] = (u8)(v >> 8); r[23] = (u8)v;
     f->rax = 0; return;
    }
    if(req == 0x8913){ *(u16*)(r + 16) = islo ? (u16)0x49 : (u16)0x1043; f->rax = 0; return; }   /* FLAGS: lo UP|RUNNING|LOOPBACK; eth UP|BROADCAST|RUNNING|MULTICAST */
    if(req == 0x8927){                                        /* HWADDR */
     if(islo){ *(u16*)(r + 16) = 772; for(int k = 0; k < 6; k++) r[18 + k] = 0; }
     else { u8 mac[6]; net_my_mac(mac); *(u16*)(r + 16) = 1; for(int k = 0; k < 6; k++) r[18 + k] = mac[k]; }
     f->rax = 0; return;
    }
    if(req == 0x8921){ *(int*)(r + 16) = islo ? 65536 : 1500; f->rax = 0; return; }   /* MTU */
    if(req == 0x8933){ *(int*)(r + 16) = islo ? 1 : 2; f->rax = 0; return; }          /* INDEX */
    f->rax = (u64)-25; return;
   }
   if(f->rsi == 0x8905){                                       /* o121: SIOCATMARK on TCP - never at an urgent mark */
    ep_t* e = &pr->ep[fd];
    if(e->kind != EP_SOCK_TCP){ f->rax = (u64)-25; return; }
    if(!lx_range_ok(pr, f->rdx, 4)){ f->rax = (u64)-14; return; }
    if(lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    *(int*)(uptr)f->rdx = 0; f->rax = 0; return;
   }
   f->rax = (u64)-25; return;
  }
  case 8: {                                  /* lseek(fd, off, whence) */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   ep_t* e = &pr->ep[fd];
   if(e->kind == EP_VFS){
    vfs_stat_t dst;                              /* P1: directory fds keep their getdents cursor in ep.pipe */
    if(vfs_fstat(e->vfd, &dst) == 0 && dst.is_dir){ if((int)f->rdx == 0){ if((long)f->rsi < 0){ f->rax = (u64)-22; return; } e->pipe = (int)f->rsi; } f->rax = (u64)e->pipe; return; }
    f->rax = (u64)vfs_lseek(e->vfd, (long)f->rsi, (int)f->rdx); return;
   }
   if(e->kind == EP_NULL){ f->rax = 0; return; }
   if(e->kind == EP_MEMFD){
    lxmfd_t* m = &lx_mfds[e->vfd];
    long np = (f->rdx == 0) ? (long)f->rsi : (f->rdx == 1) ? (long)m->pos + (long)f->rsi : (f->rdx == 2) ? (long)m->size + (long)f->rsi : -1;
    if(np < 0){ f->rax = (u64)-22; return; }
    m->pos = (u64)np; f->rax = (u64)np; return;
   }
   if(e->kind == EP_SYNTH){
    char tb[1024]; int tl = synth_is_dir(e->vfd & 0xFF) ? 0 : synth_content(synth_target(pr, e->vfd), e->vfd & 0xFF, tb);
    long np = (f->rdx == 0) ? (long)f->rsi : (f->rdx == 1) ? (long)e->pipe + (long)f->rsi : (long)tl + (long)f->rsi;
    if(np < 0) np = 0; e->pipe = (int)np; f->rax = (u64)np; return;
   }
   f->rax = (u64)-29; return;                 /* ESPIPE: pipes, sockets, binder, tty, eventfd... */
  }
  case 217: {                                /* getdents64(fd, buf, count) - P1: enumerate a vfs directory by index (cursor in ep.pipe); also serves the synthesized /proc/<pid> dir */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   ep_t* e = &pr->ep[fd];
   if(!lx_range_ok(pr, f->rsi, f->rdx)){ f->rax = (u64)-14; return; }
   if(lx_buf_denied(pr, f->rsi, f->rdx, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   u8* out = (u8*)(uptr)f->rsi; u64 cap = f->rdx; u64 done = 0;
   if(e->kind == EP_SYNTH && synth_is_dir(e->vfd & 0xFF)){
    while(e->pipe >= 0){
     char nm[64]; int dtype = 8;
     if(!synth_dir_child(e->vfd & 0xFF, synth_target(pr, e->vfd), e->pipe, nm, &dtype)) break;
     int nl = 0; while(nm[nl]) nl++;
     u64 rl = (19 + (u64)nl + 1 + 7) & ~7ULL;
     if(done + rl > cap){ if(!done){ f->rax = (u64)-22; return; } break; }
     u8* r = out + done;
     *(u64*)(r + 0) = (u64)(1000 + (e->vfd & 0xFF) * 64 + e->pipe); *(u64*)(r + 8) = (u64)(e->pipe + 1); *(u16*)(r + 16) = (u16)rl; r[18] = (u8)dtype;
     for(int i = 0; i <= nl; i++) r[19 + i] = (u8)nm[i];
     e->pipe++; done += rl;
    }
    f->rax = done; return;
   }
   if(e->kind != EP_VFS){ f->rax = (u64)-20; return; }
   vfs_stat_t st;
   if(vfs_fstat(e->vfd, &st) != 0 || !st.is_dir){ f->rax = (u64)-20; return; }
   const char* dpath = vfs_fd_path(e->vfd);
   if(!dpath){ f->rax = (u64)-9; return; }
   if(e->pipe < 0){ f->rax = 0; return; }
   /* o96: single-pass scan (was a per-index vfs_list loop -> O(n^2)
    * path walks; a 630-entry dir never finished in 300s). */
   struct lx_dent_ctx gc; gc.out = out; gc.cap = cap; gc.done = 0; gc.n = 0; gc.ovf = false;
   int ent_pipe = e->pipe;
   vfs_list_scan(dpath, (u32)e->pipe, &gc, lx_dent_emit);
   if(gc.ovf){ f->rax = (u64)-22; return; }
   e->pipe += (int)gc.n;
   f->rax = gc.done; return;
  }
  case 19: case 20: {                        /* readv / writev */
   int fd = (int)f->rdi;
   bool wr = (f->rax == 20);
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].opath){ f->rax = (u64)-9; return; }   /* o104hunt: O_PATH */
   if(f->rdx > 64 || !lx_range_ok(pr, f->rsi, f->rdx * 16) || lx_buf_denied(pr, f->rsi, f->rdx * 16, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   ep_t* e = &pr->ep[fd];
   u64 total = 0;
   const u64* iov = (const u64*)(uptr)f->rsi;
   for(u64 i = 0; i < f->rdx; i++){
    u64 ptr = iov[i * 2], ln = iov[i * 2 + 1];
    if(!ln) continue;
    if(!lx_range_ok(pr, ptr, ln) || lx_buf_denied(pr, ptr, ln, !wr)){ f->rax = total ? total : (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    if(wr){
     if(e->kind == EP_PIPE_W){          /* A-9: writev never handled pipes (bionic's debuggerd pseudothread writes the crash info with writev) - same blocking semantics as scalar write */
      pipe_t* pp = &pipes[e->pipe]; u64 off = 0;
      while(off < ln){
       long r = pipe_write(pp, (const u8*)(uptr)(ptr + off), ln - off);
       if(r == -1){ if(total + off){ f->rax = total + off; return; } lx_raise(pr, 13); f->rax = (u64)-32; return; }
       if(r == -3){
        if(e->nb){ f->rax = (total + off) ? total + off : (u64)-11; return; }
        if(lx_eintr_pending(pr)){ f->rax = (total + off) ? total + off : (u64)-4; return; }
        net_poll(); thread_sleep_ticks(1); continue;
       }
       off += (u64)r;
      }
     }
     else if(e->kind == EP_SOCK_TCP){
      bool ok = net_tcp_conn_send(e->vfd, (const u8*)(uptr)ptr, (u32)ln);
      if(!ok){ f->rax = total ? total : (u64)-32; return; }
     }
     else if(e->kind == EP_PTYM || e->kind == EP_PTYS){ long w = lx_pty_write(pr, e, (const u8*)(uptr)ptr, ln); if(w < 0){ f->rax = total ? total : (u64)w; return; } if((u64)w < ln){ f->rax = total + (u64)w; return; } }   /* o123: stdio writes are writev - musl printf on a pty lands here, not in write */
     else if(e->kind == EP_SYNTH){ long w = lx_synth_write(e, (const u8*)(uptr)ptr, ln); if(w < 0){ f->rax = total ? total : (u64)w; return; } }   /* o128: stdio flush is writev - the missing case was fcntl33's fclose EBADF */
     else if(e->kind == EP_MEMFD){ lxmfd_t* m = &lx_mfds[e->vfd]; long w = mfd_write_at(m, m->pos, (const u8*)(uptr)ptr, ln); if(w < 0){ f->rax = total ? total : (u64)w; return; } m->pos += (u64)w; total += (u64)w; if((u64)w < ln) break; }
     else if(e->kind == EP_TTY) tty_write_proc(pr, (const u8*)(uptr)ptr, ln);
     else if(e->kind == EP_NULL){ /* discard */ }
     else if(e->kind == EP_VFS){ long w = vfs_write(e->vfd, (const void*)(uptr)ptr, ln); if(w < 0){ f->rax = total ? total : (u64)w; return; } }
     else { f->rax = total ? total : (u64)-9; return; }
     total += ln;
    } else {
     if(e->kind == EP_PIPE_R){          /* A-9: readv pipes, scalar parity */
      pipe_t* pp = &pipes[e->pipe]; long r;
      if(e->nb){ r = pipe_read(pp, (u8*)(uptr)ptr, ln); if(r == -3){ f->rax = total ? total : (u64)-11; return; } }
      else { for(;;){ r = pipe_read(pp, (u8*)(uptr)ptr, ln); if(r != -3) break; if(lx_eintr_pending(pr)){ f->rax = total ? total : (u64)-4; return; } net_poll(); thread_sleep_ticks(1); } }
      total += (u64)r; if((u64)r < ln) break;
     }
     else if(e->kind == EP_SOCK_TCP){
      long n = lx_tcp_recv_wait(pr, e, (u8*)(uptr)ptr, (u32)ln, false);   /* o225 */
      if(n < 0){ f->rax = total ? total : (u64)n; return; }
      total += (u64)n; if((u64)n < ln) break;
     }
     else if(e->kind == EP_PTYM || e->kind == EP_PTYS){ long r = lx_pty_read(pr, e, (u8*)(uptr)ptr, ln); if(r < 0){ f->rax = total ? total : (u64)r; return; } total += (u64)r; if((u64)r < ln) break; }   /* o123 */
     else if(e->kind == EP_SYNTH){ long r = synth_read(pr, e, (u8*)(uptr)ptr, ln); total += (u64)r; if((u64)r < ln) break; }
     else if(e->kind == EP_MEMFD){ lxmfd_t* m = &lx_mfds[e->vfd]; long r = mfd_read_at(m, m->pos, (u8*)(uptr)ptr, ln); if(r > 0) m->pos += (u64)r; total += (u64)r; if((u64)r < ln) break; }
     else if(e->kind == EP_NULL){ if(e->vfd == 1){ u8* d = (u8*)(uptr)ptr; for(u64 i = 0; i < ln; i++) d[i] = 0; total += ln; } else break; }
     else if(e->kind == EP_VFS){ long r = vfs_read(e->vfd, (void*)(uptr)ptr, ln); if(r < 0){ f->rax = total ? total : (u64)r; return; } total += (u64)r; if((u64)r < ln) break; }
     else if(e->kind == EP_KBD || (e->kind == EP_TTY && e->owned)){
      long kr = lx_kbd_fill(pr, e, (u8*)(uptr)ptr, ln);   /* A-3/A-4: blocking tty semantics, EINTR-aware */
      if(kr < 0){ f->rax = total ? total : (u64)kr; return; }
      total += (u64)kr; break;
     }
     else { f->rax = total ? total : (u64)-9; return; }
    }
   }
   f->rax = total; return;
  }
  case 5: case 262: {                        /* fstat / newfstatat — O51: path form real */
   int fd; u64 bufva;
   if(f->rax == 262){
    bufva = f->rdx;
    const char* p = (const char*)(uptr)f->rsi;
    bool empty = lx_range_ok(pr, f->rsi, 1) && !lx_buf_denied(pr, f->rsi, 1, false) && *p == 0;   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    if(!empty){                              /* path form — o81: a VFS dirfd now resolves the base (find/tar stat children this way; ignoring dfd made every subdirectory stat ENOENT) */
     char* path = lx_pscratch(pr, 0);
     { int cpr = lx_copy_path(pr, path, f->rsi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o104hunt */
     char* apath = lx_pscratch(pr, 1);
     if((int)f->rdi != -100 && path[0] != '/' && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){ int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
     else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
       if(!lx_range_ok(pr, bufva, 144) || lx_buf_denied(pr, bufva, 144, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
     if(lx_is_self_exe(apath)){ lx_self_exe_stat(pr, bufva); f->rax = 0; return; }
     { u64 pino; if(lx_pty_stat_for_path(apath, &pino)){ lx_fill_statbuf(bufva, 0x21B6u, 0, pino, 1, 0, 0, 0); f->rax = 0; return; } }   /* o123c: /dev/ptmx + /dev/pts/N */
     vfs_stat_t st;
     if(!lx_ancestors_searchable(pr, apath)){ f->rax = (u64)-13; return; }   /* o104hunt: stat03 */
     { int src = ((f->r10 & 0x100) && fs_is_ext2()) ? vfs_stat_nofollow(apath, &st) : vfs_stat(apath, &st); if(src != 0){ f->rax = (u64)(long)src; return; } }   /* o104hunt: propagate walk errno */
     lx_fill_statbuf2(bufva, st.mode, st.size, st.ino, st.nlink, st.atime, st.mtime, st.ctime, st.uid, st.gid);
     f->rax = 0; return;
    }
    fd = (int)f->rdi;                        /* AT_EMPTY_PATH */
   } else { fd = (int)f->rdi; bufva = f->rsi; }
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(!lx_range_ok(pr, bufva, 144) || lx_buf_denied(pr, bufva, 144, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   ep_t* e = &pr->ep[fd];
   if(e->kind == EP_VFS){
    vfs_stat_t st;
    if(vfs_fstat(e->vfd, &st) == 0){ lx_fill_statbuf2(bufva, st.mode, st.size, st.ino, st.nlink, st.atime, st.mtime, st.ctime, st.uid, st.gid); f->rax = 0; return; }
   }
   if(e->kind == EP_SYNTH){ if(synth_is_dir(e->vfd & 0xFF)){ lx_fill_statbuf(bufva, 0x41EDu, 0, (u64)fd + 2, 1, 0, 0, 0); f->rax = 0; return; } char tb[1024]; int tl = synth_content(synth_target(pr, e->vfd), e->vfd & 0xFF, tb); lx_fill_statbuf(bufva, 0x81A4u, (u64)tl, (u64)fd + 2, 1, 0, 0, 0); f->rax = 0; return; }
   if(e->kind == EP_MEMFD){ lx_fill_statbuf(bufva, 0x81A4u, lx_mfds[e->vfd].size, 0x4D0000 + (u64)e->vfd, 1, 0, 0, 0); f->rax = 0; return; }
   if(e->kind == EP_PTYM){ lx_fill_statbuf(bufva, 0x21B6u, 0, LX_PTY_INO_BASE + 0x1000, 1, 0, 0, 0); f->rax = 0; return; }   /* o123c */
   if(e->kind == EP_PTYS){ lx_fill_statbuf(bufva, 0x21B6u, 0, LX_PTY_INO_BASE + (u64)e->vfd, 1, 0, 0, 0); f->rax = 0; return; }   /* o123c */
   lx_fill_statbuf(bufva, lx_ep_stat_mode(e), 0, (u64)fd + 2, 1, 0, 0, 0);
   f->rax = 0; return;
  }
  case 4: case 6: {                          /* stat / lstat(path, buf) — O51 */
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, f->rdi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o104hunt: EFAULT vs ENAMETOOLONG */
   if(!lx_range_ok(pr, f->rsi, 144) || lx_buf_denied(pr, f->rsi, 144, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   char* apath = lx_pscratch(pr, 1); { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   if(lx_is_self_exe(apath)){ lx_self_exe_stat(pr, f->rsi); f->rax = 0; return; }
   if(str_eq(apath, "/dev/null") || str_eq(apath, "/dev/zero")){ lx_fill_statbuf(f->rsi, 0x21B6u, 0, 3, 1, 0, 0, 0); f->rax = 0; return; }
   { u64 pino; if(lx_pty_stat_for_path(apath, &pino)){ lx_fill_statbuf(f->rsi, 0x21B6u, 0, pino, 1, 0, 0, 0); f->rax = 0; return; } }   /* o123c */
   { int ptid = 0; int sid = synth_pid_for_path(apath, &ptid); if(sid >= 0){ proc_t* tp = ptid ? proc_by_tid(ptid) : pr; if(!tp){ f->rax = (u64)-2; return; } if(synth_is_dir(sid)){ lx_fill_statbuf(f->rsi, 0x41EDu, 0, 4, 1, 0, 0, 0); f->rax = 0; return; } if(sid == 25){ char tb[160]; int tl = lx_fd_link_target(tp, synth_fdnum, tb); if(tl < 0){ f->rax = (u64)-2; return; } lx_fill_statbuf(f->rsi, 0xA1FFu, (u64)tl, 4, 1, 0, 0, 0); f->rax = 0; return; }   /* o123b: fd symlink */ char tb[1024]; int tl = synth_content(tp, sid, tb); lx_fill_statbuf(f->rsi, 0x81A4u, (u64)tl, 4, 1, 0, 0, 0); f->rax = 0; return; } }
   if(!lx_ancestors_searchable(pr, apath)){ f->rax = (u64)-13; return; }   /* o104hunt: EACCES from an unsearchable ancestor (stat03) */
   vfs_stat_t st;
   int src = (f->rax == 6 && fs_is_ext2()) ? vfs_stat_nofollow(apath, &st) : vfs_stat(apath, &st);   /* lstat: no final follow */
   if(src != 0){ f->rax = (u64)(long)src; return; }   /* o104hunt: ENOTDIR/ELOOP from the walk, not blanket ENOENT */
   lx_fill_statbuf2(f->rsi, st.mode, st.size, st.ino, st.nlink, st.atime, st.mtime, st.ctime, st.uid, st.gid);
   f->rax = 0; return;
  }
  case 21: case 269: case 439: {             /* access(path, mode) / faccessat(dirfd, path, mode) / faccessat2(dirfd, path, mode, flags) — O51; o90: 439 added; o120perm: the mode argument is now really evaluated (was existence-only - access01) */
   u64 pva = (f->rax == 21) ? f->rdi : f->rsi;
   int amode = (int)((f->rax == 21) ? f->rsi : f->rdx);
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, pva, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228: was lx_copy_str/[128] */
   char* apath = lx_pscratch(pr, 1);
   if((f->rax == 269 || f->rax == 439) && path[0] != '/' && (int)f->rdi != -100 && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){ int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }   /* o81: faccessat dfd; o90: faccessat2 same layout */
   else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   { int ptid = 0; if(str_eq(apath, "/dev/null") || str_eq(apath, "/dev/zero") || synth_pid_for_path(apath, &ptid) >= 0){ f->rax = (ptid && !proc_by_tid(ptid)) ? (u64)-2 : 0; return; } }
   /* o120perm: access() judges with the REAL ids; faccessat(2) does the
    * same unless AT_EACCESS (0x200) selects the effective ids. */
   bool eid = (f->rax != 21) && (f->r10 & 0x200);
   int cuid = eid ? pr->lx_euid : pr->lx_ruid;
   int cgid = eid ? pr->lx_egid : pr->lx_rgid;
   if(!lx_ancestors_searchable_as(pr, apath, cuid, cgid)){ f->rax = (u64)-13; return; }   /* EACCES */
   vfs_stat_t st;
   if(vfs_stat(apath, &st) != 0){ f->rax = (u64)-2; return; }
   if(amode == 0){ f->rax = 0; return; }   /* F_OK */
   if(cuid == 0){   /* root: R_OK/W_OK always granted; X_OK needs a directory or at least one execute bit */
    if((amode & 1) && !st.is_dir && !(st.mode & 0111)){ f->rax = (u64)-13; return; }
    f->rax = 0; return;
   }
   { u32 bits = lx_class_bits_as(&st, cuid, cgid);
     if(((amode & 4) && !(bits & 4)) || ((amode & 2) && !(bits & 2)) || ((amode & 1) && !(bits & 1))){ f->rax = (u64)-13; return; } }
   f->rax = 0;
   return;
  }
  case 193: {                                /* fgetxattr(fd, name, value, size) - o104hunt: no xattr store exists (the default handler's ENOSYS stands for real fds), but an O_PATH fd must EBADF first (open13 got ENOSYS) */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(pr->ep[fd].opath){ f->rax = (u64)-9; return; }
   f->rax = (u64)-38; return;
  }
  case 332: {                                /* statx(dirfd, path, flags, mask, buf) — O51 minimal */
   u64 bufva = f->r8;
   if(!lx_range_ok(pr, bufva, 256) || lx_buf_denied(pr, bufva, 256, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   char* path = lx_pscratch(pr, 0); vfs_stat_t st; bool have = false;   /* o104hunt: big path; o228: PATH_MAX */
   const char* p = (const char*)(uptr)f->rsi;
   if(lx_range_ok(pr, f->rsi, 1) && !lx_buf_denied(pr, f->rsi, 1, false) && *p == 0){   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    int fd = (int)f->rdi;
    if(fd >= 0 && fd <= 1023 && pr->ep[fd].kind == EP_VFS) have = (vfs_fstat(pr->ep[fd].vfd, &st) == 0);
    if(!have){                              /* non-VFS fd: synthetic */
     u8* ub = (u8*)(uptr)bufva; for(int i = 0; i < 256; i++) ub[i] = 0;
     *(u32*)(ub + 0) = 0x7FF; *(u32*)(ub + 4) = 4096; *(u32*)(ub + 28) = (u32)((fd >= 0 && fd <= 1023) ? lx_ep_stat_mode(&pr->ep[fd]) : 0x81A4u);
     if(fd >= 0 && fd <= 1023 && pr->ep[fd].kind == EP_PTYS) *(u64*)(ub + 32) = LX_PTY_INO_BASE + (u64)pr->ep[fd].vfd;   /* o123c */
     if(fd >= 0 && fd <= 1023 && pr->ep[fd].kind == EP_PTYM) *(u64*)(ub + 32) = LX_PTY_INO_BASE + 0x1000;   /* o123c */
     f->rax = 0; return;
    }
   } else {
    { int cpr = lx_copy_path(pr, path, f->rsi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o104hunt */
    char* apath = lx_pscratch(pr, 1);
    if((int)f->rdi != -100 && path[0] != '/' && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){ int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
    else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
    { u64 pino; if(lx_pty_stat_for_path(apath, &pino)){ u8* ub = (u8*)(uptr)bufva; for(int i = 0; i < 256; i++) ub[i] = 0; *(u32*)(ub + 0) = 0x7FF; *(u32*)(ub + 4) = 4096; *(u64*)(ub + 16) = 1; *(u16*)(ub + 28) = 0x21B6u; *(u64*)(ub + 32) = pino; f->rax = 0; return; } }   /* o123c */
    if(!lx_ancestors_searchable(pr, apath)){ f->rax = (u64)-13; return; }   /* o104hunt: stat03 */
    { int src = ((f->rdx & 0x100) && fs_is_ext2()) ? vfs_stat_nofollow(apath, &st) : vfs_stat(apath, &st); if(src != 0){ f->rax = (u64)(long)src; return; } }   /* o104hunt: propagate walk errno */
    have = true;
   }
   if(have){
    u8* ub = (u8*)(uptr)bufva; for(int i = 0; i < 256; i++) ub[i] = 0;
    *(u32*)(ub + 0) = 0x7FF;                 /* mask: basic fields */
    *(u32*)(ub + 4) = 4096;                 /* blksize */
    *(u64*)(ub + 16) = st.nlink ? st.nlink : 1;   /* nlink (real on ext2) */
    *(u32*)(ub + 20) = st.uid; *(u32*)(ub + 24) = st.gid;   /* o104hunt: was hardcoded 1000/1000 */
    *(u16*)(ub + 28) = (u16)st.mode;
    *(u64*)(ub + 32) = st.ino;
    *(u64*)(ub + 40) = st.size;
    *(u64*)(ub + 48) = (st.size + 511) / 512;
    *(u64*)(ub + 56) = 0x7FF;               /* attributes_mask */
    *(u64*)(ub + 64) = st.atime;            /* atime sec (nsec 0) */
    *(u64*)(ub + 96) = st.ctime;            /* ctime sec */
    *(u64*)(ub + 112) = st.mtime;           /* mtime sec */
    f->rax = 0; return;
   }
   f->rax = (u64)-9; return;
  }
  case 39: f->rax = (u64)pr->tid; return;    /* getpid = thread-group id */
  case 186:                                  /* gettid */
   f->rax = (u64)sched_current_tid(); return;
  case 110: f->rax = (u64)(pr->lx_ppid > 0 ? pr->lx_ppid : 1); return;   /* getppid — A-7 */
  case 111: f->rax = (u64)pr->lx_pgid; return;   /* getpgrp — o81 (bash job-control probe) */
  case 102: f->rax = (u64)pr->lx_ruid; return;   /* getuid — o104: real creds (default 0/root, so o82's apt/dpkg behaviour is unchanged until a process drops) */
  case 104: f->rax = (u64)pr->lx_rgid; return;   /* getgid — o104 correction: the o82 table had 104/107 swapped (104=getgid, 107=geteuid per unistd_64.h and musl's wrappers); invisible while both getters hardcoded 0, exposed the moment creds became real */
  case 107: f->rax = (u64)pr->lx_euid; return;   /* geteuid */
  case 108: f->rax = (u64)pr->lx_egid; return;   /* getegid */
  case 105: { int u = (int)f->rdi;               /* setuid */
   if(pr->lx_euid == 0){ pr->lx_ruid = pr->lx_euid = pr->lx_suid = u; }
   else if(u == pr->lx_ruid || u == pr->lx_euid || u == pr->lx_suid) pr->lx_euid = u;
   else { f->rax = (u64)-1; return; }            /* EPERM */
   f->rax = 0; return; }
  case 106: { int g = (int)f->rdi;               /* setgid */
   if(pr->lx_egid == 0){ pr->lx_rgid = pr->lx_egid = pr->lx_sgid = g; }
   else if(g == pr->lx_rgid || g == pr->lx_egid || g == pr->lx_sgid) pr->lx_egid = g;
   else { f->rax = (u64)-1; return; }
   f->rax = 0; return; }
  case 113: { int r = (int)f->rdi, e = (int)f->rsi;   /* setreuid */
   int nr = (r == -1) ? pr->lx_ruid : r, ne = (e == -1) ? pr->lx_euid : e;
   if(pr->lx_euid != 0 && ((r != -1 && nr != pr->lx_ruid && nr != pr->lx_euid && nr != pr->lx_suid) ||
                           (e != -1 && ne != pr->lx_ruid && ne != pr->lx_euid && ne != pr->lx_suid))){ f->rax = (u64)-1; return; }
   bool ssu = (r != -1) || (e != -1 && ne != pr->lx_ruid);   /* saved uid follows the new euid when ruid was set, or euid moved off the old ruid */
   pr->lx_ruid = nr; pr->lx_euid = ne; if(ssu) pr->lx_suid = ne;
   f->rax = 0; return; }
  case 114: { int r = (int)f->rdi, e = (int)f->rsi;   /* setregid */
   int nr = (r == -1) ? pr->lx_rgid : r, ne = (e == -1) ? pr->lx_egid : e;
   if(pr->lx_egid != 0 && ((r != -1 && nr != pr->lx_rgid && nr != pr->lx_egid && nr != pr->lx_sgid) ||
                           (e != -1 && ne != pr->lx_rgid && ne != pr->lx_egid && ne != pr->lx_sgid))){ f->rax = (u64)-1; return; }
   bool ssu = (r != -1) || (e != -1 && ne != pr->lx_rgid);
   pr->lx_rgid = nr; pr->lx_egid = ne; if(ssu) pr->lx_sgid = ne;
   f->rax = 0; return; }
  case 117: { int r = (int)f->rdi, e = (int)f->rsi, s = (int)f->rdx;   /* setresuid */
   if(pr->lx_euid != 0 && ((r != -1 && r != pr->lx_ruid && r != pr->lx_euid && r != pr->lx_suid) ||
                           (e != -1 && e != pr->lx_ruid && e != pr->lx_euid && e != pr->lx_suid) ||
                           (s != -1 && s != pr->lx_ruid && s != pr->lx_euid && s != pr->lx_suid))){ f->rax = (u64)-1; return; }
   if(r != -1) pr->lx_ruid = r; if(e != -1) pr->lx_euid = e; if(s != -1) pr->lx_suid = s;
   f->rax = 0; return; }
  case 119: { int r = (int)f->rdi, e = (int)f->rsi, s = (int)f->rdx;   /* setresgid */
   if(pr->lx_egid != 0 && ((r != -1 && r != pr->lx_rgid && r != pr->lx_egid && r != pr->lx_sgid) ||
                           (e != -1 && e != pr->lx_rgid && e != pr->lx_egid && e != pr->lx_sgid) ||
                           (s != -1 && s != pr->lx_rgid && s != pr->lx_egid && s != pr->lx_sgid))){ f->rax = (u64)-1; return; }
   if(r != -1) pr->lx_rgid = r; if(e != -1) pr->lx_egid = e; if(s != -1) pr->lx_sgid = s;
   f->rax = 0; return; }
  case 118: {                                    /* getresuid */
   if(!lx_range_ok(pr, f->rdi, 4) || !lx_range_ok(pr, f->rsi, 4) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdi, 4, true) || lx_buf_denied(pr, f->rsi, 4, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   *(int*)(uptr)f->rdi = pr->lx_ruid; *(int*)(uptr)f->rsi = pr->lx_euid; *(int*)(uptr)f->rdx = pr->lx_suid; f->rax = 0; return; }
  case 120: {                                    /* getresgid */
   if(!lx_range_ok(pr, f->rdi, 4) || !lx_range_ok(pr, f->rsi, 4) || !lx_range_ok(pr, f->rdx, 4) || lx_buf_denied(pr, f->rdi, 4, true) || lx_buf_denied(pr, f->rsi, 4, true) || lx_buf_denied(pr, f->rdx, 4, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   *(int*)(uptr)f->rdi = pr->lx_rgid; *(int*)(uptr)f->rsi = pr->lx_egid; *(int*)(uptr)f->rdx = pr->lx_sgid; f->rax = 0; return; }
  case 115: f->rax = 0; return;              /* o98: getgroups - single-user system, no supplementary groups */
  case 116: f->rax = 0; return;              /* o98: setgroups - accept; nginx's initgroups needs it, guest has no group model */
  case 157: f->rax = 0; return;              /* prctl: accept */
  case 158: {                                /* arch_prctl */
   if(f->rdi == 0x1002){ lxthr_t* lt = lx_thr_find(sched_current_tid()); if(lt) lt->fs = f->rsi; else pr->lx_fs = f->rsi; lx_set_fs(f->rsi); f->rax = 0; return; }
   if(f->rdi == 0x1003){ if(!lx_range_ok(pr, f->rsi, 8) || lx_buf_denied(pr, f->rsi, 8, true)){ f->rax = (u64)-14; return; } *(u64*)(uptr)f->rsi = pr->lx_fs; f->rax = 0; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   f->rax = (u64)-22; return;                /* GS belongs to the syscall entry */
  }
  case 218: {                                /* set_tid_address */
   lxthr_t* lt = lx_thr_find(sched_current_tid());
   if(lt) lt->ctid = f->rdi; else pr->lx_tid_addr = f->rdi;
   f->rax = (u64)sched_current_tid(); return;
  }
  case 273: f->rax = 0; return;              /* set_robust_list: accept */
  case 24: f->rax = 0; return;               /* sched_yield: no-op at this stage */
  case 109: {                                /* A-4: setpgid(pid, pgid) */
   proc_t* t = f->rdi ? proc_by_tid((int)f->rdi) : pr;
   if(!t || !t->linux){ f->rax = (u64)-3; return; }
   t->lx_pgid = f->rsi ? (int)f->rsi : t->tid; f->rax = 0; return;
  }
  case 112: {                                /* A-4: setsid */
   if(pr->lx_pgid == pr->tid){ f->rax = (u64)-1; return; }
   pr->lx_pgid = pr->tid; pr->lx_sid = pr->tid; f->rax = (u64)pr->lx_pgid; return;
  }
  case 121: {                                /* A-4: getpgid(pid) */
   proc_t* t = f->rdi ? proc_by_tid((int)f->rdi) : pr;
   f->rax = (t && t->linux) ? (u64)t->lx_pgid : (u64)-3; return;
  }
  case 124: {                                /* A-4: getsid(pid) */
   proc_t* t = f->rdi ? proc_by_tid((int)f->rdi) : pr;
   f->rax = (t && t->linux) ? (u64)t->lx_sid : (u64)-3; return;
  }
  case 95: {                                 /* O59: umask */
   u32 old_mask = pr->lx_umask; pr->lx_umask = (u32)f->rdi & 0777; f->rax = old_mask; return;
  }
  case 144: case 148: f->rax = 0; return;     /* O59: sched_setscheduler / sched_setparam */
  case 145: f->rax = 0; return;               /* O59: sched_getscheduler -> SCHED_OTHER */
  case 146: case 147: f->rax = 0; return;     /* O59: sched_get_priority_max/min */
  case 149: {                                /* O59: sched_getparam -> zeroed param */
   if(lx_range_ok(pr, f->rsi, 4) && !lx_buf_denied(pr, f->rsi, 4, true)){ u32* pv = (u32*)(uptr)f->rsi; *pv = 0; f->rax = 0; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   else f->rax = (u64)-14;
   return;
  }
  case 89: case 267: {                       /* O59: readlink / readlinkat: /proc/self/exe */
   u64 pva = (f->rax == 89) ? f->rdi : f->rsi;
   u64 bva = (f->rax == 89) ? f->rsi : f->rdx;
   u64 bsz = (f->rax == 89) ? f->rdx : f->r10;
   if((long)bsz <= 0){ f->rax = (u64)-22; return; }   /* o120: bufsiz<=0 is EINVAL, checked first on Linux */
   { int pc = lx_path_precheck(pr, pva); if(pc){ f->rax = (u64)pc; return; } }   /* o120: ENAMETOOLONG before EFAULT */
   char* path = lx_pscratch(pr, 0);
   { int cpr = lx_copy_path(pr, path, pva, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 (the o120 precheck above still judges EFAULT-vs-ENAMETOOLONG order) */
   if(path[0] == 0 && !(f->rax == 267 && (f->r8 & 0x1000))){ f->rax = (u64)-2; return; }   /* o120: empty path is ENOENT (not AT_EMPTY_PATH) */
   char* apath = lx_pscratch(pr, 1);
   if(f->rax == 267 && path[0] != '/' && (int)f->rdi != -100 && (int)f->rdi >= 0 && (int)f->rdi <= 1023 && pr->ep[(int)f->rdi].kind == EP_VFS){ int rr = lx_at_resolve_big(pr, (int)f->rdi, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }   /* o81: readlinkat dfd */
   else { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
   { int ptid2 = 0; int sid2 = synth_pid_for_path(apath, &ptid2);
     if(sid2 == 25){                          /* o123b: /proc/[self|<pid>]/fd/<n> and /dev/fd/<n>, any fd kind (was: VFS only, self only) */
      proc_t* tp = ptid2 ? proc_by_tid(ptid2) : pr;
      char tb[160]; int tl = tp ? lx_fd_link_target(tp, synth_fdnum, tb) : -1;
      if(tl < 0){ f->rax = (u64)-2; return; }
      if(bsz > 0x7fffffffULL || !lx_range_ok(pr, bva, bsz) || lx_buf_denied(pr, bva, bsz, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
      u32 c = (u32)tl < bsz ? (u32)tl : (u32)bsz;
      u8* dst = (u8*)(uptr)bva; for(u32 i = 0; i < c; i++) dst[i] = (u8)tb[i];
      f->rax = c; return;
     }
     if(sid2 == 24){ f->rax = (u64)-22; return; }   /* readlink on the fd dir itself: EINVAL */
   }
   if(lx_is_self_exe(apath) && pr->lx_path[0]){
    u32 n = 0; while(pr->lx_path[n]) n++;
    if(bsz > 0x7fffffffULL || !lx_range_ok(pr, bva, bsz) || lx_buf_denied(pr, bva, bsz, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u32 c = n < bsz ? n : (u32)bsz;
    u8* dst = (u8*)(uptr)bva; for(u32 i = 0; i < c; i++) dst[i] = (u8)pr->lx_path[i];
    f->rax = c; return;
   }
   { /* o80: general readlink on real symlinks (ext2) */
    char tb[1025]; u32 tn = 0;   /* o228: was [128] - the ext2 target cap is the single-block limit */
    if(!lx_ancestors_searchable(pr, apath)){ f->rax = (u64)-13; return; }   /* o228b: readlink03 EACCES case - the perm step gave stat/open this check but readlink never got it */
    int werr = 0;
    if(!fs_readlink_e(apath, tb, sizeof(tb), &tn, &werr)){ /* o84: Linux says EINVAL for "exists but not a symlink", ENOENT only when missing - glibc realpath() branches on exactly this, and apt's flAbsPath died here returning ENOENT for plain directories */
     vfs_stat_t st2;
     if(werr == 40) f->rax = (u64)-40;   /* o228b: the walk hit the symlink ceiling - ELOOP, not the EINVAL the stat fallback used to fabricate (readlink03) */
     else if(vfs_stat_nofollow(apath, &st2) == 0) f->rax = (u64)-22;
     else if(lx_prefix_notdir(apath)) f->rax = (u64)-20;   /* o120: ENOTDIR when a prefix is a plain file */
     else f->rax = (u64)-2;
     return; }
    if(bsz > 0x7fffffffULL || !lx_range_ok(pr, bva, bsz) || lx_buf_denied(pr, bva, bsz, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
    u32 c = tn < bsz ? tn : (u32)bsz;
    u8* dst = (u8*)(uptr)bva; for(u32 i = 0; i < c; i++) dst[i] = (u8)tb[i];
    f->rax = c; return;
   }
  }
  case 137: case 138: {                     /* O59: statfs / fstatfs (linker probes fs type per library) */
   u64 bufva = f->rsi;
   if(!lx_range_ok(pr, bufva, 120) || lx_buf_denied(pr, bufva, 120, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(f->rax == 138){
    int fd = (int)f->rdi;
    if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   } else {
    char* path = lx_pscratch(pr, 0);
    { int cpr = lx_copy_path(pr, path, f->rdi, LX_PATH_BUF); if(cpr){ f->rax = (u64)(long)cpr; return; } }   /* o228 */
    char* apath = lx_pscratch(pr, 1); { int rr = resolve_into_big(pr, path, apath); if(rr){ f->rax = (u64)(long)rr; return; } }
    vfs_stat_t st;
    if(!lx_is_self_exe(apath) && vfs_stat(apath, &st) != 0){ f->rax = (u64)-2; return; }
   }
   lx_fill_statfs(bufva); f->rax = 0; return;
  }
  case 72: {                                 /* fcntl — O47 GETFL/SETFL; O51 F_DUPFD[_CLOEXEC] real */
   int fd = (int)f->rdi;
   if(fd < 0 || fd > 1023 || !pr->ep[fd].kind){ f->rax = (u64)-9; return; }
   if(f->rsi == 3){ u64 fl2 = 2; if(pr->ep[fd].kind == EP_VFS){ int vf = vfs_fd_flags(pr->ep[fd].vfd); if(vf >= 0) fl2 = (u64)(vf & 0x403); } if(pr->ep[fd].nb) fl2 |= 0x800; if(pr->ep[fd].asy) fl2 |= 0x2000; f->rax = fl2; return; }          /* F_GETFL — o81: real access mode + O_APPEND from the vfs fd (was 0 for every file: an O_RDWR fd claimed O_RDONLY); o104: + O_ASYNC */
   if(f->rsi == 4){ pr->ep[fd].nb = (f->rdx & 0x800) ? 1 : 0; pr->ep[fd].asy = (f->rdx & 0x2000) ? 1 : 0; if(pr->ep[fd].asy && (pr->ep[fd].kind == EP_PIPE_R || pr->ep[fd].kind == EP_PIPE_W)) pipes[pr->ep[fd].pipe].fasync = true; f->rax = 0; return; }  /* F_SETFL — o104: O_ASYNC recorded too */
   if(f->rsi == 0 || f->rsi == 1030){ int nd = lx_dup(pr, fd, (int)f->rdx); if(nd >= 0 && f->rsi == 1030) pr->ep[nd].cx = 1; f->rax = (u64)nd; return; }  /* F_DUPFD / F_DUPFD_CLOEXEC */
   if(f->rsi == 1031){ f->rax = f->rdx ? f->rdx : 4096; return; }          /* F_SETPIPE_SZ — A-9: grant the request (kernel pipes are fixed buffers; bionic's debuggerd pseudothread requires the call to report success at the asked size) */
   if(f->rsi == 1032){ f->rax = 65536; return; }                           /* F_GETPIPE_SZ */
   if(f->rsi == 1034){ f->rax = (pr->ep[fd].kind == EP_MEMFD) ? lx_mfds[pr->ep[fd].vfd].seals : (u64)-22; return; }   /* F_GET_SEALS — P1 */
   if(f->rsi == 1033){                                                      /* F_ADD_SEALS — P1 */
    if(pr->ep[fd].kind != EP_MEMFD){ f->rax = (u64)-22; return; }
    lxmfd_t* m = &lx_mfds[pr->ep[fd].vfd];
    if(!m->sealing || (m->seals & 0x001u)){ f->rax = (u64)-1; return; }      /* EPERM: sealing off or F_SEAL_SEAL set */
    m->seals |= (u32)f->rdx & 0x1Fu;
    f->rax = 0; return;
   }
   if(f->rsi == 1){ f->rax = pr->ep[fd].cx ? 1 : 0; return; }               /* F_GETFD — A-7 */
   if(f->rsi == 2){ pr->ep[fd].cx = (f->rdx & 1) ? 1 : 0; f->rax = 0; return; }  /* F_SETFD — A-7 */
   if(f->rsi == 5 || f->rsi == 6 || f->rsi == 7 || f->rsi == 36 || f->rsi == 37 || f->rsi == 38){ f->rax = (u64)lx_fcntl_lock(pr, fd, (int)f->rsi, f->rdx); return; }   /* o104: POSIX + OFD byte-range locks */
   if(f->rsi == 8){ pr->ep[fd].own = (int)f->rdx; f->rax = 0; return; }       /* F_SETOWN (o104; numbers verified against host headers) */
   if(f->rsi == 9){ f->rax = (u64)pr->ep[fd].own; return; }                    /* F_GETOWN */
   if(f->rsi == 10){ if((long)f->rdx < 0 || f->rdx > 64){ f->rax = (u64)-22; return; } pr->ep[fd].asig = (int)f->rdx; f->rax = 0; return; }   /* F_SETSIG (fcntl31) */
   if(f->rsi == 11){ f->rax = (u64)pr->ep[fd].asig; return; }                  /* F_GETSIG */
   if(f->rsi == 1024 || f->rsi == 1025){ f->rax = (u64)lx_fcntl_lease(pr, fd, (int)f->rsi, (long)f->rdx); return; }   /* F_SETLEASE/F_GETLEASE (fcntl24/25/26/32) */
   if(f->rsi == 15){ if(!lx_range_ok(pr, f->rdx, 8) || lx_buf_denied(pr, f->rdx, 8, false)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ int* oe = (int*)(uptr)f->rdx; if(oe[0] < 0 || oe[0] > 2){ f->rax = (u64)-22; return; } pr->ep[fd].ownt = oe[0]; pr->ep[fd].own = oe[1]; f->rax = 0; return; }   /* F_SETOWN_EX (fcntl31) */
   if(f->rsi == 16){ if(!lx_range_ok(pr, f->rdx, 8) || lx_buf_denied(pr, f->rdx, 8, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */ int* oe = (int*)(uptr)f->rdx; oe[0] = pr->ep[fd].ownt; oe[1] = pr->ep[fd].own; f->rax = 0; return; }   /* F_GETOWN_EX */
   f->rax = (u64)-22; return;   /* o104: unknown fcntl cmd is EINVAL (was silent 0 - fcntl18's invalid-cmd case) */
  }
  case 32: {                                 /* dup(old) — O51 */
   f->rax = (u64)lx_dup(pr, (int)f->rdi, 0); return;
  }
  case 33: case 292: {                       /* dup2(old,new) / dup3(old,new,flags) — O51 */
   int ofd = (int)f->rdi, nfd = (int)f->rsi;
   if(ofd < 0 || ofd > 1023 || !pr->ep[ofd].kind){ f->rax = (u64)-9; return; }
   if(nfd < 0 || nfd > 1023){ f->rax = (u64)-9; return; }
   if(ofd == nfd){ f->rax = (u64)nfd; return; }
   int rc = lx_dup_to(pr, ofd, nfd);
   if(rc >= 0 && f->rax == 292 && (f->rdx & 0x80000)) pr->ep[nfd].cx = 1;   /* dup3 O_CLOEXEC (frame rax still holds nr here) */
   f->rax = (u64)rc; return;
  }
  case 318: {                                /* getrandom: Linux flag semantics over the kernel CSPRNG (rng.c) */
   u32 gfl = (u32)f->rdx;                    /* GRND_RANDOM=1, GRND_NONBLOCK=2, GRND_INSECURE=4 */
   if(gfl & ~0x7u){ f->rax = (u64)-22; return; }            /* EINVAL before any len/buf check (Linux order) */
   if(f->rsi == 0){ f->rax = 0; return; }
   if(!lx_range_ok(pr, f->rdi, f->rsi) || lx_buf_denied(pr, f->rdi, f->rsi, true)){ f->rax = (u64)-14; return; }   /* o129: PROT_NONE result/input buffer must be EFAULT, never a kernel-mode deref */
   if(!rng_ready()){
    if(gfl & 0x4u){ rng_seed_insecure(); }                   /* GRND_INSECURE: best-effort now, never blocks */
    else if(gfl & 0x2u){ f->rax = (u64)-11; return; }        /* GRND_NONBLOCK pre-init: EAGAIN */
    else {                                                   /* blocking: wait out initial seeding */
     while(!rng_ready()){
      if(rng_try_seed()) break;
      if(lx_eintr_pending(pr)){ f->rax = (u64)-4; return; }  /* EINTR */
      thread_sleep_ticks(1);
     }
    }
   }
   { /* serve via a kernel bounce in chunks (GRND_RANDOM shares the
      * same DRBG post-init, per Linux >= 5.6 /dev/random semantics) */
    u8 kb[512]; u8* o = (u8*)(uptr)f->rdi; u64 done = 0;
    while(done < f->rsi){
     u64 chunk = f->rsi - done; if(chunk > sizeof(kb)) chunk = sizeof(kb);
     rng_generate(kb, (u32)chunk);
     for(u64 i = 0; i < chunk; i++) o[done + i] = kb[i];
     done += chunk;
    }
   }
   f->rax = f->rsi; return;
  }
  default:
   if(f->rax == 334){                              /* rseq: claim registration, area stays zeroed (cpu 0) */
   if(!lx_range_ok(pr, f->rdi, 32)){ f->rax = (u64)-14; return; }
   u8* rp = proc_va_ptr(pr, f->rdi); if(!rp){ f->rax = (u64)-14; return; }
   for(int i = 0; i < 32; i++) rp[i] = 0;
   f->rax = 0; return;
  }
  if(f->rax == 302){                              /* prlimit64: report fixed limits, ignore sets (arg4 = r10!) */
   if(f->r10){
    if(!lx_range_ok(pr, f->r10, 16)){ f->rax = (u64)-14; return; }
    u64* ol = (u64*)(uptr)proc_va_ptr(pr, f->r10); if(!ol){ f->rax = (u64)-14; return; }
    if(f->rsi == 3){ ol[0] = 0x800000ULL; ol[1] = 0x800000ULL; }         /* RLIMIT_STACK 8 MiB */
    else if(f->rsi == 7){ ol[0] = 1024; ol[1] = 4096; }                  /* RLIMIT_NOFILE */
    else { ol[0] = ~0ULL; ol[1] = ~0ULL; }
   }
   f->rax = 0; return;
  }
  if(f->rax == 267 || f->rax == 89){                  /* readlinkat / readlink: /proc/self/exe only */
   u64 pathva = (f->rax == 267) ? f->rsi : f->rdi;
   u64 bufva  = (f->rax == 267) ? f->rdx : f->rsi;
   u64 bufsz  = (f->rax == 267) ? f->r10 : f->rdx;   /* arg4 is r10 under the syscall ABI */
   char path[96];
   if(!lx_copy_str(pr, path, pathva, LX_PATH_BUF)){ f->rax = (u64)-14; return; }
   const char* tgt = 0;
   if(path[0]=='/'&&path[1]=='p'&&path[2]=='r'&&path[3]=='o'&&path[4]=='c'&&path[5]=='/'&&path[6]=='s'&&path[7]=='e'&&path[8]=='l'&&path[9]=='f'&&path[10]=='/'&&path[11]=='e'&&path[12]=='x'&&path[13]=='e'&&path[14]==0) tgt = pr->lx_exe;
   if(!tgt){ f->rax = (u64)-2; return; }
   u32 tl = 0; while(tgt[tl]) tl++;
   u64 w = bufsz < tl ? bufsz : tl;
   if(!lx_range_ok(pr, bufva, w)){ f->rax = (u64)-14; return; }
   u8* bp = proc_va_ptr(pr, bufva); if(!bp){ f->rax = (u64)-14; return; }
   for(u64 i = 0; i < w; i++) bp[i] = (u8)tgt[i];
   f->rax = w; return;
  }
 serial_text("[LX] unimplemented syscall "); serial_hex32((u32)f->rax); serial_text("\r\n");
   f->rax = (u64)-38; return;
 }
}

void lx_dispatch(frame* f){
 u32 scnr = (u32)f->rax;
 sched_set_lx_cur_sc(scnr + 1);   /* +1: syscall 0 (read) must not read as "in user mode" */
 { proc_t* epr = proc_by_tid(sched_current_tid()); if(epr && epr->linux) lx_timer_fire(epr); }   /* o96: timer signals become pending before the syscall runs */
 lx_dispatch_inner(f);
 /* A-4: signal delivery at the syscall boundary. The frame is in its
    post-syscall state; a delivered handler returns through
    rt_sigreturn, which restores this exact frame, so the syscall
    result survives the detour. Terminating defaults exit here with
    the shell-conventional 128+sig. */
 proc_t* pr = proc_by_tid(sched_current_tid());
 if(!pr || !pr->linux){ sched_set_lx_cur_sc(0); return; }
 lxthr_t* dlt = lx_cur_thr();
 if(!dlt) goto susp_done;   /* no thread slot (should not happen for lx threads): leave pending */
 lx_sig_unwind_stale(dlt, f->rsp);   /* o134: same abandoned-slot reclaim as the fault path (also keeps the SIGURG nesting rule honest) */
 for(;;){
  u64 d = lx_cur_pend(pr, dlt) & ~dlt->sigmask;
  if(dlt->sigsp > 0) d &= ~(1ULL << 22);   /* o90: same SIGURG rule as lx_eintr_pending - never nest the preempt signal into a thread already running a handler; it stays pending for a sp==0 thread */
  if(!d) goto susp_done;
  int sig = 1; while(sig <= 64 && !(d & (1ULL << (sig - 1)))) sig++;
  if(sig > 64) goto susp_done;
  u64 bit = 1ULL << (sig - 1);
  u64 h = (sig == 9) ? 0 : pr->lx_sighand[sig];          /* SIGKILL is uncatchable */
  if(h == 1){ lx_pend_clear(pr, dlt, bit); continue; }         /* SIG_IGN */
  if(h == 0){
   lx_pend_clear(pr, dlt, bit);
   if(lx_sig_default_term(sig)){
    for(int i = 0; i < LX_THR_MAX; i++) if(lx_thrs[i].used && lx_thrs[i].pr == pr){ if(lx_thrs[i].ctid && lx_range_ok(pr, lx_thrs[i].ctid, 4)) *(volatile u32*)(uptr)lx_thrs[i].ctid = 0; sched_kill(lx_thrs[i].tid, sig); }   /* o90: fatal signal kills the whole process (like exit_group); killing only the current thread left workers alive and wait4 spinning to its 50-min cap */
    lx_child_exited(pr, sig | (lx_sig_default_core(sig) ? 0x80 : 0)); lx_reparent_children(pr);
    proc_close_all(pr); lx_gs_restore(); sched_exit_frame(f, 128 + sig);   /* never returns */
   }
   continue;                                              /* default action: ignore */
  }
  if(dlt->sigsp >= LX_SIGDEPTH){ lx_pend_clear(pr, dlt, bit); goto susp_done; }
  u64 restorer = pr->lx_sigact_restorer[sig];
  u64 sp = (f->rsp - 640) & ~15ULL;
  /* o96: SA_ONSTACK (Go sets it for SIGURG et al): build the frame on the
     thread's altstack unless already running on it, like Linux. Our old
     "accepted, unused" sigaltstack ran Go's sighandler on the interrupted
     stack - the wedge bisected to the async-preempt interaction. */
  if((pr->lx_sigact_flags[sig] & 0x08000000ULL) && dlt->alt_sp && !(dlt->alt_flags & 2) && dlt->alt_size >= 2048
     && !(f->rsp >= dlt->alt_sp && f->rsp < dlt->alt_sp + dlt->alt_size))
   sp = (dlt->alt_sp + dlt->alt_size - 640) & ~15ULL;
  if(!restorer || !lx_range_ok(pr, sp, 640)) goto susp_done;   /* cannot build the frame; leave pending */
  dlt->sigstk[dlt->sigsp] = *f;
  dlt->sigstk_mask[dlt->sigsp] = dlt->susp_pend ? dlt->susp_saved : dlt->sigmask;
  dlt->sigstk_sp[dlt->sigsp] = sp;
  dlt->susp_pend = false;          /* consumed: rt_sigreturn restores from the frame */
  dlt->sigsp++;
  lx_pend_clear(pr, dlt, bit);
  dlt->sigmask |= pr->lx_sigact_mask[sig] | ((pr->lx_sigact_flags[sig] & 0x4000000ULL) ? 0 : bit);
  u8* si = (u8*)(uptr)sp;
  for(int i = 0; i < 640; i++) si[i] = 0;
  *(int*)(si + 0) = sig;                                  /* si_signo */
  *(int*)(si + 16) = pr->lx_sig_from[sig - 1];            /* o104: si_pid - SA_SIGINFO handlers identify senders by it (kill10's ack protocol collapsed when it was always 0) */
  *(int*)(si + 20) = 0;                                   /* si_uid: everything runs as uid 0 here */
  u64* g = (u64*)(uptr)(sp + 128 + 40);                   /* ucontext mcontext gregs */
  g[0]=f->r8; g[1]=f->r9; g[2]=f->r10; g[3]=f->r11; g[4]=f->r12; g[5]=f->r13; g[6]=f->r14; g[7]=f->r15;
  g[8]=f->rdi; g[9]=f->rsi; g[10]=f->rbp; g[11]=f->rbx; g[12]=f->rdx; g[13]=f->rax; g[14]=f->rcx;
  g[15]=f->rsp; g[16]=f->rip; g[17]=f->rflags;
  f->rsp = sp - 8;
  *(u64*)(uptr)f->rsp = restorer;
  f->rdi = (u64)sig; f->rsi = sp; f->rdx = sp + 128;
  f->rip = h;
  sched_set_lx_cur_sc(0);   /* syscall finished; the handler runs in user mode */
  return;
 }
 susp_done:
 if(dlt && dlt->susp_pend){ dlt->sigmask = dlt->susp_saved; dlt->susp_pend = false; }
 sched_set_lx_cur_sc(0);
}
