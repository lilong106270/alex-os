/* net.c - NIC backends (RTL8139, Intel e1000; O25) + minimal IPv4 stack (see net.h).
   Polling only: the chip's interrupts stay masked; every receive is
   harvested by net_poll(), which the blocking helpers drive in a
   loop with thread_yield() so the rest of the system keeps running. */
#include "net.h"
#include "tls.h"
#include "version.h"
#include "pci.h"
#include "memory.h"
#include "sched.h"
#include "serial.h"
#include "fs.h"      /* o181: /WEBDATA persistence */
#include "sha256.h"  /* o181: file checksum */
#include "sha1.h"    /* o184: Sec-WebSocket-Accept */
#include "b64.h"     /* o184: Sec-WebSocket-Key / Accept */
#include "wsframe.h" /* o184: frame codec */
#include "hpet.h"   /* DIAG o179-gate-hunt: hpet_irq_count() in the watchdogs */
#include "tcprel.h" /* o206: RTO/SACK/OOO pure helpers */
#include "img.h"   /* o209: gzip/deflate inflate (img_gzip_inflate / img_deflate_inflate) */
#include "h2.h"    /* o210: HTTP/2 frame layer (h2_get) */
#include "hsts.h"  /* o213: HSTS storage */
#include "urlutil.h" /* o216: url_reg_domain for SameSite */

/* o184: js_lock/js_unlock live in jsdom.c (browser.c already externs them). */
extern void js_lock(void);
extern void js_unlock(void);
extern const char *browser_cur_url_host(void);   /* o189: WS Origin header */

static inline void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1"::"a"(v),"Nd"(p)); }
static inline void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static inline u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }

static void* kmemcpy(void* d, const void* s, u64 n){ u8* a=d; const u8* b=s; for(u64 i=0;i<n;i++)a[i]=b[i]; return d; }
static void kmemset(void* d, u8 v, u64 n){ u8* a=d; for(u64 i=0;i<n;i++)a[i]=v; }
static int kstrlen(const char* s){ int n=0; while(s[n])n++; return n; }

/* o206: reliability pumps (defined in the TCP section below, driven
 * from net_poll). Forward-declared here because net_poll precedes
 * the TCP section in this file. */
static void tcp_rto_pump(void);
static void tcp_ack_pump(void);

/* o209: HTTP compression caps (defined here so net_https_get, which
   precedes the drain section, can use them). gz_scan_encoding is
   defined with the drain section below. */
#define GZ_MAX_COMPRESSED (8u * 1024u * 1024u)
#define GZ_MAX_DECODED    (32u * 1024u * 1024u)
static int gz_scan_encoding(const char *h, u32 hlen);

/* ---------------- o179: receive-path lock ----------------
 * Type I root cause (o178hunt SS5.3): the receive path had no lock.
 * net_poll() runs on ANY thread (every LX wait loop calls it about
 * every 10 ms, e.g. the SVC sleeper in process.c case 35), while
 * tcp_input_body() appends to the per-slot rxbuf[] and http_drain() /
 * net_tcp_read() consume it; tc_cur is a shared global whose
 * save/restore in net_tcp_input is not atomic against a second
 * thread's demux (a drain mid-read can be retargeted at another
 * slot's buffer); and the static segment buffers (tcp_send seg[],
 * ip_send pkt[], rtl pkt_buf[], net_tcp_input RST seg[]) are shared.
 * One recursive per-THREAD leaf lock serializes all of it: packet
 * intake (net_poll), segment send (tcp_send), IP send (ip_send
 * wrapper), streaming drain (http_drain), raw read (net_tcp_read
 * copy+compact). net_http_get / net_https_get need no lock for their
 * parse: they snapshot tcp_rxlen once, never consume, and hold
 * net_busy so no other consumer can run; appends only extend the
 * buffer past the snapshot.
 * Owner identity is the SCHEDULER THREAD id (sched_current_tid()),
 * NOT the CPU slot: kernel threads migrate between CPUs every
 * quantum (sched.c steal pass, mig_count), and the first version of
 * this lock keyed the owner on smp_cpu_index() -- it deadlocked the
 * gate run on the very first connection (browser thread took the lock
 * on CPU A, slept in the ARP wait inside ip_send, was migrated to
 * CPU B, and spun forever on a lock owned by "CPU A"; gate serial
 * frozen at "[NET] http host ..." with QEMU pegged at 103% for 6
 * minutes; run8 vec passed only because no migration struck its ARP
 * window). A thread keeps its tid across migration, so a
 * thread-keyed owner cannot self-deadlock. Idle contexts return tid
 * -1 and take the plain (non-recursive) path, as in serial.c; they
 * never call net_poll in practice.
 * v3 (2026-11-10): the acquire re-reads the identity on every spin
 * iteration and the release re-reads up to 1000 times. v2 read the
 * identity once per call; a transient misread (tick firing between
 * the RDTSCP and the cur_cpu[] read, thread migrated in between)
 * made the browser thread spin forever on a word its own tid owns
 * (run9 froze at the same first connection, no cpu_index-miss
 * diagnostics). A spin diagnostic prints owner/me/depth/word after
 * 2^24 iterations (max 2 prints) so a future spin is distinguishable
 * from genuine contention.
 * Leaf discipline: while held, no second lock is taken. The only
 * nested call is serial_text (cookie scan inside http_drain), and no
 * path takes serial_lock and then this lock, so the order
 * net_rx -> serial is acyclic. No IRQ handler takes this lock
 * (net_poll is thread-context only), so no IRQ masking is needed;
 * a holder preempted mid-section only delays spinners by a tick.
 * Holders sleep only in the pre-existing ARP wait inside ip_send:
 * with thread-keyed ownership that is deadlock-free (the holder's
 * own nested net_poll processes the reply on whatever CPU it now
 * runs on); it only delays other CPUs' net_poll spinners for the
 * wait, and ARP entries never expire so a miss is unreachable for a
 * live connection after connect.
 * .bss is not zeroed on this boot chain: owner/depth/word carry
 * explicit .data initializers. */
static volatile int net_rx_word = 0;
static volatile int net_rx_owner = -2;   /* owning thread id, -2 = free, -1 = fallback holder */
static int net_rx_depth = 0;
static int net_rx_spin_diag = 0;   /* rate limit for the spin diagnostic below */
/* o200 B9: wedge locator -- set before each blocking-prone step
   inside a net_rx_lock section; the spin diagnostic below prints
   it so a wedged beat's exact location survives in the serial. */
static u32 net_dbg_where;
static void net_rx_lock(void){
    /* v3: re-read the identity on EVERY iteration. sched_current_tid()
       reads cpu_index() then cur_cpu[]; a timer tick between the two
       can migrate this thread, so the read transiently returns
       ANOTHER thread's tid (or -1). v2 read it once and then spun
       forever on a word its own tid owns (run9 deadlock). A misread
       here costs one wasted iteration; the next read is correct and
       the recursion check succeeds. */
    for(u64 spins = 0;; spins++){
        int me = sched_current_tid();
        if(me >= 0 && net_rx_owner == me){ net_rx_depth++; sched_note_netrx_lock(); /* H17-FIX: nest */ return; }
        { /* H17-FIX: acquire + note under cli so no tick can land between
             taking the word and raising the no-preempt count (r2 wedge:
             shell preempted in net_dl_submit before the count was set).
             Interrupts are off only for the acquire + note, never across
             the critical section (the section itself must keep the tick
             flowing for sleeps). */
          u64 nfl; __asm__ volatile("pushfq; popq %0" : "=r"(nfl) :: "memory");
          __asm__ volatile("cli" ::: "memory");
          int got = __sync_lock_test_and_set(&net_rx_word, 1);
          if(got == 0){
              net_rx_owner = me;
              if(me >= 0) net_rx_depth = 1;
              sched_note_netrx_lock();
          }
          __asm__ volatile("pushq %0; popfq" :: "r"(nfl) : "memory");
          if(got == 0) return;
        }
        if((spins & ((1u << 24) - 1)) == 0 && spins != 0 && net_rx_spin_diag < 20){
            net_rx_spin_diag++;
            serial_text("[NETRX] spin owner="); serial_hex32((u32)net_rx_owner);
            serial_text(" me="); serial_hex32((u32)me);
            serial_text(" depth="); serial_hex32((u32)net_rx_depth);
            serial_text(" word="); serial_hex32((u32)net_rx_word);
            serial_text(" tick="); serial_hex32((u32)sched_ticks_count());
            serial_text(" hpet_irq="); serial_hex32(hpet_irq_count());
            serial_text(" where="); serial_hex32(net_dbg_where);
            serial_text("\r\n");
        }
        __asm__ volatile("pause");
    }
}
static void net_rx_unlock(void){
    /* v3: re-read before concluding "unbalanced". A transient misread
       of the identity must not leak the lock (owner != me on a
       one-shot read would skip the release). 1000 re-reads cover any
       transient; a genuinely different thread still returns without
       stealing the lock. */
    for(int i = 0; i < 1000; i++){
        int me = sched_current_tid();
        if(me >= 0 && net_rx_owner == me){
            if(net_rx_depth > 1){ net_rx_depth--; sched_note_netrx_unlock(); /* H17-FIX */ return; }
            net_rx_owner = -2;
            __sync_lock_release(&net_rx_word);
            sched_note_netrx_unlock(); /* H17-FIX: release first, then drop the count (a tick in between sees the count still up and defers, harmless: the word is already free) */
            return;
        }
        if(me < 0 && net_rx_owner == -1){
            net_rx_owner = -2;
            __sync_lock_release(&net_rx_word);
            sched_note_netrx_unlock(); /* H17-FIX */
            return;
        }
        __asm__ volatile("pause");
    }
    /* no match after 1000 re-reads: genuinely unbalanced; do not steal. */
}


#define REG_IDR     0x00
#define REG_TSD0    0x10
#define REG_TSAD0   0x20
#define REG_RBSTART 0x30
#define REG_CR      0x37
#define REG_CAPR    0x38
#define REG_IMR     0x3C
#define REG_RCR     0x44
#define REG_CONFIG1 0x52

static bool present;
static u16 iobase;
static u8 my_mac[6];
static u8* rx_ring;              /* 64 KiB + slack, identity mapped */
static u32 rx_off;
static u8* tx_buf[4];            /* points AT the PMM frames in tx_phys - the NIC DMAs from there */
static u64 tx_phys[4];
static int tx_next;
static bool net_busy;

static u32 my_ip  = NET_IP(10,0,2,15);
static u32 gw_ip  = NET_IP(10,0,2,2);
static u32 dns_ip = NET_IP(10,0,2,3);
static u32 mask_ip = NET_IP(255,255,255,0);

static void put16(u8* p, u16 v){ p[0]=(u8)(v>>8); p[1]=(u8)v; }
static void put32(u8* p, u32 v){ p[0]=(u8)(v>>24); p[1]=(u8)(v>>16); p[2]=(u8)(v>>8); p[3]=(u8)v; }
static u16 get16(const u8* p){ return (u16)((p[0]<<8)|p[1]); }
static u32 get32(const u8* p){ return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3]; }

static u16 ip_checksum(const void* data, u32 len){
    const u8* p = (const u8*)data; u32 sum = 0;
    while(len > 1){ sum += (u16)((p[0] << 8) | p[1]); p += 2; len -= 2; }
    if(len) sum += (u16)(p[0] << 8);
    while(sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)~sum;
}

void net_format_ip(u32 ip, char* out){
    int n = 0;
    for(int part = 3; part >= 0; part--){
        u32 v = (ip >> (part*8)) & 0xFF; char t[3]; int tn = 0;
        if(!v) t[tn++] = '0';
        while(v){ t[tn++] = (char)('0' + v%10); v /= 10; }
        while(tn) out[n++] = t[--tn];
        if(part) out[n++] = '.';
    }
    out[n] = 0;
}
bool net_parse_ip(const char* s, u32* out){
    u32 parts[4] = {0,0,0,0}; int pi = 0, digits = 0;
    for(int i = 0; ; i++){
        char c = s[i];
        if(c >= '0' && c <= '9'){ parts[pi] = parts[pi]*10 + (u32)(c-'0'); if(parts[pi] > 255) return false; digits++; }
        else if(c == '.' && digits){ if(pi >= 3) return false; pi++; digits = 0; }
        else if(c == 0 && pi == 3 && digits){ *out = NET_IP(parts[0],parts[1],parts[2],parts[3]); return true; }
        else return false;
    }
}
u32 net_gateway(void) { return gw_ip; }
u32 net_my_ip(void){ return my_ip; }
u32 net_netmask(void){ return mask_ip; }
void net_my_mac(u8 out[6]){ for(int i = 0; i < 6; i++) out[i] = my_mac[i]; }
static const char *nic_name;   /* O26: Settings/About display */
const char *net_kind(void) { return nic_name ? nic_name : "none"; }
bool net_present(void){ return present; }

/* ---------------- ARP ---------------- */
#define ARP_CACHE_N 8
static struct { u32 ip; u8 mac[6]; bool valid; } arp_cache[ARP_CACHE_N];

static void arp_note(u32 ip, const u8* mac){
    for(int i = 0; i < ARP_CACHE_N; i++)
        if(arp_cache[i].valid && arp_cache[i].ip == ip){ kmemcpy(arp_cache[i].mac, mac, 6); return; }
    for(int i = 0; i < ARP_CACHE_N; i++)
        if(!arp_cache[i].valid){ arp_cache[i].valid = true; arp_cache[i].ip = ip; kmemcpy(arp_cache[i].mac, mac, 6); return; }
    arp_cache[0].ip = ip; kmemcpy(arp_cache[0].mac, mac, 6);
}
static bool arp_lookup(u32 ip, u8* mac){
    for(int i = 0; i < ARP_CACHE_N; i++)
        if(arp_cache[i].valid && arp_cache[i].ip == ip){ kmemcpy(mac, arp_cache[i].mac, 6); return true; }
    return false;
}

/* ---------------- Ethernet TX ---------------- */
/* o179 v4: tx_frame[] is a STACK buffer, not a shared static: eth_send
 * is now called lock-free from arp_resolve as well as under the lock
 * from ip_send_inner_resolved, so a shared frame would race. */
/* NIC backends (O25): the protocol stack is hardware-free; each
   backend provides frame TX plus an RX poll that feeds
   handle_packet(). net_init picks the first supported NIC. */
static bool (*nic_tx)(const u8* frame, u32 len);
static void (*nic_rx_poll)(void);
static bool rtl_tx(const u8* frame, u32 len){
    int d = tx_next; tx_next = (tx_next + 1) & 3;
    kmemcpy(tx_buf[d], frame, len);
    outl(iobase + REG_TSAD0 + 4*d, (u32)tx_phys[d]);
    outl(iobase + REG_TSD0 + 4*d, len);
    for(int spin = 0; spin < 200000; spin++)        /* TOK: transmit OK */
        if(inl(iobase + REG_TSD0 + 4*d) & (1u<<15)) return true;
    return true;                                     /* best effort: upper layers retry what matters */
}
static bool eth_send(const u8* dst, u16 type, const u8* payload, u32 len){
    if(len + 14 > 1514) return false;
    u8 tx_frame[1600];   /* o179 v4: stack-local (see decl note) */
    kmemcpy(tx_frame, dst, 6); kmemcpy(tx_frame + 6, my_mac, 6); put16(tx_frame + 12, type);
    kmemcpy(tx_frame + 14, payload, len);
    u32 total = 14 + len; if(total < 60) total = 60;
    for(u32 i = 14 + len; i < total; i++) tx_frame[i] = 0;
    return nic_tx ? nic_tx(tx_frame, total) : false;
}

/* ---------------- IPv4 TX ---------------- */
static u16 ip_id_counter = 1;
void net_udp_input(u32 src, const u8* body, u32 blen);
void net_tcp_input(u32 src, const u8* body, u32 blen);
/* o222: RX TCP checksum verification lives at the two delivery
 * points (handle_ipv4 / ip_send_inner_resolved loopback), where the
 * true pseudo-header addresses are known; defined after tcp_checksum. */
static bool tcp_rx_cksum_ok(u32 ph_src, u32 ph_dst, const u8* seg, u32 len);
/* o224: RX IP-header and UDP checksum verification, likewise at the
 * delivery point in handle_ipv4; defined after tcp_checksum. */
static bool ip_rx_cksum_ok(const u8* hdr, u32 ihl);
static bool udp_rx_cksum_ok(u32 ph_src, u32 ph_dst, const u8* seg, u32 len);

/* o179 v4 (option B): resolve the hop MAC BEFORE taking net_rx_lock.
 * arp_resolve may sleep (ARP wait, up to 3 s); a spinlock must never be
 * held across a sleep (run10gate/run12gate/run15gate froze exactly
 * there: browser asleep in the wait holding the lock, every other
 * thread spinning on it, HPET ticks stopped). The resolve runs
 * lock-free; the send below only touches the shared pkt[] under the
 * lock and never sleeps. The ARP cache never expires, so a resolved
 * MAC stays valid for the in-flight send. */
static bool ip_resolve_hop(u32 dst, u8* mac_out, bool* is_loopback){
    *is_loopback = (dst == my_ip || dst == 0x7F000001);
    if(*is_loopback) return true;
    u32 hop = ((dst & mask_ip) == (my_ip & mask_ip)) ? dst : gw_ip;
    extern bool arp_resolve(u32 ip, u8* mac_out);
    return arp_resolve(hop, mac_out);
}
static bool ip_send_inner_resolved(u32 dst, u8 proto, const u8* payload, u32 len, const u8* mac, bool is_loopback){
    /* Local delivery (O44): packets to our own address (or 127.0.0.1)
     * loop back into the input path like a real stack — they must not
     * wait on ARP for ourselves, which nothing ever answers. */
    if(is_loopback){
        u32 lsrc = (dst == 0x7F000001) ? dst : my_ip;   /* 127.0.0.1 talks to itself as 127.0.0.1 */
        if(proto == 17){ net_udp_input(lsrc, payload, len); return true; }
        if(proto == 6){
            /* o222: the sender computed the checksum over pseudo-header
             * (my_ip, dst) -- NOT the rewritten lsrc -- so verify with
             * exactly that pair. A failure is a consumed drop: the
             * sender sees a normal send, like a real wire loss. */
            if(!tcp_rx_cksum_ok(my_ip, dst, payload, len)) return true;
            net_tcp_input(lsrc, payload, len); return true;
        }
        return false;
    }
    static u8 pkt[1600];
    pkt[0] = 0x45; pkt[1] = 0;
    put16(pkt + 2, (u16)(20 + len));
    put16(pkt + 4, ip_id_counter++);
    put16(pkt + 6, 0);
    pkt[8] = 64; pkt[9] = proto;
    put16(pkt + 10, 0);
    put32(pkt + 12, my_ip); put32(pkt + 16, dst);
    put16(pkt + 10, ip_checksum(pkt, 20));
    kmemcpy(pkt + 20, payload, len);
    return eth_send(mac, 0x0800, pkt, 20 + len);
}

/* o179: serialize all IP sends (shared static pkt[] + loopback input).
 * v4: the ARP resolve runs BEFORE the lock (it may sleep); only the
 * buffer build + transmit run under the lock and never sleep. */
static bool ip_send(u32 dst, u8 proto, const u8* payload, u32 len){
    u8 mac[6]; bool is_loopback = false;
    if(!ip_resolve_hop(dst, mac, &is_loopback)) return false;
    net_rx_lock();
    bool r = ip_send_inner_resolved(dst, proto, payload, len, mac, is_loopback);
    net_rx_unlock();
    return r;
}

/* ---------------- packet dispatch (filled by M2 for UDP/TCP) ---------------- */
static u8 pkt_buf[2048];
static u16 ping_id = 0x4C4F, ping_seq;
static bool ping_got; static u32 ping_got_seq, ping_sent_tick;

static void handle_packet(const u8* f, u32 len);   /* below */

/* o179 v4: the wait polls the ARP CACHE (under the lock, serialized
 * with arp_note) instead of the shared arp_wait_ip/arp_done globals,
 * which concurrent resolvers would clobber -- the cache is the ground
 * truth (handle_arp notes every reply). The resolve runs lock-free
 * (see ip_resolve_hop); only the cache lookups take the lock, and
 * they never sleep. */
/* H17W2-FIX: send one ARP request for ip (lock-free: stack frame +
 * nic_tx only). Shared by the fail-fast path and the blocking wait. */
static void arp_send_request(u32 ip){
    u8 req[42]; static const u8 bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    kmemset(req, 0, sizeof(req));
    put16(req + 0, 1); put16(req + 2, 0x0800); req[4] = 6; req[5] = 4; put16(req + 6, 1);
    kmemcpy(req + 8, my_mac, 6); put32(req + 14, my_ip);
    put32(req + 24, ip);
    eth_send(bcast, 0x0806, req, 28);
}
bool arp_resolve(u32 ip, u8* mac_out){
    net_rx_lock();
    if(arp_lookup(ip, mac_out)){ net_rx_unlock(); return true; }
    net_rx_unlock();
    /* H17W2-FIX: never sleep while net_rx_lock is held (any depth).
     * A 1-tick sleep under the lock lets an LX sleeper spinning IF=0
     * land on BSP and freeze the tick, so the sleep never expires
     * (r2 wedge, force1 repro: beat parked at depth=1/where=0xB0 on
     * the first 1-tick sleep of a dead-host ARP wait). If a lock is
     * held, send one request and fail fast; the reply is noted by a
     * later net_poll and the caller's retry hits the warm cache.
     * The blocking wait below is kept only for lock-free callers. */
    if(net_rx_depth > 0){
        arp_send_request(ip);
        return false;
    }
    for(int attempt = 0; attempt < 3; attempt++){
        arp_send_request(ip);
        u64 deadline = sched_ticks_count() + 100;    /* 1 s */
        while(sched_ticks_count() < deadline){
            net_poll(); thread_sleep_ticks(1);
            net_rx_lock();
            if(arp_lookup(ip, mac_out)){ net_rx_unlock(); return true; }
            net_rx_unlock();
        }
    }
    return false;
}

static void handle_arp(const u8* p, u32 len){
    if(len < 28) return;
    u16 op = get16(p + 6);
    u32 sip = get32(p + 14);
    arp_note(sip, p + 8);   /* o179 v4: the cache is the ground truth; the wait polls it (no arp_done flag) */
    if(op == 1 && get32(p + 24) == my_ip){          /* answer requests for us */
        u8 rep[42]; kmemset(rep, 0, sizeof(rep));
        put16(rep + 0, 1); put16(rep + 2, 0x0800); rep[4] = 6; rep[5] = 4; put16(rep + 6, 2);
        kmemcpy(rep + 8, my_mac, 6); put32(rep + 14, my_ip);
        kmemcpy(rep + 18, p + 8, 6); put32(rep + 24, sip);
        eth_send(p + 8, 0x0806, rep, 28);
    }
}

/* NAS DHCP fix: set by dhcp_wait while a DHCP exchange is armed.
   Many routers unicast the OFFER/ACK to yiaddr, which is not our
   address yet; the filter below lets UDP-to-port-68 through during
   the exchange regardless of destination IP. dhcp_parse still
   validates the xid before anything is adopted. */
static bool dhcp_listening;

static void handle_ipv4(const u8* p, u32 len){
    if(len < 20) return;
    u32 ihl = (p[0] & 0x0F) * 4;
    if(ihl < 20 || ihl > len) return;
    u8 proto = p[9];
    u32 dstip = get32(p + 16);
    if(dstip != my_ip && !(proto == 17 && dstip == 0xFFFFFFFFu)){
        if(!(proto == 17 && dhcp_listening && ihl + 4 <= len && get16(p + ihl + 2) == 68)) return;
    }
    /* o224: verify the IP header checksum before anything the header
     * claims (total length, protocol, addresses) is trusted further.
     * Only packets addressed to us reach this point. Loopback cannot
     * be falsely dropped: it never passes through here --
     * ip_send_inner_resolved delivers the bare payload directly, the
     * IP header exists only on the wire path. */
    if(!ip_rx_cksum_ok(p, ihl)) return;
    /* Use the IP total-length field, NOT the ethernet frame length:
       short frames are padded to 60 bytes, and counting that padding
       as payload poisons TCP sequence accounting. */
    u32 total = get16(p + 2);
    if(total < ihl || total > len) total = len;
    const u8* body = p + ihl; u32 blen = total - ihl;
    if(proto == 1){                                  /* ICMP */
        if(blen >= 8 && body[0] == 0 && get16(body + 4) == ping_id && get16(body + 6) == ping_seq){
            ping_got = true; ping_got_seq = get16(body + 6);
        }
    }
    /* UDP (17) and TCP (6) are dispatched in net2.c-style sections below. */
    extern void net_udp_input(u32 src, const u8* body, u32 blen);
    extern void net_tcp_input(u32 src, const u8* body, u32 blen);
    if(proto == 17){
        /* o224: verify before demux, like TCP. A UDP checksum field
         * of 0 means the sender did not compute one (legal in IPv4)
         * and always passes -- udp_rx_cksum_ok handles that. */
        if(udp_rx_cksum_ok(get32(p + 12), dstip, body, blen))
            net_udp_input(get32(p + 12), body, blen);
    }
    if(proto == 6){
        /* o222: verify before demux -- a bad-checksum segment is
         * discarded silently (no RST, no SYN spawn), per RFC. */
        if(tcp_rx_cksum_ok(get32(p + 12), dstip, body, blen))
            net_tcp_input(get32(p + 12), body, blen);
    }
}

static void handle_packet(const u8* f, u32 len){
    if(len < 14) return;
    u16 type = get16(f + 12);
    if(type == 0x0806) handle_arp(f + 14, len - 14);
    else if(type == 0x0800){
        /* o179 v4: learn the peer MAC from every IPv4 frame (a stack
         * learns it from any received frame, not only ARP). This makes
         * the input path's tcp_send resolve a cache hit, so it never
         * sleeps in arp_resolve while holding net_poll's lock. */
        if(len >= 14 + 20) arp_note(get32(f + 14 + 12), f + 6);
        handle_ipv4(f + 14, len - 14);
    }
}

static void rtl_rx_poll(void){
    int guard = 0;
    while(!(inb(iobase + REG_CR) & 1)){              /* BUFE clear: packet waiting */
        if(++guard > 96) return;                     /* per-call cap: rx_off only ever moves forward, callers re-poll */
        u16 status = *(volatile u16*)(rx_ring + rx_off);
        u16 len = *(volatile u16*)(rx_ring + rx_off + 2);
        if(!(status & 1) || len < 18 || len > 1604){
            rx_off = (rx_off + 4) & 0xFFFF;          /* resync */
            outw(iobase + REG_CAPR, (u16)(rx_off - 16));
            continue;
        }
        u32 plen = len - 4;                          /* strip CRC */
        for(u32 i = 0; i < plen; i++) pkt_buf[i] = rx_ring[(rx_off + 4 + i) & 0xFFFF];
        rx_off = (rx_off + ((len + 4 + 3) & ~3u)) & 0xFFFF;
        outw(iobase + REG_CAPR, (u16)(rx_off - 16));
        handle_packet(pkt_buf, plen);
    }
}

void net_poll(void){
    if(!present || !nic_rx_poll) return;
    /* o179: one thread at a time through packet intake (shared
       pkt_buf[] + tc_cur demux + tcp_input_body appends). */
    net_rx_lock();
    nic_rx_poll();
    /* o206: RTO + delayed-ACK pumps (lock held; both only send). */
    tcp_rto_pump();
    tcp_ack_pump();
    net_rx_unlock();
}

/* ---------------- ICMP ping ---------------- */
bool net_ping_once(u32 dst, u32* rtt_ticks){
    if(!present || net_busy) return false;
    net_busy = true;
    u8 mac[6];
    bool ok = false;
    if(arp_resolve(dst, mac)){
        u8 icmp[32]; kmemset(icmp, 0, sizeof(icmp));
        icmp[0] = 8; icmp[1] = 0;
        put16(icmp + 4, ping_id); put16(icmp + 6, ++ping_seq);
        const char* msg = "AlexOS-ping"; for(int i = 0; msg[i]; i++) icmp[8 + i] = (u8)msg[i];
        put16(icmp + 2, ip_checksum(icmp, sizeof(icmp)));
        ping_got = false;
        u64 sent = sched_ticks_count(); ping_sent_tick = (u32)sent;
        if(ip_send(dst, 1, icmp, sizeof(icmp))){
            u64 deadline = sent + 200;               /* 2 s */
            while(!ping_got && sched_ticks_count() < deadline){ net_poll(); thread_sleep_ticks(1); }
            if(ping_got){ if(rtt_ticks) *rtt_ticks = (u32)(sched_ticks_count() - sent); ok = true; }
        }
    }
    net_busy = false;
    return ok;
}

int net_ping(u32 dst, int count){
    char ipstr[16]; net_format_ip(dst, ipstr);
    serial_text("[NET] ping "); serial_text(ipstr); serial_text("\r\n");
    u32 hop = ((dst & mask_ip) == (my_ip & mask_ip)) ? dst : gw_ip;   /* off-subnet targets are reached via the gateway's MAC */
    u8 mac[6];
    if(arp_resolve(hop, mac)){
        char hopstr[16]; net_format_ip(hop, hopstr);
        serial_text("[NET] arp "); serial_text(hopstr); serial_text(" -> ");
        for(int i = 0; i < 6; i++){ u32 b = mac[i]; const char* hx = "0123456789abcdef"; char s[3] = { hx[b>>4], hx[b&15], 0 }; serial_text(s); if(i < 5) serial_text(":"); }
        serial_text("\r\n");
    } else {
        serial_text("[NET] arp failed\r\n");
        return 0;
    }
    int replies = 0;
    for(int i = 0; i < count; i++){
        u32 rtt = 0;
        if(net_ping_once(dst, &rtt)){
            replies++;
            serial_text("[NET] reply "); serial_text(ipstr); serial_text(" rtt(ticks)="); serial_hex32(rtt); serial_text("\r\n");
        } else serial_text("[NET] timeout\r\n");
    }
    serial_text(replies ? "[NET] ping ok\r\n" : "[NET] ping no-reply\r\n");
    return replies;
}

/* ---------------- UDP (single outstanding exchange) ---------------- */
static u16 udp_sport_counter = 49152;
static struct { bool active; u16 sport; u8* buf; u32 cap; u32 len; u32 from; u16 from_port; bool done; } uw;

/* O44: UDP sockets for Linux processes. Small datagram queues demuxed by
 * local port in net_udp_input, ahead of the uw waiter above (DNS/DHCP
 * keep their dedicated path; the port ranges do not collide). */
#define UDP_SLOTS 4
#define UDPQ_N 6
#define UDPQ_MAX 1472
typedef struct { u32 src_ip; u16 src_port; u16 len; u8 data[UDPQ_MAX]; } udgram_t;
typedef struct {
    bool inuse; int refs;                    /* o98: fork shares sockets; free at zero */
    u16 lport;
    u32 peer_ip; u16 peer_port; bool peer_set;
    udgram_t q[UDPQ_N]; u32 qh, qt, count;
    u32 rcvtimeo;                              /* o225: SO_RCVTIMEO in ticks, 0 = none */
} usock_t;
static usock_t usocks[UDP_SLOTS];
static u16 udp_eph_counter = 40000;          /* lx ephemeral ports (DNS uses 49152+, TCP 50000+) */

void net_udp_input(u32 src, const u8* body, u32 blen){
    if(blen < 8) return;
    u16 sport = get16(body), dport = get16(body + 2);
    u32 paylen = get16(body + 4);
    paylen = (paylen >= 8) ? paylen - 8 : 0;
    if(paylen > blen - 8) paylen = blen - 8;
    /* O44: lx UDP sockets demux by local port, ahead of the uw waiter. */
    for(int i = 0; i < UDP_SLOTS; i++){
        usock_t* u = &usocks[i];
        if(u->inuse && u->lport == dport){
            if(u->count < UDPQ_N){
                udgram_t* g = &u->q[u->qh];
                u32 n = paylen > UDPQ_MAX ? UDPQ_MAX : paylen;
                kmemcpy(g->data, body + 8, n);
                g->len = (u16)n; g->src_ip = src; g->src_port = sport;
                u->qh = (u->qh + 1) % UDPQ_N; u->count++;
            }
            return;
        }
    }
    if(!uw.active) return;
    if(dport != uw.sport) return;
    u32 n = paylen > uw.cap ? uw.cap : paylen;
    kmemcpy(uw.buf, body + 8, n);
    uw.len = n; uw.from = src; uw.from_port = sport; uw.done = true;
}

static bool udp_send(u32 dst, u16 dport, u16 sport, const u8* data, u32 len){
    static u8 pkt[1600];
    if(len + 8 > sizeof(pkt)) return false;
    put16(pkt + 0, sport); put16(pkt + 2, dport); put16(pkt + 4, (u16)(8 + len)); put16(pkt + 6, 0);
    kmemcpy(pkt + 8, data, len);
    return ip_send(dst, 17, pkt, 8 + len);
}

static long udp_exchange(u32 dst, u16 dport, const u8* req, u32 reqlen, u8* resp, u32 cap, u64 timeout_ticks){
    uw.active = true; uw.sport = udp_sport_counter++; uw.buf = resp; uw.cap = cap; uw.len = 0; uw.done = false;
    if(uw.sport >= 61000) udp_sport_counter = 49152;
    if(!udp_send(dst, dport, uw.sport, req, reqlen)){ uw.active = false; return -1; }
    u64 deadline = sched_ticks_count() + timeout_ticks;
    while(!uw.done && sched_ticks_count() < deadline){ net_poll(); thread_sleep_ticks(1); }
    uw.active = false;
    return uw.done ? (long)uw.len : -1;
}

/* ---------------- O44: UDP socket API for lx processes ---------------- */
int net_udp_sock_alloc(void){
    for(int i = 0; i < UDP_SLOTS; i++){
        if(!usocks[i].inuse){
            kmemset(&usocks[i], 0, sizeof(usock_t));
            usocks[i].inuse = true; usocks[i].refs = 1;
            return i;
        }
    }
    return -1;
}
void net_udp_sock_ref(int idx){
    if(idx >= 0 && idx < UDP_SLOTS && usocks[idx].inuse) usocks[idx].refs++;
}
int net_udp_sock_bind(int idx, u16 port){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return -1;
    if(port == 0){
        port = udp_eph_counter++;
        if(udp_eph_counter > 44999) udp_eph_counter = 40000;
    }
    for(int i = 0; i < UDP_SLOTS; i++)
        if(i != idx && usocks[i].inuse && usocks[i].lport == port) return -1;
    usocks[idx].lport = port;
    return 0;
}
bool net_udp_sock_send(int idx, u32 dst, u16 dport, const u8* data, u32 len){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return false;
    if(!usocks[idx].lport && net_udp_sock_bind(idx, 0) != 0) return false;   /* implicit bind */
    return udp_send(dst, dport, usocks[idx].lport, data, len);
}
int net_udp_sock_recv(int idx, u8* out, u32 cap, u32* src_ip, u16* src_port, u32 timeout_ticks){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return -1;
    usock_t* u = &usocks[idx];
    u64 dl = sched_ticks_count() + timeout_ticks;
    while(!u->count){
        if(sched_ticks_count() >= dl) return -1;
        net_poll(); thread_sleep_ticks(1);
    }
    udgram_t* g = &u->q[u->qt];
    u32 n = g->len > cap ? cap : g->len;
    kmemcpy(out, g->data, n);
    if(src_ip) *src_ip = g->src_ip;
    if(src_port) *src_port = g->src_port;
    u->qt = (u->qt + 1) % UDPQ_N; u->count--;
    return (int)n;
}
void net_udp_sock_set_peer(int idx, u32 ip, u16 port){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return;
    usocks[idx].peer_ip = ip; usocks[idx].peer_port = port; usocks[idx].peer_set = true;
}
bool net_udp_sock_peer(int idx, u32* ip, u16* port){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse || !usocks[idx].peer_set) return false;
    *ip = usocks[idx].peer_ip; *port = usocks[idx].peer_port;
    return true;
}
void net_udp_sock_free(int idx){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return;
    if(usocks[idx].refs > 0){ usocks[idx].refs--; if(usocks[idx].refs > 0) return; }
    usocks[idx].inuse = false; usocks[idx].lport = 0;
}
bool net_udp_sock_readable(int idx){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return false;
    return usocks[idx].count > 0;
}
void net_udp_sock_set_rcvtimeo(int idx, u32 ticks){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return;
    usocks[idx].rcvtimeo = ticks;
}
u32 net_udp_sock_rcvtimeo(int idx){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return 0;
    return usocks[idx].rcvtimeo;
}
u16 net_udp_sock_lport(int idx){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return 0;
    return usocks[idx].lport;
}

/* ---------------- o208: DNS cache + prefetch ----------------
 * Cache table: 16 entries, host (lowercased) -> IP + TTL tick; negative
 * entries live 30 s. dns_resolve_locked checks the table first, so every
 * caller (sync path, anet/dlp/WS/media Part A, net_dns_resolve) gets
 * caching for free.
 * Lock discipline (o179 option B): dns_lock is a dedicated leaf
 * spinlock. It wraps pure-memory table scans/inserts ONLY -- never
 * spans the udp_exchange sleeps inside dns_resolve_locked, and is
 * never taken while holding another lock (dns_resolve_locked is
 * called lock-free from Part A pumps and under net_busy only from
 * the sync path). No recursion: lookup releases before the wire
 * query, store takes it fresh. .bss is not zeroed on this boot
 * chain: `used` is the validity flag, `until` is compared against
 * the tick counter (tick = 10 ms). */
#define DNS_CACHE_MAX 16
#define DNS_NEG_TTL_TICKS 3000    /* 30 s */
#define DNS_MAX_TTL_TICKS 360000  /* 3600 s */
typedef struct { char host[128]; u32 ip; u64 until; bool neg; bool used; } dns_cache_t;
static dns_cache_t dns_cache[DNS_CACHE_MAX];
static volatile int dns_lock_word = 0;
static void dns_lock(void){ while(__sync_lock_test_and_set(&dns_lock_word, 1)) __asm__ volatile("pause"); }
static void dns_unlock(void){ __sync_lock_release(&dns_lock_word); }

static void dns_norm(const char* src, char* dst, u32 cap){
    u32 i = 0;
    while(src[i] && i + 1 < cap){
        char c = src[i];
        if(c >= 'A' && c <= 'Z') c = (char)(c + 32);
        dst[i] = c; i++;
    }
    dst[i] = 0;
}
static bool dns_eq(const char* a, const char* b){
    u32 i = 0;
    while(a[i] && b[i]){ if(a[i] != b[i]) return false; i++; }
    return a[i] == b[i];
}
static void dns_store(const char* host, u32 ip, u32 ttl_sec, bool neg){
    u64 until;
    char evicted[128];
    int slot = -1;
    evicted[0] = 0;
    if(neg) until = sched_ticks_count() + DNS_NEG_TTL_TICKS;
    else {
        u64 t;
        if(!ttl_sec) return;   /* TTL 0: do not cache */
        t = (u64)ttl_sec * 100;
        if(t > DNS_MAX_TTL_TICKS) t = DNS_MAX_TTL_TICKS;
        until = sched_ticks_count() + t;
    }
    dns_lock();
    for(int i = 0; i < DNS_CACHE_MAX && slot < 0; i++)
        if(dns_cache[i].used && dns_eq(dns_cache[i].host, host)) slot = i;
    if(slot < 0)
        for(int i = 0; i < DNS_CACHE_MAX && slot < 0; i++)
            if(!dns_cache[i].used || sched_ticks_count() >= dns_cache[i].until) slot = i;
    if(slot < 0){
        u64 oldest = (u64)-1;
        for(int i = 0; i < DNS_CACHE_MAX; i++)
            if(dns_cache[i].until < oldest){ oldest = dns_cache[i].until; slot = i; }
    }
    if(slot >= 0){
        if(dns_cache[slot].used && !dns_eq(dns_cache[slot].host, host)){
            u32 j = 0;
            while(dns_cache[slot].host[j] && j < 127){ evicted[j] = dns_cache[slot].host[j]; j++; }
            evicted[j] = 0;
        }
        {
            dns_cache_t* e = &dns_cache[slot];
            u32 j = 0;
            while(host[j] && j < 127){ e->host[j] = host[j]; j++; }
            e->host[j] = 0;
            e->ip = ip; e->until = until; e->neg = neg; e->used = true;
        }
    }
    dns_unlock();
    if(evicted[0]){ serial_text("[DNS] evict host="); serial_text(evicted); serial_text("\r\n"); }
    serial_text("[DNS] store host="); serial_text(host);
    serial_text(neg ? " neg\r\n" : "\r\n");
}

/* Decode one domain name from a DNS message (labels + 0xC0 compression
   pointers, max 8 jumps). Returns the offset just past the name, or -1. */
static long dns_read_name(const u8* msg, u32 n, u32 off, char* out, u32 cap){
    u32 o = 0, jumps = 0;
    long next = -1;
    while(off < n){
        u8 l = msg[off];
        if(!l){ if(next < 0) next = (long)off + 1; break; }
        if((l & 0xC0) == 0xC0){
            if(off + 1 >= n || jumps++ >= 8) return -1;
            if(next < 0) next = (long)off + 2;
            off = (u32)(((l & 0x3F) << 8) | msg[off + 1]);
            continue;
        }
        if(l & 0xC0) return -1;
        if(off + 1 + l > n) return -1;
        if(o){ if(o + 1 >= cap) return -1; out[o++] = '.'; }
        if(o + l >= cap) return -1;
        for(u32 i = 0; i < l; i++) out[o++] = (char)msg[off + 1 + i];
        off += 1 + l;
    }
    if(next < 0) return -1;
    if(o >= cap) return -1;
    out[o] = 0;
    return next;
}

/* ---------------- DNS ---------------- */
/* One wire query. Returns 1 + *ip_out + *ttl_out when an A record
   answers, 0 when a response arrived but carried no A (cname_out gets
   the first CNAME target, "" when none), -1 when no usable response
   arrived. Query format and retry discipline are unchanged from the
   pre-o208 resolver (fixed ID 0xD001, A only, 2 attempts x 300 tick). */
static int dns_query_wire(const char* name, u32* ip_out, u32* ttl_out, char* cname_out, u32 cname_cap){
    u8 q[256]; u32 qn = 0;
    put16(q + 0, 0xD001); put16(q + 2, 0x0100); put16(q + 4, 1); put16(q + 6, 0); put16(q + 8, 0); put16(q + 10, 0);
    qn = 12;
    const char* p = name;
    while(*p){
        const char* dot = p; while(*dot && *dot != '.') dot++;
        u32 lab = (u32)(dot - p);
        if(!lab || lab > 63 || qn + lab + 6 > sizeof(q)) return -1;
        q[qn++] = (u8)lab;
        for(u32 i = 0; i < lab; i++) q[qn++] = (u8)p[i];
        p = *dot ? dot + 1 : dot;
    }
    q[qn++] = 0; put16(q + qn, 1); put16(q + qn + 2, 1); qn += 4;
    static u8 resp[1024];
    cname_out[0] = 0;
    for(int attempt = 0; attempt < 2; attempt++){
        long n = udp_exchange(dns_ip, 53, q, qn, resp, sizeof(resp), 300);
        if(n < 12) continue;
        if(get16(resp + 0) != 0xD001) continue;
        u32 an = get16(resp + 6);
        if(!an) return 0;
        u32 off = 12;
        for(u32 i = 0; i < get16(resp + 4); i++){          /* skip questions */
            while(off < (u32)n && resp[off]){ if(resp[off] & 0xC0){ off++; break; } off += resp[off] + 1; }
            off += 5;
        }
        for(u32 a = 0; a < an && off + 10 <= (u32)n; a++){
            if(resp[off] & 0xC0) off += 2;
            else { while(off < (u32)n && resp[off]) off += resp[off] + 1; off++; }
            if(off + 10 > (u32)n) break;
            u16 type = get16(resp + off), rdlen = get16(resp + off + 8);
            u32 ttl = get32(resp + off + 4);
            off += 10;
            if(type == 1 && rdlen == 4 && off + 4 <= (u32)n){ *ip_out = get32(resp + off); *ttl_out = ttl; return 1; }
            if(type == 5 && !cname_out[0] && rdlen > 0 && off + rdlen <= (u32)n){
                char tmp[128];
                if(dns_read_name(resp, (u32)n, off, tmp, sizeof(tmp)) >= 0){
                    u32 j = 0;
                    while(tmp[j] && j + 1 < cname_cap){ cname_out[j] = tmp[j]; j++; }
                    cname_out[j] = 0;
                }
            }
            off += rdlen;
        }
        return 0;
    }
    return -1;
}

static bool dns_resolve_locked(const char* name, u32* ip_out){
    /* Names longer than the cache key bypass the cache (wire query on
       the raw name, as before); the query builder itself caps at 256 B. */
    u32 nl = 0;
    while(name[nl]) nl++;
    if(nl < 128){
        char host[128];
        u64 now = sched_ticks_count();
        int hit = 0; u32 hip = 0;
        dns_norm(name, host, sizeof(host));
        dns_lock();
        for(int i = 0; i < DNS_CACHE_MAX; i++){
            dns_cache_t* e = &dns_cache[i];
            if(!e->used) continue;
            if(!dns_eq(e->host, host)) continue;
            if(now >= e->until){ e->used = false; break; }
            if(e->neg) hit = -1; else { hit = 1; hip = e->ip; }
            break;
        }
        dns_unlock();
        if(hit == 1){ *ip_out = hip; serial_text("[DNS] hit host="); serial_text(host); serial_text("\r\n"); return true; }
        if(hit == -1){ serial_text("[DNS] neg host="); serial_text(host); serial_text("\r\n"); return false; }
        serial_text("[DNS] miss host="); serial_text(host); serial_text("\r\n");
        {
            u32 ip = 0, ttl = 0; char cname[128];
            int r = dns_query_wire(host, &ip, &ttl, cname, sizeof(cname));
            if(r == 1){ dns_store(host, ip, ttl, false); *ip_out = ip; return true; }
            if(r == 0 && cname[0]){
                /* Cross-packet CNAME hop (one hop, o208 scope): the
                   target is queried fresh; on success both the target
                   and the original name are cached under the A TTL. */
                u32 ip2 = 0, ttl2 = 0; char cname2[128];
                int r2 = dns_query_wire(cname, &ip2, &ttl2, cname2, sizeof(cname2));
                if(r2 == 1){
                    dns_store(cname, ip2, ttl2, false);
                    dns_store(host, ip2, ttl2, false);
                    *ip_out = ip2; return true;
                }
            }
            dns_store(host, 0, 0, true);
            return false;
        }
    }
    {
        u32 ip = 0, ttl = 0; char cname[128];
        int r = dns_query_wire(name, &ip, &ttl, cname, sizeof(cname));
        if(r == 1){ *ip_out = ip; return true; }
        if(r == 0 && cname[0]){
            u32 ip2 = 0, ttl2 = 0; char cname2[128];
            int r2 = dns_query_wire(cname, &ip2, &ttl2, cname2, sizeof(cname2));
            if(r2 == 1){ *ip_out = ip2; return true; }
        }
        return false;
    }
}

bool net_dns_resolve(const char* name, u32* ip_out){
    if(!present || net_busy) return false;
    net_busy = true;
    bool ok = dns_resolve_locked(name, ip_out);
    net_busy = false;
    return ok;
}
u32 net_dns_server(void){ return dns_ip; }
void net_set_dns(u32 ip){ dns_ip = ip; }

/* o208: dns-prefetch queue. The HTML parser enqueues hosts from
   <link rel=dns-prefetch>; the beat thread drains one host per tick
   through dns_resolve_locked, whose cache-store side effect is the
   prefill. Queue ops are brief memory moves under dns_lock; the
   resolution itself runs with the lock released (it sleeps in
   udp_exchange). A prefetch for a dead host can stall the beat up
   to 6 s (2 attempts x 300 tick), same as an anet Part A lookup --
   known boundary, not a new failure mode. */
#define DNS_PF_MAX 8
static char dns_pf_q[DNS_PF_MAX][128];
static int dns_pf_n = 0;
void net_dns_prefetch_url(const char* href){
    char host[128];
    const char* p = href;
    u32 i = 0, j = 0;
    const char* scheme = p;
    while(*scheme && *scheme != ':' && *scheme != '/') scheme++;
    if(*scheme == ':' && scheme[1] == '/' && scheme[2] == '/') p = scheme + 3;
    else if(p[0] == '/' && p[1] == '/') p += 2;
    else if(p[0] == '/') return;   /* path-relative: no host */
    while(p[i] && p[i] != '/' && p[i] != '?' && p[i] != '#' && p[i] != ':' && j + 1 < sizeof(host)){
        host[j++] = p[i++];
    }
    host[j] = 0;
    if(!host[0]) return;
    dns_norm(host, host, sizeof(host));
    dns_lock();
    for(int k = 0; k < dns_pf_n; k++) if(dns_eq(dns_pf_q[k], host)){ dns_unlock(); return; }
    for(int k = 0; k < DNS_CACHE_MAX; k++)
        if(dns_cache[k].used && dns_eq(dns_cache[k].host, host) && sched_ticks_count() < dns_cache[k].until){ dns_unlock(); return; }
    if(dns_pf_n >= DNS_PF_MAX){ dns_unlock(); return; }
    {
        u32 t = 0;
        while(host[t] && t < 127){ dns_pf_q[dns_pf_n][t] = host[t]; t++; }
        dns_pf_q[dns_pf_n][t] = 0;
        dns_pf_n++;
    }
    dns_unlock();
}
bool net_dns_prefetch_pending(void){
    bool r;
    dns_lock();
    r = dns_pf_n > 0;
    dns_unlock();
    return r;
}
void net_dns_prefetch_pump(void){
    char host[128];
    u32 ip = 0;
    bool ok;
    dns_lock();
    if(!dns_pf_n){ dns_unlock(); return; }
    {
        u32 t = 0;
        while(dns_pf_q[0][t] && t < 127){ host[t] = dns_pf_q[0][t]; t++; }
        host[t] = 0;
        for(int k = 1; k < dns_pf_n; k++){
            u32 u = 0;
            while(dns_pf_q[k][u] && u < 127){ dns_pf_q[k - 1][u] = dns_pf_q[k][u]; u++; }
            dns_pf_q[k - 1][u] = 0;
        }
        dns_pf_n--;
    }
    dns_unlock();
    ok = dns_resolve_locked(host, &ip);
    serial_text("[DNS] prefetch host="); serial_text(host);
    serial_text(ok ? " ok\r\n" : " fail\r\n");
}
void net_set_ip(u32 ip){ my_ip = ip; }
void net_set_mask(u32 ip){ mask_ip = ip; }
void net_set_gw(u32 ip){ gw_ip = ip; }

/* o206: test-only fault injection (shell `tcpdrop`): drop the next N
 * data segments on the TX / RX path. RX drops the whole segment
 * (data + its ACK); TX drops the segment but keeps snd_nxt advanced
 * and the bytes in the retention ring, so the RTO/fast-retransmit
 * machinery sees a genuine loss. Counters are only armed by the
 * shell command; production paths never touch them. */
static u32 tcp_drop_rx, tcp_drop_tx;
void net_tcp_drop_set(int rx, int tx){
    if(rx >= 0) tcp_drop_rx = (u32)rx;
    if(tx >= 0) tcp_drop_tx = (u32)tx;
    serial_text("[TCP] tcpdrop rx="); serial_hex32(tcp_drop_rx);
    serial_text(" tx="); serial_hex32(tcp_drop_tx); serial_text("\r\n");
}

/* ---------------- TCP client (one connection) ---------------- */
#define TF_FIN 0x01
#define TF_SYN 0x02
#define TF_RST 0x04
#define TF_PSH 0x08
#define TF_ACK 0x10
/* o205: SYN options: MSS 1460, window scale shift 2 (rxbuf 16 KiB). */
#define TCP_MSS 1460
#define TCP_WSCALE 2
/* TCP connections: a small table so Linux-process sockets (O44) can hold
 * their own connections next to the legacy singleton flow (browser/TLS/
 * IMAP/print), which always uses slot 0. All pre-O44 code keeps using the
 * names tc / tcp_rxbuf / tcp_rxlen / tcp_rdpos: they are macros onto the
 * "current" slot, and every entry point that switches the current slot
 * saves and restores it (including net_tcp_input's demux), so legacy
 * flows observe exactly the old singleton behavior. */
#define TCP_SLOTS 8
typedef struct {
    bool inuse;                              /* slot owned (legacy or lx socket) */
    int refs;                                /* o98: fork shares slots; free at zero */
    bool active; u8 state;                   /* 0 closed, 1 syn-sent, 2 established */
    u32 dst_ip; u16 dst_port, src_port;
    u32 snd_una, snd_nxt, rcv_nxt;
    bool fin_got, rst_got;
    bool listening; u16 lport;             /* O46: listener state + local port */
    bool pend; int listener;               /* O46: server conn awaiting accept */
    u8 rxbuf[16384];
    u32 rxlen;
    u32 rdpos;
    u8 win_bkt;                              /* o205: last advertised-window bucket (4 KiB) */
    /* o206: TCP reliability state (all zeroed by the slot kmemset;
     * zero means "unset" for every field here). */
    u8 txr[TCPREL_TXWIN];                    /* retransmission retention: [snd_una, snd_nxt) */
    u32 txr_base, txr_len;
    u32 srtt8, rttvar8, rto_cur;             /* Jacobson, 1/8-tick units; rto_cur in ticks */
    u64 rto_deadline; bool rto_armed;
    u32 rtt_seq, rtt_len, rtt_tick; bool rtt_pend, rtt_retx;
    u32 dupacks;
    u32 sack[TCPREL_SACK_MAX][2]; int sack_n; /* peer's SACK view of our data */
    u32 peer_mss; u8 peer_ws; u8 peer_sack;    /* from the SYN-ACK options */
    tcprel_ooo_t ooo[TCPREL_OOO_RUNS]; u8 ooo_data[TCPREL_OOO_RUNS][TCPREL_OOO_CAP]; int ooo_n;
    bool ack_pend; u32 ack_dl, ack_cnt;        /* delayed ACK */
    u32 rcvtimeo;                              /* o225: SO_RCVTIMEO in ticks, 0 = none; zeroed by the slot kmemset */
} tconn_t;
static void tcp_txr_record(const u8* data, u32 len, u32 seq);
static tconn_t tc_slots[TCP_SLOTS];
static int tc_cur;                           /* legacy flows run with tc_cur == 0 */
#define tc        (tc_slots[tc_cur])
#define tcp_rxbuf (tc_slots[tc_cur].rxbuf)
#define tcp_rxlen (tc_slots[tc_cur].rxlen)
#define tcp_rdpos (tc_slots[tc_cur].rdpos)
static u16 tcp_sport_counter = 50000;

/* TCP serial-number comparisons (no i32 in types.h): a is strictly
   after b iff the wrapped difference is small and nonzero. */
static bool seq_after(u32 a, u32 b){ u32 d = a - b; return d != 0 && d < 0x80000000u; }
static bool seq_before(u32 a, u32 b){ return seq_after(b, a); }

static u16 tcp_checksum(u32 src, u32 dst, const u8* seg, u32 len){    u32 sum = 0;
    sum += (src >> 16) & 0xFFFF; sum += src & 0xFFFF;
    sum += (dst >> 16) & 0xFFFF; sum += dst & 0xFFFF;
    sum += 6; sum += len;
    for(u32 i = 0; i + 1 < len; i += 2) sum += (u16)((seg[i] << 8) | seg[i + 1]);
    if(len & 1) sum += (u16)(seg[len - 1] << 8);
    while(sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)~sum;
}

/* o222: receive-side TCP checksum verification. A received segment
 * (checksum field included) is valid iff tcp_checksum() over the
 * pseudo-header + segment comes out 0. Called ONLY from the two
 * delivery points, which pass the pseudo-header pair the sender
 * actually used (wire: the IP header's src/dst; loopback: my_ip/dst
 * -- the delivered src is rewritten to lsrc there and would falsely
 * condemn every 127.0.0.1 segment). Segments shorter than a TCP
 * header carry no checksum field worth the name: they fall through
 * to net_tcp_input's existing length guard, uncounted. Failures are
 * counted and logged; the segment is dropped silently (no RST). */
static u32 tcp_badcksum;
u32 net_tcp_badcksum_count(void){ return tcp_badcksum; }
void net_tcp_badcksum_report(void){
    serial_text("[TCP] badcksum="); serial_hex32(tcp_badcksum); serial_text("\r\n");
}
static bool tcp_rx_cksum_ok(u32 ph_src, u32 ph_dst, const u8* seg, u32 len){
    if(len < 20) return true;
    if(tcp_checksum(ph_src, ph_dst, seg, len) == 0) return true;
    tcp_badcksum++;
    serial_text("[TCP] BADCKSUM src="); serial_hex32(ph_src);
    serial_text(" dst="); serial_hex32(ph_dst);
    serial_text(" len="); serial_hex32(len);
    serial_text(" n="); serial_hex32(tcp_badcksum); serial_text("\r\n");
    return false;
}

/* o224: receive-side IP header checksum verification. A received
 * header (checksum field included) is valid iff ip_checksum() over
 * the ihl header bytes comes out 0 -- the same helper every send
 * path uses. Called ONLY from handle_ipv4, after the destination
 * filter: packets not addressed to us are neither verified nor
 * counted. Failures are counted and logged; the packet is dropped
 * silently. */
static u32 ip_badcksum;
u32 net_ip_badcksum_count(void){ return ip_badcksum; }
void net_ip_badcksum_report(void){
    serial_text("[IP] badcksum="); serial_hex32(ip_badcksum); serial_text("\r\n");
}
static bool ip_rx_cksum_ok(const u8* hdr, u32 ihl){
    if(ip_checksum(hdr, ihl) == 0) return true;
    ip_badcksum++;
    serial_text("[IP] BADCKSUM src="); serial_hex32(get32(hdr + 12));
    serial_text(" dst="); serial_hex32(get32(hdr + 16));
    serial_text(" ihl="); serial_hex32(ihl);
    serial_text(" n="); serial_hex32(ip_badcksum); serial_text("\r\n");
    return false;
}

/* o224: UDP checksum, same recipe as tcp_checksum with protocol 17. */
static u16 udp_checksum(u32 src, u32 dst, const u8* seg, u32 len){
    u32 sum = 0;
    sum += (src >> 16) & 0xFFFF; sum += src & 0xFFFF;
    sum += (dst >> 16) & 0xFFFF; sum += dst & 0xFFFF;
    sum += 17; sum += len;
    for(u32 i = 0; i + 1 < len; i += 2) sum += (u16)((seg[i] << 8) | seg[i + 1]);
    if(len & 1) sum += (u16)(seg[len - 1] << 8);
    while(sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)~sum;
}

/* o224: receive-side UDP checksum verification. IPv4 makes the UDP
 * checksum optional: a field of 0 means the sender did not compute
 * one and the datagram MUST be accepted (our own udp_send always
 * writes 0, so loopback-style traffic is safe by construction; the
 * wire path is verified here in handle_ipv4 with the header's true
 * src/dst, like TCP). A nonzero field is verified over the
 * pseudo-header + the ulen bytes the UDP header claims; a ulen that
 * is < 8 or beyond the delivered bytes is a malformed datagram and
 * is counted as bad. Datagrams shorter than a UDP header fall
 * through to net_udp_input's existing length guard, uncounted.
 * Failures are counted and logged; the datagram is dropped
 * silently. */
static u32 udp_badcksum;
u32 net_udp_badcksum_count(void){ return udp_badcksum; }
void net_udp_badcksum_report(void){
    serial_text("[UDP] badcksum="); serial_hex32(udp_badcksum); serial_text("\r\n");
}
static bool udp_rx_cksum_ok(u32 ph_src, u32 ph_dst, const u8* seg, u32 len){
    if(len < 8) return true;
    if(get16(seg + 6) == 0) return true;   /* sender did not compute one */
    u32 ulen = get16(seg + 4);
    if(ulen >= 8 && ulen <= len && udp_checksum(ph_src, ph_dst, seg, ulen) == 0) return true;
    udp_badcksum++;
    serial_text("[UDP] BADCKSUM src="); serial_hex32(ph_src);
    serial_text(" dst="); serial_hex32(ph_dst);
    serial_text(" len="); serial_hex32(len);
    serial_text(" n="); serial_hex32(udp_badcksum); serial_text("\r\n");
    return false;
}

/* o205: advertised window = rxbuf free space, scaled by TCP_WSCALE.
 * No floor: a full buffer advertises 0 and the peer resumes only via
 * the window-update ACK sent after every consume (see the consume
 * sites below); a lost window-update ACK is healed by the peer's
 * retransmit, which we re-ACK carrying the reopened window. */
static u16 tcp_adv_win(void){
    u32 free = (u32)sizeof(tc.rxbuf) - tc.rxlen;
    u32 field = free >> TCP_WSCALE;
    if(field > 65535) field = 65535;
    return (u16)field;
}

/* o206: SACK option length for n blocks (1: 12, 2: 20, 3: 28 bytes,
 * NOP-padded to a multiple of 4). */
static u32 tcp_sack_opt_len(u32 n){
    if(n == 0) return 0;
    if(n > TCPREL_SACK_MAX) n = TCPREL_SACK_MAX;
    return 4u + 8u * n;
}

/* o206: chunk cap for data sends: the peer's MSS (from the SYN-ACK)
 * when it is smaller than our 1400-byte segment habit, else 1400. */
static u32 tcp_seg_cap(void){
    if(tc.peer_mss && tc.peer_mss < 1400) return tc.peer_mss;
    return 1400;
}

/* o206: remaining in-flight room on slot idx (bytes). */
static u32 tcp_tx_room_idx(int idx){
    if(idx < 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return 0;
    tconn_t* c = &tc_slots[idx];
    u32 unacked = c->snd_nxt - c->snd_una;
    return unacked >= TCPREL_TXWIN ? 0 : TCPREL_TXWIN - unacked;
}

/* o206: emit one segment with an explicit sequence number. Call with
 * net_rx_lock held. Returns true when the segment reached ip_send or
 * was consumed by the tcpdrop test hook; false on size failure.
 * The caller owns snd_nxt bookkeeping and retention recording. */
static bool tcp_emit_locked(u8 flags, const u8* data, u32 len, u32 seq, const u8* mac, bool is_loopback){
    static u8 seg[1600];
    u32 nb = 0;
    if((flags & TF_ACK) && !(flags & TF_SYN))
        for(int i = 0; i < TCPREL_OOO_RUNS; i++) if(tc.ooo[i].len) nb++;
    u32 sack_len = tcp_sack_opt_len(nb);
    u32 hlen = (flags & TF_SYN) ? 32 : 20 + sack_len;
    if(len + hlen > sizeof(seg)) return false;
    put16(seg + 0, tc.src_port); put16(seg + 2, tc.dst_port);
    put32(seg + 4, seq); put32(seg + 8, tc.rcv_nxt);
    seg[12] = (u8)((hlen / 4) << 4); seg[13] = flags;
    u16 wfield = tcp_adv_win();
    put16(seg + 14, wfield); put16(seg + 16, 0); put16(seg + 18, 0);
    if(flags & TF_SYN){
        /* o205: SYN options: MSS 1460 + window scale 2 + NOP pad.
         * o206: + SACK-permitted (kind 4, len 2) so the peer may send
         * SACK blocks in dup ACKs (guest SACK-receive path); the
         * guest sends SACK blocks whenever it holds OOO runs, ungated
         * (a peer that did not negotiate SACK ignores the option). */
        seg[20] = 2; seg[21] = 4; put16(seg + 22, TCP_MSS);
        seg[24] = 3; seg[25] = 3; seg[26] = TCP_WSCALE;
        seg[27] = 4; seg[28] = 2;
        seg[29] = 1; seg[30] = 1; seg[31] = 1;
        serial_text("[TCP] SYN mss=1460 ws=2 win="); serial_hex32((u32)wfield << TCP_WSCALE); serial_text("\r\n");
    } else {
        if(sack_len){
            /* o206: SACK option, most recently received run first. */
            seg[20] = 5; seg[21] = (u8)(2 + 8 * nb);
            u32 w = 0;
            for(int i = TCPREL_OOO_RUNS - 1; i >= 0; i--){
                if(!tc.ooo[i].len) continue;
                put32(seg + 22 + 8 * w, tc.ooo[i].seq);
                put32(seg + 26 + 8 * w, tc.ooo[i].seq + tc.ooo[i].len);
                w++;
            }
            for(u32 k = 22 + 8 * w; k < 20 + sack_len; k++) seg[k] = 1;
            serial_text("[TCP] SACK slot="); serial_hex32((u32)tc_cur);
            serial_text(" n="); serial_hex32(nb);
            for(u32 k = 0; k < nb; k++){
                serial_text(" ["); serial_hex32(get32(seg + 22 + 8 * k));
                serial_text("-"); serial_hex32(get32(seg + 26 + 8 * k)); serial_text("]");
            }
            serial_text("\r\n");
        }
        /* o205: window diagnostic, one line per 4 KiB bucket change. */
        u32 bkt = ((u32)wfield << TCP_WSCALE) >> 12;
        if(bkt != tc.win_bkt){ tc.win_bkt = (u8)bkt; serial_text("[TCP] WIN win="); serial_hex32((u32)wfield << TCP_WSCALE); serial_text("\r\n"); }
    }
    if(len) kmemcpy(seg + hlen, data, len);
    put16(seg + 16, tcp_checksum(my_ip, tc.dst_ip, seg, hlen + len));
    /* o206: TX drop hook (test-only): the segment never reaches the
     * wire, but the caller keeps snd_nxt advanced and the bytes in
     * the retention ring, so RTO/fast-retransmit see a real loss. */
    if(len && !(flags & TF_SYN) && tcp_drop_tx > 0){
        /* o206-fix: only drop NEW segments. A retransmit's seq lies
         * inside the recorded retention range (tcp_txr_record runs
         * after emit, so a new segment's seq is exactly at the end
         * of the range). Dropping retransmits lets one lost request
         * eat the whole counter on its RTO retransmits (run5 boot3)
         * and the later data is never dropped. */
        bool is_new = !(tc.txr_len > 0 && seq >= tc.txr_base && seq < tc.txr_base + tc.txr_len);
        if(is_new){
            tcp_drop_tx--;
            serial_text("[TCP] DROP tx slot="); serial_hex32((u32)tc_cur);
            serial_text(" seq="); serial_hex32(seq);
            serial_text(" len="); serial_hex32(len);
            serial_text(" left="); serial_hex32(tcp_drop_tx); serial_text("\r\n");
            return true;
        }
    }
    return ip_send_inner_resolved(tc.dst_ip, 6, seg, hlen + len, mac, is_loopback);
}

static bool tcp_send(u8 flags, const u8* data, u32 len){
    /* o179 v4: resolve the peer MAC BEFORE taking the lock (the resolve
     * may sleep on an ARP miss). Under net_poll's lock (input path) the
     * resolve is always a cache hit (B3 learns the peer MAC from every
     * received frame), so it never sleeps there either. */
    u8 mac[6]; bool is_loopback = false;
    if(!ip_resolve_hop(tc.dst_ip, mac, &is_loopback)) return false;
    /* o179: serialize the shared segment buffer + snd_nxt bookkeeping. */
    net_rx_lock();
    /* o206: in-flight cap. A data segment that would push unacked
     * bytes past TCP_TXWIN is refused (not sent, snd_nxt untouched):
     * stop-and-wait callers heal via their 200-tick rewind, blast
     * loops (WS pump) break and retry next beat. */
    if(len && (tc.snd_nxt - tc.snd_una) + len > TCPREL_TXWIN){ net_rx_unlock(); return false; }
    u32 seq = tc.snd_nxt;
    /* Bookkeeping BEFORE the send: local (loopback) delivery is
     * synchronous, so the peer's reply is processed inside ip_send and
     * must already see the advanced snd_nxt. On send failure roll back;
     * callers retransmit. (O46) */
    u32 adv = len + ((flags & TF_SYN) ? 1u : 0u) + ((flags & TF_FIN) ? 1u : 0u);
    tc.snd_nxt += adv;
    bool ok = tcp_emit_locked(flags, data, len, seq, mac, is_loopback);
    if(!ok) tc.snd_nxt -= adv;
    else if(len) tcp_txr_record(data, len, seq);
    /* An ACK that actually went out satisfies a pending delayed ACK. */
    if(ok && (flags & TF_ACK)){ tc.ack_pend = false; tc.ack_cnt = 0; }
    net_rx_unlock();
    return ok;
}

/* ---------------- o206: TCP reliability helpers ----------------
 * Retention ring, RTT sampling, SACK scoreboard, RTO + delayed-ACK
 * pumps. All run under net_rx_lock (tcp_send / tcp_input_body /
 * net_poll); none sleeps. */

/* Record newly sent data [seq, seq+len) in the retention ring.
 * Re-sends of already-recorded bytes are idempotent (the caller's
 * 200-tick rewind re-sends the same range). A re-send overlapping
 * the RTT sample marks it retransmitted (Karn: never sample it). */
static void tcp_txr_record(const u8* data, u32 len, u32 seq){
    u32 end = seq + len;
    if(tc.txr_len == 0) tc.txr_base = seq;
    u32 have_end = tc.txr_base + tc.txr_len;
    if(seq >= tc.txr_base && end <= have_end){
        /* already recorded: a re-send */
        if(tc.rtt_pend && tcprel_before(seq, tc.rtt_seq + tc.rtt_len) && tcprel_before(tc.rtt_seq, end)) tc.rtt_retx = true;
        return;
    }
    if(seq == have_end && tc.txr_len + len <= sizeof(tc.txr)){
        kmemcpy(tc.txr + tc.txr_len, data, len);
        tc.txr_len += len;
    } else if(seq > have_end){
        /* Gap in the ring (sends are in order and rewinds re-send
         * recorded bytes, so this should not happen). Drop the record
         * rather than corrupt the ring; the segment is already on the
         * wire and the caller's retry covers its loss. */
        return;
    } else {
        /* Partial overlap: record only the new tail. */
        u32 tail = end - have_end;
        if(tc.txr_len + tail <= sizeof(tc.txr)){
            kmemcpy(tc.txr + tc.txr_len, data + (have_end - seq), tail);
            tc.txr_len += tail;
        }
    }
    /* Start an RTT sample on the first new segment while none is pending. */
    if(!tc.rtt_pend){
        tc.rtt_pend = true; tc.rtt_seq = seq; tc.rtt_len = len;
        tc.rtt_tick = (u32)sched_ticks_count(); tc.rtt_retx = false;
    }
    /* New data resets the duplicate-ACK counter (RFC 5681). */
    tc.dupacks = 0;
    /* Arm the RTO timer when the oldest unacked segment is first sent. */
    if(!tc.rto_armed){
        tc.rto_armed = true;
        tc.rto_deadline = sched_ticks_count() + (tc.rto_cur ? tc.rto_cur : TCPREL_RTO_INIT);
    }
}

/* Drop fully-ACKed bytes from the retention ring after snd_una moves
 * to new_una. */
static void tcp_txr_compact(u32 new_una){
    if(tc.txr_len == 0) return;
    if(!tcprel_after(new_una, tc.txr_base)) return;   /* nothing new ACKed in the ring */
    u32 drop = new_una - tc.txr_base;
    if(drop >= tc.txr_len){ tc.txr_len = 0; tc.txr_base = new_una; return; }
    for(u32 i = 0; i < tc.txr_len - drop; i++) tc.txr[i] = tc.txr[i + drop];
    tc.txr_base = new_una;
    tc.txr_len -= drop;
}

/* Drop SACK blocks that are now fully ACKed (end <= snd_una). */
static void tcp_sack_prune(void){
    int w = 0;
    for(int i = 0; i < tc.sack_n; i++){
        if(tcprel_after(tc.sack[i][1], tc.snd_una)){ tc.sack[w][0] = tc.sack[i][0]; tc.sack[w][1] = tc.sack[i][1]; w++; }
    }
    tc.sack_n = w;
}

/* Complete the pending RTT sample when its segment is fully ACKed. */
static void tcp_rtt_on_ack(u32 ack){
    if(!tc.rtt_pend) return;
    if(tcprel_before(ack, tc.rtt_seq + tc.rtt_len)) return;   /* not yet covered */
    if(!tc.rtt_retx){
        u32 rtt = (u32)sched_ticks_count() - tc.rtt_tick;
        tcprel_rtt_sample(&tc.srtt8, &tc.rttvar8, rtt);
        tc.rto_cur = tcprel_rto_calc(tc.srtt8, tc.rttvar8);
    }
    tc.rtt_pend = false;
}

/* (Re)arm the RTO timer after an ACK: if unacked data remains, the
 * timer restarts from now (the oldest remaining segment was sent
 * earlier, so this is generous, not aggressive); if all is ACKed,
 * disarm. */
static void tcp_rto_arm(void){
    if(tc.snd_una == tc.snd_nxt){ tc.rto_armed = false; tc.rto_deadline = 0; return; }
    tc.rto_armed = true;
    tc.rto_deadline = sched_ticks_count() + (tc.rto_cur ? tc.rto_cur : TCPREL_RTO_INIT);
}

/* Pick the first unacked, non-SACKed range to (re)transmit. Returns
 * false when everything unacked is already SACKed. */
static bool tcp_rtx_pick(u32* seq_out, u32* len_out){
    u32 s = tc.snd_una;
    for(;;){
        u32 end = 0;
        if(!tcprel_sack_in(tc.sack, tc.sack_n, s, &end)) break;
        s = end;
        if(!tcprel_before(s, tc.snd_nxt)) return false;
    }
    if(!tcprel_before(s, tc.snd_nxt)) return false;
    u32 n = tc.snd_nxt - s;
    u32 cap = tcp_seg_cap();
    if(n > cap) n = cap;
    /* Stop at the next SACK block start so we never retransmit
     * SACK-confirmed bytes. */
    for(int i = 0; i < tc.sack_n; i++){
        u32 bs = tc.sack[i][0];
        if(tcprel_after(bs, s) && !tcprel_after(bs, tc.snd_nxt)){
            u32 gap = bs - s;
            if(gap < n) n = gap;
        }
    }
    if(n == 0) return false;
    *seq_out = s; *len_out = n;
    return true;
}

/* (Re)transmit [seq, seq+len) from the retention ring without moving
 * snd_nxt and without re-recording. Call with net_rx_lock held. The
 * peer MAC resolve is an ARP-cache hit on an established connection
 * (o179 v4); a miss simply skips this retransmit cycle. */
static void tcp_rtx_send(u32 seq, u32 len){
    u32 off = seq - tc.txr_base;
    if(off + len > tc.txr_len) return;   /* not in the ring: give up quietly */
    if(tc.rtt_pend && tcprel_before(seq, tc.rtt_seq + tc.rtt_len) && tcprel_before(tc.rtt_seq, seq + len)) tc.rtt_retx = true;
    u8 mac[6]; bool is_loopback = false;
    if(!ip_resolve_hop(tc.dst_ip, mac, &is_loopback)) return;
    tcp_emit_locked(TF_PSH | TF_ACK, tc.txr + off, len, seq, mac, is_loopback);
}

/* 3 duplicate ACKs: retransmit the first unacked, non-SACKed segment. */
static void tcp_fast_rtx(void){
    u32 seq, len;
    if(!tcp_rtx_pick(&seq, &len)) return;   /* all unacked data is SACKed */
    tcp_rtx_send(seq, len);
    tc.dupacks = 0;
    serial_text("[TCP] FAST-RTX slot="); serial_hex32((u32)tc_cur);
    serial_text(" seq="); serial_hex32(seq);
    serial_text(" len="); serial_hex32(len); serial_text("\r\n");
}

/* o206: RTO pump, driven from net_poll (lock held). One pass over all
 * slots; a slot whose oldest unacked segment is past its deadline
 * retransmits it and backs off exponentially. */
static void tcp_rto_pump(void){
    u64 now = sched_ticks_count();
    for(int i = 0; i < TCP_SLOTS; i++){
        tconn_t* c = &tc_slots[i];
        if(!c->inuse || !c->active || c->state != 2 || c->fin_got || c->rst_got) continue;
        if(c->snd_una == c->snd_nxt) continue;
        if(!c->rto_armed || now < c->rto_deadline) continue;
        int saved = tc_cur; tc_cur = i;
        u32 seq, len;
        if(tcp_rtx_pick(&seq, &len)){
            tcp_rtx_send(seq, len);
            tc.rto_cur = tc.rto_cur ? tc.rto_cur * 2 : TCPREL_RTO_INIT * 2;
            if(tc.rto_cur > TCPREL_RTO_MAX) tc.rto_cur = TCPREL_RTO_MAX;
            tc.rto_deadline = now + tc.rto_cur;
            serial_text("[TCP] RTO slot="); serial_hex32((u32)i);
            serial_text(" seq="); serial_hex32(seq);
            serial_text(" len="); serial_hex32(len);
            serial_text(" rto="); serial_hex32(tc.rto_cur); serial_text("\r\n");
        } else {
            /* Everything unacked is SACKed: the peer has it all; wait
             * for the cumulative ACK (re-arm, no retransmit). */
            tc.rto_deadline = now + (tc.rto_cur ? tc.rto_cur : TCPREL_RTO_INIT);
        }
        tc_cur = saved;
    }
}

/* o206: delayed-ACK pump, driven from net_poll (lock held). Fires the
 * ACK for a slot whose delayed-ACK timer expired. */
static void tcp_ack_pump(void){
    u64 now = sched_ticks_count();
    for(int i = 0; i < TCP_SLOTS; i++){
        tconn_t* c = &tc_slots[i];
        if(!c->inuse || !c->active || c->state != 2 || !c->ack_pend) continue;
        if(now < c->ack_dl) continue;
        int saved = tc_cur; tc_cur = i;
        if(tcp_send(TF_ACK, 0, 0)){
            serial_text("[TCP] DACK slot="); serial_hex32((u32)i); serial_text("\r\n");
        }
        tc_cur = saved;
    }
}

/* o206: delayed ACK for an in-order data segment: arm the timer on
 * the first segment, send at once on the second. */
static void tcp_ack_maybe(void){
    if(!tc.ack_pend){
        tc.ack_pend = true;
        tc.ack_dl = sched_ticks_count() + TCPREL_DACK_TICKS;
        tc.ack_cnt = 1;
        return;
    }
    tc.ack_cnt++;
    if(tc.ack_cnt >= 2) tcp_send(TF_ACK, 0, 0);
}

/* Move OOO runs that now start at rcv_nxt into rxbuf, in order. */
static void tcp_ooo_drain(void){
    /* o206-fix: prune stale runs first. A run whose data arrived again
     * via the in-order path (the peer retransmitted a SACKed range)
     * is a duplicate: drop it entirely if it ends at or below
     * rcv_nxt, or trim its covered prefix. Without this the run is
     * advertised as a SACK block forever and its slot never frees. */
    for(int i = 0; i < TCPREL_OOO_RUNS; i++){
        if(!tc.ooo[i].len) continue;
        u32 end = tc.ooo[i].seq + tc.ooo[i].len;
        if(!seq_after(end, tc.rcv_nxt)){
            serial_text("[TCP] OOO-PRUNE slot="); serial_hex32((u32)tc_cur);
            serial_text(" seq="); serial_hex32(tc.ooo[i].seq);
            serial_text(" len="); serial_hex32(tc.ooo[i].len); serial_text("\r\n");
            tc.ooo[i].seq = 0; tc.ooo[i].len = 0;
        } else if(seq_before(tc.ooo[i].seq, tc.rcv_nxt)){
            u32 cut = tc.rcv_nxt - tc.ooo[i].seq;
            for(u32 k = 0; k < tc.ooo[i].len - cut; k++) tc.ooo_data[i][k] = tc.ooo_data[i][k + cut];
            tc.ooo[i].seq = tc.rcv_nxt;
            tc.ooo[i].len -= cut;
        }
    }
    for(;;){
        int hit = -1;
        for(int i = 0; i < TCPREL_OOO_RUNS; i++){
            if(tc.ooo[i].len && tc.ooo[i].seq == tc.rcv_nxt){ hit = i; break; }
        }
        if(hit < 0) break;
        u32 space = sizeof(tc.rxbuf) - tc.rxlen;
        if(space == 0) break;
        u32 n = tc.ooo[hit].len > space ? space : tc.ooo[hit].len;
        kmemcpy(tc.rxbuf + tc.rxlen, tc.ooo_data[hit], n);
        tc.rxlen += n;
        tc.rcv_nxt += n;
        if(n == tc.ooo[hit].len){ tc.ooo[hit].seq = 0; tc.ooo[hit].len = 0; }
        else {
            for(u32 k = 0; k < tc.ooo[hit].len - n; k++) tc.ooo_data[hit][k] = tc.ooo_data[hit][k + n];
            tc.ooo[hit].seq += n;
            tc.ooo[hit].len -= n;
        }
    }
    tc.ooo_n = tcprel_ooo_count(tc.ooo);
}

/* o206: parse SYN options (MSS kind 2, window scale kind 3) from a
 * SYN / SYN-ACK segment. Records the peer's MSS/WSCALE (MSS must be
 * sane, >= 64) and prints [TCP] PEER once per connection. */
static void tcp_parse_syn_opts(const u8* body, u32 blen){
    u32 hlen = ((body[12] >> 4) & 0xF) * 4;
    if(hlen < 20 || hlen > blen) return;
    u32 i = 20;
    while(i < hlen){
        u8 kind = body[i];
        if(kind == 0) break;
        if(kind == 1){ i++; continue; }
        if(i + 1 >= hlen) break;
        u8 klen = body[i + 1];
        if(klen < 2 || i + klen > hlen) break;
        if(kind == 2 && klen == 4){
            u16 m = get16(body + i + 2);
            if(m >= 64) tc.peer_mss = m;
        } else if(kind == 3 && klen == 3){
            tc.peer_ws = body[i + 2];
        } else if(kind == 4 && klen == 2){
            tc.peer_sack = 1;
        }
        i += klen;
    }
    serial_text("[TCP] PEER slot="); serial_hex32((u32)tc_cur);
    serial_text(" mss="); serial_hex32(tc.peer_mss);
    serial_text(" ws="); serial_hex32(tc.peer_ws);
    serial_text(" sack="); serial_hex32(tc.peer_sack); serial_text("\r\n");
}

/* o206: parse SACK blocks (kind 5) from an incoming segment into the
 * scoreboard. */
static void tcp_parse_sack(const u8* body, u32 hlen){
    u32 i = 20;
    while(i < hlen){
        u8 kind = body[i];
        if(kind == 0) break;
        if(kind == 1){ i++; continue; }
        if(i + 1 >= hlen) break;
        u8 klen = body[i + 1];
        if(klen < 2 || i + klen > hlen) break;
        if(kind == 5 && klen >= 10){
            int nb = (klen - 2) / 8;
            for(int k = 0; k < nb; k++){
                u32 s = get32(body + i + 2 + 8 * k);
                u32 e = get32(body + i + 6 + 8 * k);
                tc.sack_n = tcprel_sack_add(tc.sack, tc.sack_n, s, e);
            }
            serial_text("[TCP] SACK-RX slot="); serial_hex32((u32)tc_cur);
            serial_text(" n="); serial_hex32((u32)nb); serial_text("\r\n");
        }
        i += klen;
    }
}

static void tcp_input_body(u32 src, const u8* body, u32 blen);

/* O44 demux: find the live connection this segment belongs to (peer ip,
 * peer port, local port) and process it with that slot current. If no
 * live connection matches, answer RST so the peer stops retransmitting
 * (the pre-O44 stray-segment behavior, which keyed on the singleton). */
void net_tcp_input(u32 src, const u8* body, u32 blen){
    if(blen >= 20){
        u16 sp = get16(body + 0), dp = get16(body + 2);
        for(int i = 0; i < TCP_SLOTS; i++){
            tconn_t* c = &tc_slots[i];
            if(c->inuse && c->active && c->dst_ip == src && c->dst_port == sp && c->src_port == dp){
                int saved = tc_cur; tc_cur = i;
                tcp_input_body(src, body, blen);
                tc_cur = saved;
                return;
            }
        }
        /* O46: a pure SYN to a listening port spawns a server connection
         * in a free slot (SYN-RCVD); its final ACK arrives via the normal
         * connection match above and completes it in tcp_input_body. */
        if((body[13] & (TF_SYN | TF_ACK)) == TF_SYN){
            for(int i = 0; i < TCP_SLOTS; i++){
                tconn_t* L = &tc_slots[i];
                if(L->inuse && L->listening && L->lport == dp){
                    for(int j = 1; j < TCP_SLOTS; j++){
                        if(!tc_slots[j].inuse){
                            int saved = tc_cur; tc_cur = j;
                            kmemset(&tc, 0, sizeof(tconn_t));
                            tc.inuse = true; tc.active = true; tc.state = 3;
                            tc.dst_ip = src; tc.dst_port = sp; tc.src_port = dp;
                            tc.rcv_nxt = get32(body + 4) + 1;
                            u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761ULL);
                            tc.snd_una = iss; tc.snd_nxt = iss;
                            tc.pend = true; tc.listener = i;
                            tcp_parse_syn_opts(body, blen);   /* o206: peer MSS/WSCALE from the SYN */
                            tcp_send(TF_SYN | TF_ACK, 0, 0);
                            tc_cur = saved;
                            return;
                        }
                    }
                    return;   /* table full: drop, the peer retransmits */
                }
            }
        }
        if(!(body[13] & TF_RST)){
            static u8 seg[40]; u32 hlen = ((body[12] >> 4) & 0xF) * 4; if(hlen < 20 || hlen > blen) hlen = 20;
            u32 pay = blen - hlen;
            u32 ack = get32(body + 4) + pay + ((body[13] & TF_SYN) ? 1 : 0) + ((body[13] & TF_FIN) ? 1 : 0);
            put16(seg + 0, get16(body + 2)); put16(seg + 2, get16(body + 0));
            put32(seg + 4, get32(body + 8)); put32(seg + 8, ack);
            seg[12] = 5 << 4; seg[13] = TF_RST | TF_ACK;
            put16(seg + 14, 0); put16(seg + 16, 0); put16(seg + 18, 0);
            put16(seg + 16, tcp_checksum(my_ip, src, seg, 20));
            ip_send(src, 6, seg, 20);
        }
    }
}

static void tcp_input_body(u32 src, const u8* body, u32 blen){
    if(src != tc.dst_ip || blen < 20) return;
    if(get16(body + 0) != tc.dst_port || get16(body + 2) != tc.src_port) return;
    u32 hlen = ((body[12] >> 4) & 0xF) * 4;
    if(hlen < 20 || hlen > blen) return;
    u32 seq = get32(body + 4), ack = get32(body + 8);
    u8 flags = body[13];
    const u8* pay = body + hlen; u32 plen = blen - hlen;
    if(flags & TF_RST){ tc.rst_got = true; tc.fin_got = true; return; }
    if(tc.state == 1){                                    /* SYN-SENT */
        if((flags & (TF_SYN | TF_ACK)) == (TF_SYN | TF_ACK) && ack == tc.snd_nxt){
            tcp_parse_syn_opts(body, blen);   /* o206: peer MSS/WSCALE */
            tc.rcv_nxt = seq + 1; tc.snd_una = ack; tc.state = 2;
            tcp_send(TF_ACK, 0, 0);
        }
        return;
    }
    if(tc.state == 3){                                    /* SYN-RCVD (O46) */
        if((flags & TF_ACK) && ack == tc.snd_nxt && seq == tc.rcv_nxt){ tc.state = 2; tc.snd_una = ack; }
        else return;
    }
    if(tc.state != 2) return;
    /* o206: RX drop hook (test-only): the whole segment is lost, data
     * and its ACK alike; the peer retransmits. */
    if(plen && tcp_drop_rx > 0 && !seq_before(seq, tc.rcv_nxt)){
        /* o206-fix: only drop NEW segments (seq >= rcv_nxt). A
         * retransmit of already-received data must not consume the
         * counter (same reason as the TX hook, Q1). */
        tcp_drop_rx--;
        serial_text("[TCP] DROP rx slot="); serial_hex32((u32)tc_cur);
        serial_text(" seq="); serial_hex32(seq);
        serial_text(" len="); serial_hex32(plen);
        serial_text(" left="); serial_hex32(tcp_drop_rx); serial_text("\r\n");
        return;
    }
    if(hlen > 20) tcp_parse_sack(body, hlen);   /* o206: SACK scoreboard */
    /* o206: ACK processing: advance snd_una (compact the ring, prune
     * SACK, complete the RTT sample, re-arm the RTO) or count a
     * duplicate ACK toward fast retransmit. */
    if(flags & TF_ACK && seq_after(ack, tc.snd_una) && !seq_after(ack, tc.snd_nxt)){
        tc.snd_una = ack;
        tc.dupacks = 0;
        tcp_txr_compact(ack);
        tcp_sack_prune();
        tcp_rtt_on_ack(ack);
        tcp_rto_arm();
    } else if((flags & TF_ACK) && ack == tc.snd_una && tc.snd_una != tc.snd_nxt && !tc.fin_got){
        if(tc.dupacks < 255) tc.dupacks++;
        if(tc.dupacks == 3) tcp_fast_rtx();
    }
    if(plen){
        if(seq == tc.rcv_nxt){
            u32 space = sizeof(tcp_rxbuf) - tcp_rxlen;
            u32 n = plen > space ? space : plen;
            kmemcpy(tcp_rxbuf + tcp_rxlen, pay, n); tcp_rxlen += n;
            tc.rcv_nxt += n;   /* only what we kept: the rest is retransmitted (O14) */
            tcp_ooo_drain();   /* o206: deliver buffered runs that now line up */
            tcp_ack_maybe();   /* o206: delayed ACK (2nd segment or 40ms) */
        } else if(seq_before(seq, tc.rcv_nxt)){          /* retransmission overlap */
            u32 overlap = tc.rcv_nxt - seq;
            if(plen > overlap){
                u32 fresh = plen - overlap;
                u32 space = sizeof(tcp_rxbuf) - tcp_rxlen;
                u32 n = fresh > space ? space : fresh;
                kmemcpy(tcp_rxbuf + tcp_rxlen, pay + overlap, n); tcp_rxlen += n;
                tc.rcv_nxt += n;   /* only what we kept (O14) */
                tcp_ooo_drain();
            }
            tcp_send(TF_ACK, 0, 0);
        } else {
            /* o206: out of order: buffer it (was: drop) and ACK at
             * once carrying the SACK blocks. */
            int nr = tcprel_ooo_add(tc.ooo, tc.ooo_data, seq, pay, plen);
            if(nr >= 0){
                tc.ooo_n = nr;
                serial_text("[TCP] OOO slot="); serial_hex32((u32)tc_cur);
                serial_text(" seq="); serial_hex32(seq);
                serial_text(" len="); serial_hex32(plen);
                serial_text(" runs="); serial_hex32((u32)nr); serial_text("\r\n");
            }
            tcp_send(TF_ACK, 0, 0);
        }
    }
    if(flags & TF_FIN){
        u32 fin_at = seq + plen;
        if(fin_at == tc.rcv_nxt){ tc.rcv_nxt++; tc.fin_got = true; tcp_send(TF_ACK, 0, 0); }
        else if(fin_at + 1 == tc.rcv_nxt){ tc.fin_got = true; tcp_send(TF_ACK, 0, 0); }   /* duplicate FIN: re-ACK */
        else tcp_send(TF_ACK, 0, 0);
    }
}

static void tcp_pump(u64 ticks){
    u64 end = sched_ticks_count() + ticks;
    while(sched_ticks_count() < end){ net_poll(); thread_sleep_ticks(1); }
}

/* ---------------- o207: per-origin connection pool ----------------
 * Sequential reuse only (one exchange in flight at a time under
 * net_busy): a finished HTTP/1.1 response whose boundary is known
 * (Content-Length / chunked terminator) and which did not say
 * "Connection: close" leaves its TCP slot ESTABLISHED in this table;
 * the next request to the same (host, port, scheme) reuses it with
 * no DNS, no SYN, no new slot. https is NOT pooled in this step
 * (TLS session reuse is o212/o214; the two are different things).
 *
 * Lock discipline: the table is touched only while holding net_busy
 * (sync path) or net_busy + net_rx_lock (pumps); pool_peek() is the
 * one lock-free read (async/dl Part A hint) and its result is ALWAYS
 * re-validated by pool_lookup() under net_busy before use -- a torn
 * hint only costs a beat. No periodic TCP keepalive probes in this
 * step: staleness is handled by validation-on-reuse + stale-retry +
 * the 60 s idle TTL below. net_busy is NOT split into per-connection
 * locks here (o204 section 4.1 suggestion deferred to o210/o211,
 * where true multiplexing needs it). */
#define NET_POOL_MAX 6
#define NET_POOL_PER_HOST 2
#define NET_POOL_IDLE_TTL 6000u   /* ticks: 60 s idle -> evict at lookup */
#define NET_POOL_MAGIC 0x504F4F4Cu   /* "POOL" */
typedef struct {
    bool used;
    char host[96];
    u32 ip; u16 port; u8 scheme;   /* scheme 0=http, 1=https (reserved) */
    int slot;
    u64 last_used;
    bool in_use;
} pool_ent_t;
static pool_ent_t pool_tab[NET_POOL_MAX];
static u32 pool_magic;
static void pool_ensure(void){
    if(pool_magic != NET_POOL_MAGIC){
        kmemset(pool_tab, 0, sizeof(pool_tab));
        pool_magic = NET_POOL_MAGIC;
    }
}
static int pool_streq(const char *a, const char *b){
    while(*a && *a == *b){ a++; b++; }
    return *a == *b;
}
/* Close a pooled slot's TCP (FIN best-effort) and wipe it. Caller
 * must have the slot out of every pump's hands (in_use==false). */
static void pool_close_slot(int slot){
    if(slot <= 0 || slot >= TCP_SLOTS || !tc_slots[slot].inuse) return;
    int sv = tc_cur; tc_cur = slot;
    if(tc.active && tc.state == 2 && !tc.rst_got) tcp_send(TF_FIN | TF_ACK, 0, 0);
    tc_cur = sv;
    kmemset(&tc_slots[slot], 0, sizeof(tconn_t));
}
/* Drop one entry by index (close its slot). */
static void pool_drop_idx(int i){
    if(i < 0 || i >= NET_POOL_MAX || !pool_tab[i].used) return;
    serial_text("[POOL] evict host="); serial_text(pool_tab[i].host);
    serial_text(" slot="); serial_hex32((u32)pool_tab[i].slot); serial_text("\r\n");
    pool_close_slot(pool_tab[i].slot);
    kmemset(&pool_tab[i], 0, sizeof(pool_ent_t));
}
/* Forget the entry for a slot without touching the wire (teardown
 * paths already FIN + wipe the slot themselves). */
static void pool_forget(int slot){
    pool_ensure();
    for(int i = 0; i < NET_POOL_MAX; i++)
        if(pool_tab[i].used && pool_tab[i].slot == slot) kmemset(&pool_tab[i], 0, sizeof(pool_ent_t));
}
/* Evict the least-recently-used idle entry; returns its slot or -1. */
static int pool_evict_lru(void){
    pool_ensure();
    int bi = -1; u64 best = ~(u64)0;
    for(int i = 0; i < NET_POOL_MAX; i++){
        if(pool_tab[i].used && !pool_tab[i].in_use && pool_tab[i].last_used < best){ best = pool_tab[i].last_used; bi = i; }
    }
    if(bi < 0) return -1;
    int slot = pool_tab[bi].slot;
    pool_drop_idx(bi);
    return slot;
}
/* Validate a pooled slot is still a live, empty, idle connection. */
static bool pool_slot_ok(int slot){
    if(slot <= 0 || slot >= TCP_SLOTS) return false;
    tconn_t *c = &tc_slots[slot];
    if(!c->inuse || !c->active || c->state != 2) return false;
    if(c->fin_got || c->rst_got) return false;
    if(c->rxlen || c->rdpos) return false;   /* unread bytes: stale tail */
    if(c->snd_una != c->snd_nxt) return false;  /* data still in flight */
    if(c->ooo_n) return false;
    return true;
}
/* Authoritative lookup (caller holds net_busy). Returns the slot or
 * -1. A hit marks the entry in_use. Stale/TTL-expired entries are
 * evicted here, so the caller never sees a dead slot. */
static int pool_lookup(const char *host, u16 port, u32 *ip_out){
    pool_ensure();
    u64 now = sched_ticks_count();
    for(int i = 0; i < NET_POOL_MAX; i++){
        if(!pool_tab[i].used || pool_tab[i].scheme != 0) continue;
        if(pool_tab[i].port != port || !pool_streq(pool_tab[i].host, host)) continue;
        if(pool_tab[i].in_use) continue;   /* o207-fix2: owned by a live transfer; NEVER evict it. A streaming slot legitimately fails pool_slot_ok (rxlen>0, data in flight) and may outlive the idle TTL — evicting it FINs a live transfer mid-body, and the freed ephemeral port can then be re-taken by the next fresh connect, letting the peer's in-flight bytes demux into the wrong connection (run2 boot5: err beacon's drain drowned in 521,280 bytes of big.bin body; download retry starved). Only the owning record's teardown may close its slot. */
        if(now - pool_tab[i].last_used > NET_POOL_IDLE_TTL){ pool_drop_idx(i); continue; }
        if(!pool_slot_ok(pool_tab[i].slot)){ pool_drop_idx(i); continue; }
        if(ip_out) *ip_out = pool_tab[i].ip;
        pool_tab[i].in_use = true;
        serial_text("[POOL] reuse host="); serial_text(host);
        serial_text(" slot="); serial_hex32((u32)pool_tab[i].slot); serial_text("\r\n");
        return pool_tab[i].slot;
    }
    return -1;
}
/* Lock-free hint for async/dl Part A (DNS skip). Returns 1 and the
 * IP when an entry exists; the caller MUST re-validate with
 * pool_lookup() under net_busy before using the slot. */
static bool pool_peek(const char *host, u16 port, u32 *ip_out){
    pool_ensure();
    for(int i = 0; i < NET_POOL_MAX; i++){
        if(!pool_tab[i].used || pool_tab[i].scheme != 0) continue;
        if(pool_tab[i].port != port || !pool_streq(pool_tab[i].host, host)) continue;
        *ip_out = pool_tab[i].ip;
        return true;
    }
    return false;
}
/* Register a fresh connection after a keep-alive-eligible response.
 * Evicts the LRU entry of the same host when the per-host cap is
 * hit, else the global LRU when the table is full. The new entry
 * starts idle (the request that built it is already done). */
static void pool_register(const char *host, u32 ip, u16 port, int slot){
    pool_ensure();
    int same = 0;
    for(int i = 0; i < NET_POOL_MAX; i++)
        if(pool_tab[i].used && pool_tab[i].scheme == 0 && pool_tab[i].port == port && pool_streq(pool_tab[i].host, host)) same++;
    if(same >= NET_POOL_PER_HOST){
        int bi = -1; u64 best = ~(u64)0;
        for(int i = 0; i < NET_POOL_MAX; i++)
            if(pool_tab[i].used && !pool_tab[i].in_use && pool_tab[i].scheme == 0 && pool_tab[i].port == port && pool_streq(pool_tab[i].host, host) && pool_tab[i].last_used < best){ best = pool_tab[i].last_used; bi = i; }
        if(bi >= 0) pool_drop_idx(bi);
    }
    int free_i = -1;
    for(int i = 0; i < NET_POOL_MAX; i++) if(!pool_tab[i].used){ free_i = i; break; }
    if(free_i < 0){ (void)pool_evict_lru(); for(int i = 0; i < NET_POOL_MAX; i++) if(!pool_tab[i].used){ free_i = i; break; } }
    if(free_i < 0) return;   /* table full of in-use entries: don't pool */
    pool_tab[free_i].used = true;
    { int k = 0; while(host[k] && k + 1 < 96){ pool_tab[free_i].host[k] = host[k]; k++; } pool_tab[free_i].host[k] = 0; }
    pool_tab[free_i].ip = ip; pool_tab[free_i].port = port; pool_tab[free_i].scheme = 0;
    pool_tab[free_i].slot = slot; pool_tab[free_i].last_used = sched_ticks_count(); pool_tab[free_i].in_use = false;
    serial_text("[POOL] new host="); serial_text(host);
    serial_text(" slot="); serial_hex32((u32)slot); serial_text("\r\n");
}
/* Return a slot to the pool after a keep-alive-eligible response:
 * mark the existing entry idle, or register a fresh one. */
static void pool_keep(int slot, const char *host, u32 ip, u16 port){
    pool_ensure();
    for(int i = 0; i < NET_POOL_MAX; i++){
        if(pool_tab[i].used && pool_tab[i].slot == slot){
            pool_tab[i].in_use = false;
            pool_tab[i].last_used = sched_ticks_count();
            serial_text("[POOL] keep host="); serial_text(pool_tab[i].host);
            serial_text(" slot="); serial_hex32((u32)slot); serial_text("\r\n");
            return;
        }
    }
    pool_register(host, ip, port, slot);
}
/* Drop a slot from the pool, closing its TCP. No entry -> still
 * close+wipe the slot (fresh slot that failed mid-request). Slot 0
 * (legacy singleton) is never touched. */
static void pool_drop(int slot){
    pool_ensure();
    for(int i = 0; i < NET_POOL_MAX; i++){
        if(pool_tab[i].used && pool_tab[i].slot == slot){ pool_drop_idx(i); return; }
    }
    pool_close_slot(slot);
}

/* ---------------- raw TCP session (O32, for IMAP etc.) --------------
 * One session at a time, guarded by net_busy like HTTP. Read consumes
 * from the connection's receive buffer. */
bool net_tcp_connect(u32 ip, u16 port){
    if(!present || net_busy) return false;
    net_busy = true;
    kmemset(&tc, 0, sizeof(tc));
    tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = ip; tc.dst_port = port;
    tc.src_port = tcp_sport_counter++; if(tcp_sport_counter > 60000) tcp_sport_counter = 50000;
    u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
    tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
    tcp_rxlen = 0; tcp_rdpos = 0; tc.fin_got = false; tc.rst_got = false;
    bool connected = false;
    for(int attempt = 0; attempt < 3 && !connected; attempt++){
        tc.snd_nxt = iss;
        tcp_send(TF_SYN, 0, 0);
        u64 dl = sched_ticks_count() + 250;
        while(tc.state != 2 && !tc.rst_got && sched_ticks_count() < dl){ net_poll(); thread_sleep_ticks(1); }
        connected = (tc.state == 2);
    }
    if(!connected){ tc.active = false; net_busy = false; return false; }
    return true;
}
bool net_tcp_send(const u8* data, u32 len){
    if(!tc.active || tc.state != 2 || tc.rst_got) return false;
    /* Chunked: tcp_send's segment buffer holds ~1580 bytes and drops
     * oversize sends wholesale (snd_nxt never advances, so the caller
     * would wait out a phantom ACK). O32's IMAP lines never hit this;
     * TLS records do. Send <=1400-byte segments, each ACK-awaited with
     * one retransmit, like the HTTP path. */
    u32 off = 0;
    while(off < len){
        u32 n = len - off > tcp_seg_cap() ? tcp_seg_cap() : len - off;
        u32 seq = tc.snd_nxt;
        tcp_send(TF_PSH | TF_ACK, data + off, n);
        u64 dl = sched_ticks_count() + 200;
        while(seq_before(tc.snd_una, seq + n) && !tc.fin_got && !tc.rst_got && sched_ticks_count() < dl){ net_poll(); thread_sleep_ticks(1); }
        if(seq_before(tc.snd_una, seq + n) && !tc.fin_got){
            if(tc.rst_got) return false;
            tc.snd_nxt = seq; tcp_send(TF_PSH | TF_ACK, data + off, n);
            dl = sched_ticks_count() + 200;
            while(seq_before(tc.snd_una, seq + n) && !tc.fin_got && !tc.rst_got && sched_ticks_count() < dl){ net_poll(); thread_sleep_ticks(1); }
            if(seq_before(tc.snd_una, seq + n) && !tc.fin_got) return false;
        }
        off += n;
    }
    return true;
}
int net_tcp_read(u8* out, u32 cap, u32 timeout_ticks){
    if(!tc.active) return -1;
    u64 dl = sched_ticks_count() + timeout_ticks;
    while(tcp_rdpos >= tcp_rxlen){
        if(tc.rst_got) return -1;
        if(tc.fin_got) return 0;
        if(sched_ticks_count() >= dl) return 0;
        net_poll(); thread_sleep_ticks(1);
    }
    /* o179: copy+compact atomically vs concurrent appends (the wait
       loop above only polls, it takes no lock). */
    net_rx_lock();
    u32 n = tcp_rxlen - tcp_rdpos; if(n > cap) n = cap;
    for(u32 i = 0; i < n; i++) out[i] = tcp_rxbuf[tcp_rdpos + i];
    tcp_rdpos += n;
    /* o99: the rx buffer is linear, not a ring - without recycling, a
       stream dies after 16 KiB total (rxlen pins at the cap and no
       further segment ever fits; legacy request/response flows never
       noticed because they close per response). Reset once drained,
       compact when full so retransmissions can land. Runs in the
       same no-sleep section as the copy, like the input appends. */
    if(tcp_rdpos >= tcp_rxlen){ tcp_rdpos = 0; tcp_rxlen = 0; }
    else if(tcp_rxlen >= sizeof(tcp_rxbuf) && tcp_rdpos){
        u32 left = tcp_rxlen - tcp_rdpos;
        for(u32 i = 0; i < left; i++) tcp_rxbuf[i] = tcp_rxbuf[tcp_rdpos + i];
        tcp_rxlen = left; tcp_rdpos = 0;
    }
    net_rx_unlock();
    /* o205: window update after consume (reopens the advertised window). */
    if(n > 0) tcp_send(TF_ACK, 0, 0);
    return (int)n;
}
void net_tcp_close(void){
    if(tc.active && tc.state == 2 && !tc.rst_got){ tcp_send(TF_FIN | TF_ACK, 0, 0); tcp_pump(20); }
    tc.active = false; tc.state = 0;
    net_busy = false;
}

/* ---------------- O44: per-connection API for lx sockets -------------
 * Slots 1..TCP_SLOTS-1 belong to Linux-process sockets; slot 0 stays the
 * legacy singleton. Each op saves/restores tc_cur and holds net_busy
 * across its pump sections (the same discipline legacy flows use), so a
 * legacy flow can never start while a slot switch is live, and two lx
 * ops serialize on net_busy; their loops are deadline-bounded, so the
 * wait always ends. */
static bool lx_net_lock(void){
    u64 dl = sched_ticks_count() + 500;
    while(net_busy){
        if(sched_ticks_count() >= dl) return false;
        thread_sleep_ticks(1);   /* o90: sleep, don't yield-spin */
    }
    net_busy = true;
    return true;
}
static void ws_consume_slot(int slot, u32 n);  /* defined in the WS section below */
int net_tcp_slot_alloc(void){
    for(int i = 1; i < TCP_SLOTS; i++){
        if(!tc_slots[i].inuse){
            kmemset(&tc_slots[i], 0, sizeof(tconn_t));
            tc_slots[i].inuse = true; tc_slots[i].refs = 1;
            return i;
        }
    }
    /* o207: no free slot: reclaim the LRU idle pooled connection
     * instead of failing the caller (the pool never starves WS /
     * media / download / LX allocation). Eviction only sends a FIN
     * and touches memory -- no sleep, safe in any caller context. */
    int s = pool_evict_lru();
    if(s > 0){
        kmemset(&tc_slots[s], 0, sizeof(tconn_t));
        tc_slots[s].inuse = true; tc_slots[s].refs = 1;
        return s;
    }
    return -1;
}
void net_tcp_slot_ref(int idx){
    if(idx > 0 && idx < TCP_SLOTS && tc_slots[idx].inuse) tc_slots[idx].refs++;
}
bool net_tcp_conn_connect(int idx, u32 ip, u16 port){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse || !present) return false;
    int saved = tc_cur; tc_cur = idx;
    kmemset(&tc, 0, sizeof(tc));
    tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = ip; tc.dst_port = port;
    tc.src_port = tcp_sport_counter++; if(tcp_sport_counter > 60000) tcp_sport_counter = 50000;
    u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
    tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
    bool connected = false;
    for(int attempt = 0; attempt < 3 && !connected; attempt++){
        tc.snd_nxt = iss;
        tcp_send(TF_SYN, 0, 0);
        u64 dl = sched_ticks_count() + 250;
        while(tc.state != 2 && !tc.rst_got && sched_ticks_count() < dl){ net_poll(); thread_sleep_ticks(1); }
        connected = (tc.state == 2);
    }
    if(!connected){ tc.active = false; tc.state = 0; }
    tc_cur = saved;
    net_busy = false;
    return connected;
}
bool net_tcp_conn_send(int idx, const u8* data, u32 len){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return false;
    if(!lx_net_lock()) return false;
    int saved = tc_cur; tc_cur = idx;
    bool r = net_tcp_send(data, len);
    tc_cur = saved;
    net_busy = false;
    return r;
}
int net_tcp_conn_read(int idx, u8* out, u32 cap, u32 timeout_ticks){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return -1;
    if(!lx_net_lock()) return -1;
    int saved = tc_cur; tc_cur = idx;
    int r = net_tcp_read(out, cap, timeout_ticks);
    tc_cur = saved;
    net_busy = false;
    return r;
}
/* o188: non-blocking slot I/O for the wss:// pump (Part B). The
 * caller holds net_rx_lock (and net_busy via the pump's
 * test-and-set) and must NOT sleep: these only touch the slot's
 * rxbuf (front-memmove consume, like the WS pump's ws_consume_slot
 * -- NOT the rdpos cursor net_tcp_read uses, which the pump does
 * not account for) and tcp_send. */
int net_tcp_slot_read_nb(int idx, u8 *out, u32 cap){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return -1;
    tconn_t *c = &tc_slots[idx];
    if(!c->active || c->rst_got) return -1;
    u32 n = c->rxlen; if(n > cap) n = cap;
    for(u32 i = 0; i < n; i++) out[i] = c->rxbuf[i];
    ws_consume_slot(idx, n);
    /* o205: window update after consume (wss path; caller holds net_rx_lock). */
    if(n > 0){ int saved = tc_cur; tc_cur = idx; tcp_send(TF_ACK, 0, 0); tc_cur = saved; }
    return (int)n;
}
bool net_tcp_slot_send_nb(int idx, const u8 *data, u32 len){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return false;
    int saved = tc_cur; tc_cur = idx;
    if(!tc.active || tc.state != 2 || tc.rst_got){ tc_cur = saved; return false; }
    u32 off = 0;
    while(off < len){
        u32 n = len - off > tcp_seg_cap() ? tcp_seg_cap() : len - off;
        /* o206: tcp_send refuses when the in-flight cap is hit; the
         * WS pump checks room before calling (so this is unreachable
         * on that path) and the handshake flights are small. A false
         * here propagates to tls_sess_write, which closes the session
         * -- the honest failure when the peer has stopped ACKing. */
        if(!tcp_send(TF_PSH | TF_ACK, data + off, n)){ tc_cur = saved; return false; }
        if(tc.rst_got){ tc_cur = saved; return false; }
        off += n;
    }
    tc_cur = saved;
    return true;
}
void net_tcp_conn_close(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return;
    if(!lx_net_lock()){ tc_slots[idx].active = false; tc_slots[idx].state = 0; return; }
    int saved = tc_cur; tc_cur = idx;
    if(tc.active && tc.state == 2 && !tc.rst_got){ tcp_send(TF_FIN | TF_ACK, 0, 0); tcp_pump(20); }
    tc.active = false; tc.state = 0;
    tc_cur = saved;
    net_busy = false;
}
void net_tcp_slot_free(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return;
    if(tc_slots[idx].refs > 0){ tc_slots[idx].refs--; if(tc_slots[idx].refs > 0) return; }
    if(tc_slots[idx].active) net_tcp_conn_close(idx);
    tc_slots[idx].inuse = false;
    tc_slots[idx].listening = false; tc_slots[idx].lport = 0;
    tc_slots[idx].pend = false; tc_slots[idx].listener = 0;
}

/* ---------------- O46: TCP server side for lx processes -------------- */
bool net_tcp_slot_bind(int idx, u16 port){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return false;
    for(int i = 1; i < TCP_SLOTS; i++)
        if(i != idx && tc_slots[i].inuse && tc_slots[i].listening && tc_slots[i].lport == port) return false;
    tc_slots[idx].lport = port;
    return true;
}
bool net_tcp_slot_listen(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse || !tc_slots[idx].lport) return false;
    tc_slots[idx].listening = true;
    return true;
}
int net_tcp_slot_accept(int idx, u32 timeout_ticks){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].listening) return -1;
    u64 dl = sched_ticks_count() + timeout_ticks;
    for(;;){
        for(int j = 1; j < TCP_SLOTS; j++){
            tconn_t* c = &tc_slots[j];
            if(c->inuse && c->pend && c->listener == idx){
                if(c->rst_got){ kmemset(c, 0, sizeof(tconn_t)); continue; }
                if(c->state == 2){ c->pend = false; c->refs = 1; return j; }
            }
        }
        if(sched_ticks_count() >= dl) return -1;
        net_poll(); thread_sleep_ticks(1);
    }
}
bool net_tcp_slot_acceptable(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].listening) return false;
    for(int j = 1; j < TCP_SLOTS; j++){
        tconn_t* c = &tc_slots[j];
        if(c->inuse && c->pend && c->listener == idx && c->state == 2) return true;
    }
    return false;
}
/* O52: is any connection slot listening on this local port? (The Geph
   supervisor reads SOCKS5 readiness off the listener's existence —
   no probe connection is ever made.) */
bool net_tcp_any_listen(u16 port){
    for(int i = 1; i < TCP_SLOTS; i++)
        if(tc_slots[i].inuse && tc_slots[i].listening && tc_slots[i].lport == port) return true;
    return false;
}
bool net_tcp_conn_peer(int idx, u32* ip, u16* port){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return false;
    *ip = tc_slots[idx].dst_ip; *port = tc_slots[idx].dst_port;
    return true;
}
u16 net_tcp_slot_lport(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return 0;
    return tc_slots[idx].lport;
}
bool net_tcp_conn_readable(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return false;
    tconn_t* c = &tc_slots[idx];
    return c->rdpos < c->rxlen || c->fin_got || c->rst_got;
}
/* o225: net_tcp_read reports a spent wait and a peer FIN with the
 * same 0; this tells them apart. Sound because net_tcp_read only
 * returns 0 once the receive buffer is drained (rdpos >= rxlen),
 * so a set fin_got at that point is a true EOF, and data that races
 * in afterwards is picked up by the caller's next chunk. */
bool net_tcp_conn_fin(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return false;
    return tc_slots[idx].fin_got;
}
void net_tcp_conn_set_rcvtimeo(int idx, u32 ticks){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return;
    tc_slots[idx].rcvtimeo = ticks;
}
u32 net_tcp_conn_rcvtimeo(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return 0;
    return tc_slots[idx].rcvtimeo;
}
bool net_tcp_conn_established(int idx){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return false;
    return tc_slots[idx].active && tc_slots[idx].state == 2;
}

/* ---------------- HTTP ---------------- */
static bool host_is_ip(const char* h, u32* ip){ return net_parse_ip(h, ip); }

/* ---------------- o181: /WEBDATA persistence helpers ----------------
 * Shared by the cookie jar (net.c) and localStorage (jsdom.c).
 * Format: [magic 4B][u32 ver=1 LE][u32 count LE][count x rec_len fixed
 * records][SHA-256 32B over header+records]. Load validates magic /
 * version / count<=max / exact total length / SHA; any failure means
 * "discard whole file, fall back to empty" (fail-closed, never crash,
 * never block boot). Save is a single whole-file fs_write_file
 * (ext2_write_file creates-or-truncates); /WEBDATA is mkdir'd first
 * (failure ignored: it already exists after the first save).
 * NOTE: both helpers sleep (fs_lock). They must NEVER run under
 * net_rx_lock (spinlock): cookie load/flush only run in the lock-free
 * request-construction / post-drain parts of net_http_req_cb, and LS
 * save/load only run from JS ops, never from http_drain. */
static void wd_put32(u8 *p, u32 v){ p[0]=(u8)v; p[1]=(u8)(v>>8); p[2]=(u8)(v>>16); p[3]=(u8)(v>>24); }
static u32 wd_get32(const u8 *p){ return (u32)p[0] | ((u32)p[1]<<8) | ((u32)p[2]<<16) | ((u32)p[3]<<24); }
bool webdata_save(const char *path, const char *magic, u32 count, u32 rec_len, const void *recs, u8 *scratch, u32 scratch_cap){
    u64 total = 12ull + (u64)count * rec_len + 32;
    if (!path || !magic || !recs || !scratch || total > scratch_cap) return false;
    scratch[0]=(u8)magic[0]; scratch[1]=(u8)magic[1]; scratch[2]=(u8)magic[2]; scratch[3]=(u8)magic[3];
    wd_put32(scratch+4, 1); wd_put32(scratch+8, count);
    if (count) kmemcpy(scratch+12, recs, (u64)count*rec_len);
    sha256_ctx cx; sha256_init(&cx); sha256_update(&cx, scratch, 12 + (u64)count*rec_len);
    u8 dg[32]; sha256_final(&cx, dg);
    kmemcpy(scratch+12+(u64)count*rec_len, dg, 32);
    (void)fs_mkdir("/WEBDATA");
    return fs_write_file(path, scratch, total);
}
int webdata_load(const char *path, const char *magic, u32 rec_len, u32 max_count, void *recs_out, u32 *count_out, u8 *scratch, u32 scratch_cap){
    /* returns 1 loaded, 0 no file yet, -1 corrupt (caller falls back to empty) */
    if (!path || !magic || !recs_out || !count_out || !scratch) return -1;
    bool isdir = false; u64 size = 0;
    if (!fs_path_info64(path, &isdir, &size)) return 0;   /* no file: fresh boot */
    if (isdir || size > scratch_cap) return -1;
    u64 got = 0;
    if (!fs_read_file(path, scratch, scratch_cap, &got)) return -1;
    if (got != size || got < 44) return -1;
    if (scratch[0]!=(u8)magic[0]||scratch[1]!=(u8)magic[1]||scratch[2]!=(u8)magic[2]||scratch[3]!=(u8)magic[3]) return -1;
    if (wd_get32(scratch+4) != 1) return -1;
    u32 n = wd_get32(scratch+8);
    if (n > max_count) return -1;
    u64 total = 12ull + (u64)n*rec_len + 32;
    if (got != total) return -1;
    sha256_ctx cx; sha256_init(&cx); sha256_update(&cx, scratch, 12+(u64)n*rec_len);
    u8 dg[32]; sha256_final(&cx, dg);
    for (int i=0;i<32;i++) if (dg[i] != scratch[12+(u64)n*rec_len+i]) return -1;
    if (n) kmemcpy(recs_out, scratch+12, (u64)n*rec_len);
    *count_out = n;
    return 1;
}

/* o154: local string helpers (net.c has no strcmp/scopy in scope). */
static int ck_streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void ck_copy(char *dst, const char *src, u32 cap) {
    u32 i = 0; while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; } dst[i] = 0;
}
static bool http_parse_date(const char *s, u32 n, u64 *out);
static void http_scan_dates_to(const char *h, u32 hlen, u64 *date_out, bool *has_date, u64 *exp_out, bool *has_exp);
/* o154: cookie jar. Scope: exact host + path prefix.
   o181: MAXCOOKIE 32->128; cookie_t gains domain[64] / expires[32] (raw
   string) / max_age+has_max_age, parsed and stored but NEVER enforced
   (no expiry semantics this step; kept as the o182+ interface).
   o216: attributes are now ENFORCED. cookie_t gains secure/httponly/
   samesite (0 unset=Lax, 1 Lax, 2 Strict, 3 None) / host_only /
   created_tick / expires_tick (monotonic ticks, 0 = session cookie).
   Domain is the effective domain (Domain attr, or the response host
   when host_only); identity key is (domain, path, name). Expiry ticks
   are boot-relative: a persisted jar re-enters a new boot with its
   ticks intact, so remaining TTL is overestimated by up to the
   pre-reboot age (no wall clock exists to do better; documented).
   Disk persistence: /WEBDATA/COOKIE.JAR via webdata_save/load.
   NOTE: the struct grew, so an o215-era jar fails webdata_load's exact
   total-length check and falls back to empty (fail-closed, by design).
   LOCKING: cookie_store_parsed runs inside http_drain, which holds the
   net_rx_lock spinlock, so it must never touch disk: it only mutates
   memory and sets g_ck_dirty. The flush happens at the tail of
   net_http_req_cb (drain loop done, lock released). The load runs in
   the lock-free request-construction path (net_cookie_header, called
   before any drain in the same request), never from the store path. */
#define MAXCOOKIE 128
/* o216 SameSite values */
#define CK_SS_LAX 1
#define CK_SS_STRICT 2
#define CK_SS_NONE 3
typedef struct { char host[64]; char path[64]; char name[32]; char value[64]; char domain[64]; char expires[32]; u32 max_age; u32 has_max_age; u8 secure; u8 httponly; u8 samesite; u8 host_only; u64 created_tick; u64 expires_tick; } cookie_t;
static cookie_t g_cookies[MAXCOOKIE];
static int g_ncookies;
#define CKPERSIST_MAGIC 0x434B5052u   /* "CKPR" */
static u32 g_ckpersist_magic;   /* checked, never trusted (.bss may be dirty) */
static int g_ck_loaded;
static int g_ck_dirty;
static int g_ck_store_warn;
static u8 ck_scratch[12 + MAXCOOKIE * (u32)sizeof(cookie_t) + 32];
static void ck_persist_ensure(void){
    if (g_ckpersist_magic != CKPERSIST_MAGIC) { g_ckpersist_magic = CKPERSIST_MAGIC; g_ck_loaded = 0; g_ck_dirty = 0; g_ck_store_warn = 0; }
}
static void cookie_load_once(void){
    ck_persist_ensure();
    if (g_ck_loaded) return;
    g_ck_loaded = 1;
    u32 n = 0;
    int r = webdata_load("/WEBDATA/COOKIE.JAR", "CKJ1", (u32)sizeof(cookie_t), MAXCOOKIE, g_cookies, &n, ck_scratch, sizeof(ck_scratch));
    if (r == 1) { g_ncookies = (int)n; serial_text("[WEBDATA] cookie load ok n="); serial_hex32(n); serial_text("\r\n"); }
    else { g_ncookies = 0; if (r < 0) serial_text("[WEBDATA] cookie load corrupt, empty\r\n"); else serial_text("[WEBDATA] cookie load no file, empty\r\n"); }
}
static void cookie_flush_if_dirty(void){
    ck_persist_ensure();
    if (!g_ck_loaded || !g_ck_dirty) return;
    if (!webdata_save("/WEBDATA/COOKIE.JAR", "CKJ1", (u32)g_ncookies, (u32)sizeof(cookie_t), g_cookies, ck_scratch, sizeof(ck_scratch)))
        serial_text("[WEBDATA] cookie save FAILED\r\n");
    else g_ck_dirty = 0;
}
/* o216: parsed Set-Cookie attributes (shared by the header scanner and
   document.cookie). expires_tick is filled by the caller when a Date
   baseline exists (HTTP path); the store derives it from max_age. */
typedef struct { char domain[64]; char path[64]; char expires[32]; u32 max_age; u32 has_max_age; u8 secure; u8 httponly; u8 samesite; u64 expires_tick; } ck_new_t;
static void ck_lower(char *d) { for (u32 i = 0; d[i]; i++) if (d[i] >= 'A' && d[i] <= 'Z') d[i] = (char)(d[i] - 'A' + 'a'); }
static bool ck_streq_ci(const char *a, const char *b) {
    while (*a && *b) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return false; a++; b++; }
    return *a == *b;
}
static u32 ck_len(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
/* o216: domain match. host_only cookies match exactly; Domain cookies
   match the domain itself or any subdomain (suffix ".domain"). */
static bool ck_domain_match(const char *host, const cookie_t *c) {
    if (c->host_only) return ck_streq_ci(host, c->host);
    const char *dom = c->domain[0] ? c->domain : c->host;
    if (ck_streq_ci(host, dom)) return true;
    u32 hl = ck_len(host), dl = ck_len(dom);
    if (hl <= dl + 1) return false;
    if (host[hl - dl - 1] != '.') return false;
    return ck_streq_ci(host + hl - dl, dom);
}
/* o216: RFC path match — equal, or a prefix ending at a '/' boundary. */
static bool ck_path_match(const char *req, const char *cp) {
    u32 pl = ck_len(cp), ql = ck_len(req);
    if (ql < pl) return false;
    for (u32 k = 0; k < pl; k++) if (req[k] != cp[k]) return false;
    if (ql == pl) return true;
    if (cp[pl - 1] == '/') return true;
    return req[pl] == '/';
}
/* o216: same-site = equal registrable domain (o214 url_reg_domain, no PSL). */
static bool ck_same_site(const cookie_t *c, const char *site_host) {
    if (!site_host || !*site_host) return true;   /* direct entry: same-site */
    char cd[64], sd[64];
    /* o216 F2: SameSite compares the SITE THAT SET the cookie (c->host),
       not the Domain scope (c->domain). A Domain=0.2.2 cookie set by
       10.0.2.2 is same-site for 10.0.2.2 pages; the scope made
       reg_domain("0.2.2") != reg_domain("10.0.2.2") and wrongly withheld
       it on same-site fetches (run3 domain-suffix FAIL). For normal
       domains reg_domain(host) == reg_domain(domain), so no behaviour
       change there. */
    if (!url_reg_domain(c->host, cd, sizeof(cd))) return false;
    if (!url_reg_domain(site_host, sd, sizeof(sd))) return false;
    return ck_streq_ci(cd, sd);
}
static void ck_delete_at(int idx) {
    for (int j = idx + 1; j < g_ncookies; j++) g_cookies[j - 1] = g_cookies[j];
    g_ncookies--; g_ck_dirty = 1;
}
/* o216: drop expired entries (lazy purge; called on every send/store). */
static void ck_purge_expired(void) {
    u64 now = sched_ticks_count();
    for (int i = 0; i < g_ncookies; ) {
        if (g_cookies[i].expires_tick && now >= g_cookies[i].expires_tick) ck_delete_at(i);
        else i++;
    }
}
static void cookie_store_parsed(const char *host, const char *name, const char *value, const ck_new_t *nw) {
    if (!host || !*host || !name || !*name) return;
    ck_persist_ensure();
    if (!g_ck_loaded) {
        if (!g_ck_store_warn) { g_ck_store_warn = 1; serial_text("[WEBDATA] cookie store before load (unexpected)\r\n"); }
        if (g_ncookies < 0 || g_ncookies > MAXCOOKIE) g_ncookies = 0;
    }
    u64 now = sched_ticks_count();
    /* effective domain + host_only */
    char hl[64]; ck_copy(hl, host, 64); ck_lower(hl);
    char dom[64]; dom[0] = 0; u8 host_only = 1;
    if (nw->domain[0]) {
        ck_copy(dom, nw->domain, 64); ck_lower(dom);
        while (dom[0] == '.') { u32 k = 0; while (dom[k]) { dom[k] = dom[k + 1]; k++; } }
        if (!dom[0]) return;
        /* RFC 6265 5.3.6: Domain must domain-match the response host. */
        if (!ck_streq_ci(hl, dom)) {
            u32 hln = ck_len(hl), dn = ck_len(dom);
            if (hln <= dn + 1 || hl[hln - dn - 1] != '.' || !ck_streq_ci(hl + hln - dn, dom)) return;
        }
        host_only = 0;
    } else { ck_copy(dom, hl, 64); }
    /* SameSite=None requires Secure (rejected at store, per spec). */
    if (nw->samesite == CK_SS_NONE && !nw->secure) return;
    /* expiry: Max-Age wins over Expires; Max-Age 0 / past Expires = delete. */
    u64 et = 0;
    if (nw->has_max_age) {
        if (nw->max_age == 0) {
            for (int i = 0; i < g_ncookies; i++)
                if (ck_streq_ci(g_cookies[i].domain, dom) && ck_streq(g_cookies[i].path, nw->path) && ck_streq(g_cookies[i].name, name)) { ck_delete_at(i); break; }
            return;
        }
        et = now + (u64)nw->max_age * 100u;
    } else et = nw->expires_tick;
    if (et && now >= et) {
        for (int i = 0; i < g_ncookies; i++)
            if (ck_streq_ci(g_cookies[i].domain, dom) && ck_streq(g_cookies[i].path, nw->path) && ck_streq(g_cookies[i].name, name)) { ck_delete_at(i); break; }
        return;
    }
    /* empty value = delete */
    for (int i = 0; i < g_ncookies; i++) {
        if (ck_streq_ci(g_cookies[i].domain, dom) && ck_streq(g_cookies[i].path, nw->path) && ck_streq(g_cookies[i].name, name)) {
            if (!value || !*value) { ck_delete_at(i); return; }
            ck_copy(g_cookies[i].value, value, 64);
            ck_copy(g_cookies[i].host, hl, 64);
            ck_copy(g_cookies[i].expires, nw->expires, 32);
            g_cookies[i].max_age = nw->max_age; g_cookies[i].has_max_age = nw->has_max_age;
            g_cookies[i].secure = nw->secure; g_cookies[i].httponly = nw->httponly;
            g_cookies[i].samesite = nw->samesite; g_cookies[i].host_only = host_only;
            g_cookies[i].expires_tick = et;
            g_ck_dirty = 1;
            return;
        }
    }
    if (!value || !*value) return;
    ck_purge_expired();
    if (g_ncookies >= MAXCOOKIE) { /* full: evict the oldest by creation tick */
        int worst = 0; u64 wt = ~(u64)0;
        for (int i = 0; i < g_ncookies; i++) if (g_cookies[i].created_tick < wt) { wt = g_cookies[i].created_tick; worst = i; }
        ck_delete_at(worst);
    }
    cookie_t *c = &g_cookies[g_ncookies++];
    ck_copy(c->host, hl, 64); ck_copy(c->path, nw->path, 64);
    ck_copy(c->name, name, 32); ck_copy(c->value, value, 64);
    ck_copy(c->domain, dom, 64);
    ck_copy(c->expires, nw->expires, 32);
    c->max_age = nw->max_age; c->has_max_age = nw->has_max_age;
    c->secure = nw->secure; c->httponly = nw->httponly;
    c->samesite = nw->samesite; c->host_only = host_only;
    c->created_tick = now; c->expires_tick = et;
    g_ck_dirty = 1;
}
/* o216: shared emitter. prefix=true writes "Cookie: ", false writes the
   bare "n=v; n=v" list (document.cookie). skip_httponly hides HttpOnly. */
static u32 net_cookie_header_impl(const char *host, const char *path, bool is_secure, const char *site_host, const char *method, bool is_top_level, bool skip_httponly, bool prefix, char *out, u32 cap) {
    cookie_load_once();   /* o181: lock-free here; must precede any drain/store in this request */
    ck_purge_expired();
    u32 o = 0;
    for (int i = 0; i < g_ncookies; i++) {
        cookie_t *c = &g_cookies[i];
        if (skip_httponly && c->httponly) continue;
        if (!ck_domain_match(host, c)) continue;
        if (!ck_path_match(path, c->path)) continue;
        if (c->secure && !is_secure) continue;
        u8 ss = c->samesite ? c->samesite : CK_SS_LAX;
        if (!ck_same_site(c, site_host)) {
            if (ss == CK_SS_STRICT) continue;
            if (ss == CK_SS_LAX) {
                bool is_get = method && method[0] == 'G' && method[1] == 'E' && method[2] == 'T' && method[3] == 0;
                if (!(is_top_level && is_get)) continue;
            }
            /* SameSite=None (stored only with Secure): cross-site ok. */
        }
        /* o189: emit a cookie only if it fits whole; a half-emitted
           "name=val" would corrupt the header. */
        u32 nl = 0; while (c->name[nl]) nl++;
        u32 vl = 0; while (c->value[vl]) vl++;
        u32 need = (o ? 2 : (prefix ? 8 : 0)) + nl + 1 + vl;
        if (o + need >= cap) break;
        if (o) { out[o++] = ';'; out[o++] = ' '; }
        else if (prefix) { const char *h = "Cookie: "; while (*h) out[o++] = *h++; }
        for (u32 k = 0; c->name[k]; k++) out[o++] = c->name[k];
        out[o++] = '=';
        for (u32 k = 0; c->value[k]; k++) out[o++] = c->value[k];
    }
    out[o] = 0;
    return o;
}
/* Build "Cookie: n1=v1; n2=v2" (no trailing CRLF) into out; returns len, 0 if none.
   o216: is_secure gates Secure cookies; site_host is the initiating page's
   host ("" = direct entry, treated same-site); method/is_top_level gate
   SameSite=Lax on cross-site requests. */
static u32 net_cookie_header(const char *host, const char *path, bool is_secure, const char *site_host, const char *method, bool is_top_level, char *out, u32 cap) {
    return net_cookie_header_impl(host, path, is_secure, site_host, method, is_top_level, false, true, out, cap);
}
/* o216: document.cookie read — same jar, HttpOnly hidden, Secure gated
   by the page scheme. Exported for jsdom.c (declared in net.h). */
u32 net_cookie_document(const char *host, const char *path, bool is_secure, char *out, u32 cap) {
    return net_cookie_header_impl(host, path, is_secure, host, "GET", true, true, false, out, cap);
}
/* o216: parse "name=value; attr; attr..." (document.cookie setter or a
   Set-Cookie tail) into ck_new_t. req_path supplies the default Path
   (its directory). Returns false when there is no name=value pair. */
static bool ck_parse_attrs(const char *seg, u32 seglen, const char *req_path, ck_new_t *nw) {
    nw->domain[0] = 0; nw->expires[0] = 0; nw->max_age = 0; nw->has_max_age = 0;
    nw->secure = 0; nw->httponly = 0; nw->samesite = 0; nw->expires_tick = 0;
    /* default Path = directory of the request path */
    {
        u32 ql = ck_len(req_path), cut = 1;
        for (u32 k = 1; k < ql; k++) if (req_path[k] == '/') cut = k + 1;
        u32 o = 0; while (o < cut && o + 1 < 64) { nw->path[o] = req_path[o]; o++; }
        nw->path[o] = 0;
        if (!nw->path[0]) { nw->path[0] = '/'; nw->path[1] = 0; }
    }
    u32 i = 0;
    while (i < seglen) {
        while (i < seglen && (seg[i] == ';' || seg[i] == ' ' || seg[i] == '\t')) i++;
        if (i >= seglen) break;
        u32 ts = i;
        while (i < seglen && seg[i] != ';') i++;
        u32 te = i;
        while (te > ts && (seg[te - 1] == ' ' || seg[te - 1] == '\t')) te--;
        /* split token at '=' */
        u32 eq = ts; while (eq < te && seg[eq] != '=') eq++;
        char nm[16]; u32 nn = 0;
        for (u32 k = ts; k < eq && nn + 1 < sizeof(nm); k++) { char ch = seg[k]; if (ch >= 'A' && ch <= 'Z') ch += 32; nm[nn++] = ch; }
        nm[nn] = 0;
        const char *val = (eq < te) ? seg + eq + 1 : 0;
        u32 vlen = (eq < te) ? te - eq - 1 : 0;
        while (vlen && (*val == ' ' || *val == '\t')) { val++; vlen--; }
        if (!nn) continue;
        if (nm[0] == 'd' && ck_streq(nm, "domain") && val) {
            u32 o = 0; while (o < vlen && o + 1 < 64) { nw->domain[o] = val[o]; o++; } nw->domain[o] = 0;
        } else if (nm[0] == 'p' && ck_streq(nm, "path") && val) {
            u32 o = 0; while (o < vlen && o + 1 < 64) { nw->path[o] = val[o]; o++; } nw->path[o] = 0;
            if (!nw->path[0]) { nw->path[0] = '/'; nw->path[1] = 0; }
        } else if (nm[0] == 'e' && ck_streq(nm, "expires") && val) {
            u32 o = 0; while (o < vlen && o + 1 < 32) { nw->expires[o] = val[o]; o++; } nw->expires[o] = 0;
        } else if (nm[0] == 'm' && ck_streq(nm, "max-age") && val) {
            u32 q = 0; u32 v = 0; bool neg = false, any = false;
            if (q < vlen && val[q] == '-') { neg = true; q = 1; }
            while (q < vlen && val[q] >= '0' && val[q] <= '9') { if (v < 4000000000u) v = v * 10 + (u32)(val[q] - '0'); q++; any = true; }
            if (any) { nw->has_max_age = 1; nw->max_age = neg ? 0 : v; }
        } else if (nm[0] == 's' && ck_streq(nm, "secure")) nw->secure = 1;
        else if (nm[0] == 'h' && ck_streq(nm, "httponly")) nw->httponly = 1;
        else if (nm[0] == 's' && ck_streq(nm, "samesite") && val) {
            char sv[8]; u32 o = 0; while (o < vlen && o + 1 < sizeof(sv)) { char ch = val[o]; if (ch >= 'A' && ch <= 'Z') ch += 32; sv[o++] = ch; } sv[o] = 0;
            if (ck_streq(sv, "lax")) nw->samesite = CK_SS_LAX;
            else if (ck_streq(sv, "strict")) nw->samesite = CK_SS_STRICT;
            else if (ck_streq(sv, "none")) nw->samesite = CK_SS_NONE;
        }
    }
    return true;
}
/* o216: document.cookie setter — same store, HttpOnly ignored (JS cannot
   set it), Secure rejected on a plain-http page. Exported for jsdom.c. */
bool net_cookie_set_js(const char *host, const char *path, bool is_secure, const char *str) {
    if (!host || !*host || !str || !*str) return false;
    /* name=value up to the first ';' */
    u32 i = 0; while (str[i] && str[i] != ';' && str[i] != '=') i++;
    if (!str[i] || str[i] != '=') return false;
    char name[32]; u32 nn = 0;
    for (u32 k = 0; k < i && nn + 1 < sizeof(name); k++) { if (str[k] == ' ' || str[k] == '\t') continue; name[nn++] = str[k]; }
    name[nn] = 0;
    if (!nn) return false;
    u32 j = i + 1, vn = 0; char value[64];
    while (str[j] && str[j] != ';' && vn + 1 < sizeof(value)) value[vn++] = str[j++];
    value[vn] = 0;
    while (vn && (value[vn - 1] == ' ' || value[vn - 1] == '\t')) value[--vn] = 0;
    ck_new_t nw;
    u32 seglen = 0; while (str[j + seglen]) seglen++;
    ck_parse_attrs(str + j, seglen, path, &nw);
    nw.httponly = 0;   /* JS cannot set HttpOnly */
    if (nw.secure && !is_secure) return false;
    cookie_load_once();
    cookie_store_parsed(host, name, value, &nw);
    cookie_flush_if_dirty();
    return true;
}
/* o216: host of the initiating page (browser_cur_url), for SameSite.
   Empty when there is no page URL (direct entry / about: pages). */
static void ck_site_host(char *out, u32 cap) {
    out[0] = 0;
    url_parts_t p;
    if (!url_parse(browser_cur_url_host(), &p)) return;
    u32 i = 0; while (p.host[i] && i + 1 < cap) { out[i] = p.host[i]; i++; }
    out[i] = 0;
}
/* Scan all "Set-Cookie:" header lines; store name=value (first '=' splits).
   o216: attributes parsed by ck_parse_attrs (Path default = request-path
   directory); Expires is converted to a tick via the Date baseline in
   the same header block (o189 http_scan_dates_to); Max-Age wins. */
static void http_scan_set_cookie(const char *h, u32 hlen, const char *host, const char *path) {
    for (u32 i = 0; i + 11 < hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "set-cookie:";
        while (k < 11) { char a = h[i + k]; if (a >= 'A' && a <= 'Z') a += 32; if (a != pat[k]) break; k++; }
        if (k != 11) continue;
        u32 j = i + 11;
        while (j < hlen && (h[j] == ' ' || h[j] == '\t')) j++;
        /* name=value up to ';' or EOL */
        char name[32]; u32 nn = 0;
        while (j < hlen && h[j] != '=' && h[j] != ';' && h[j] != '\r' && h[j] != '\n' && nn < 31) name[nn++] = h[j++];
        name[nn] = 0;
        if (j >= hlen || h[j] != '=') continue;
        j++;
        char value[64]; u32 vn = 0;
        while (j < hlen && h[j] != ';' && h[j] != '\r' && h[j] != '\n' && vn < 63) value[vn++] = h[j++];
        value[vn] = 0;
        /* trim trailing spaces from value */
        while (vn && (value[vn - 1] == ' ' || value[vn - 1] == '\t')) value[--vn] = 0;
        u32 eol = j;
        while (eol < hlen && h[eol] != '\r' && h[eol] != '\n') eol++;
        ck_new_t nw;
        ck_parse_attrs(h + j, eol - j, path, &nw);
        /* o216: Expires -> tick via Date baseline (same header block). */
        if (!nw.has_max_age && nw.expires[0]) {
            u64 dv = 0, ev = 0; bool hd = false, he = false;
            http_scan_dates_to(h, hlen, &dv, &hd, &ev, &he);
            /* o216 F3: the cookie Expires attribute is "Expires=<date>"
               inside Set-Cookie, not an "Expires:" response header, so
               http_scan_dates_to never sees it -- parse nw.expires
               directly (past Expires used to be stored as a session
               cookie and sent forever; run3 expires-past FAIL). The
               Date baseline still comes from the header block. */
            if (!he && http_parse_date(nw.expires, ck_len(nw.expires), &ev)) he = true;
            if (hd && he) {
                u64 now = sched_ticks_count();
                nw.expires_tick = (ev > dv) ? now + (ev - dv) * 100u : now;
            }
        }
        cookie_store_parsed(host, name, value, &nw);
        serial_text("[NET] cookie store "); serial_text(name); serial_text("="); serial_text(value);
        serial_text(" path="); serial_text(nw.path); serial_text("\r\n");
    }
}
/* ---------------- o183: in-memory HTTP cache ----------------
 * 32 entries / 4 MiB total / 256 KiB per entry, LRU eviction.
 * Key = full URL string (exact match) + Vary dimension (o216): an
 * entry stores the response's Vary names and the key computed from
 * the request headers that produced it; a lookup hits only when the
 * current request headers give the same key. Vary:* never hits.
 * Only GET with no extra headers consults/stores; only 200, no
 * Set-Cookie, non-chunked, capture-complete bodies are stored.
 * Freshness = Cache-Control max-age against the monotonic tick
 * clock (o189: Expires-Date is folded into max-age at store);
 * no-cache forces revalidation; no-store never stores.
 * Revalidation via If-None-Match / If-Modified-Since; a 304 serves
 * the stored body and reports 200 to the caller. Bodies are
 * kmalloc'd.
 * Table access runs under net_rx_lock (recursive per-thread), which
 * the async pump already holds in Part B. Heap work (kmalloc/kfree)
 * is kept OUTSIDE the lock: the store allocates the copy first and
 * evicted bodies are freed after unlock (see cache_store). */
#define CACHE_N 32
#define CACHE_BYTES_MAX (4u * 1024u * 1024u)
#define CACHE_ENTRY_CAP (256u * 1024u)
#define CACHE_URL_CAP 512
typedef struct {
    bool used;
    char url[CACHE_URL_CAP];
    char etag[64];
    char lastmod[48];
    char charset[24];
    char vary[128];      /* o216: response Vary names, raw ("" = none) */
    char vary_key[256];  /* o216: key over the request headers (see below) */
    bool vary_star;      /* o216: Vary:* — never served from cache */
    u8 *body; u32 len;
    u64 expires_tick;   /* 0 = must revalidate (no max-age seen) */
    bool no_cache;      /* revalidate every time */
    u32 tick;           /* LRU clock */
} cache_ent_t;
static cache_ent_t cache_tab[CACHE_N];
static u32 cache_tick, cache_bytes_total, cache_magic;
#define CACHE_MAGIC 0x43414348u   /* "CACH" */
static u32 cache_hits, cache_miss_n, cache_store_n, cache_evict_n;
static void cache_ensure(void){
    if (cache_magic != CACHE_MAGIC) {
        kmemset(cache_tab, 0, sizeof(cache_tab));
        cache_tick = 0; cache_bytes_total = 0;
        cache_hits = 0; cache_miss_n = 0; cache_store_n = 0; cache_evict_n = 0;
        cache_magic = CACHE_MAGIC;
    }
}
static bool cache_streq(const char *a, const char *b){
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void cache_copy(char *d, const char *s, u32 cap){
    u32 i = 0; while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; } d[i] = 0;
}
static void cache_print_url(const char *url){
    char tmp[49]; u32 n = 0;
    while (url[n] && n < 48) { tmp[n] = url[n]; n++; }
    tmp[n] = 0;
    serial_text(tmp);
}
static void cache_cond_add(char *cond, u32 cap, const char *name, const char *val){
    u32 n = 0; while (cond[n]) n++;
    const char *p = name; while (*p && n + 1 < cap) cond[n++] = *p++;
    if (n + 2 < cap) { cond[n++] = ':'; cond[n++] = ' '; }
    p = val; while (*p && n + 1 < cap) cond[n++] = *p++;
    if (n + 2 < cap) { cond[n++] = '\r'; cond[n++] = '\n'; }
    cond[n] = 0;
}
/* o216: look one "Name: value" up in a "\r\n"-separated request-header
   block (case-insensitive name, value trimmed). Returns false if absent. */
static bool cache_hdr_lookup(const char *hdrs, const char *name, char *out, u32 cap) {
    if (!hdrs || !*hdrs) return false;
    u32 nl = 0; while (name[nl]) nl++;
    for (u32 i = 0; hdrs[i]; ) {
        u32 ls = i;
        while (hdrs[i] && !(hdrs[i] == '\r' && hdrs[i + 1] == '\n')) i++;
        u32 le = i;
        if (hdrs[i] == '\r') i += 2; else if (hdrs[i]) i++;
        u32 k = 0;
        while (k < nl && ls + k < le) { char a = hdrs[ls + k]; if (a >= 'A' && a <= 'Z') a += 32; if (a != name[k]) break; k++; }
        if (k != nl || ls + nl >= le || hdrs[ls + nl] != ':') continue;
        u32 j = ls + nl + 1;
        while (j < le && (hdrs[j] == ' ' || hdrs[j] == '\t')) j++;
        u32 e = le;
        while (e > j && (hdrs[e - 1] == ' ' || hdrs[e - 1] == '\t')) e--;
        u32 o = 0; while (j < e && o + 1 < cap) out[o++] = hdrs[j++];
        out[o] = 0;
        return true;
    }
    return false;
}
/* o216: canonical request-header block for Vary computation. The
   vary-relevant headers of a cached request are the Cookie header as
   sent, caller extra headers (empty whenever cache_ok), conditional
   headers, and the fixed defaults both engines send. Lookup and store
   must use the SAME block — that is what makes the key comparable. */
static void cache_canon_hdrs(const char *cookie_hdr, const char *extra, const char *cond, char *out, u32 cap) {
    out[0] = 0;
    u32 o = 0;
    const char *parts[4];
    parts[0] = cookie_hdr; parts[1] = extra; parts[2] = cond; parts[3] = 0;
    for (int pi = 0; pi < 3; pi++) {
        const char *p = parts[pi];
        if (!p || !*p) continue;
        while (*p && o + 1 < cap) out[o++] = *p++;
        if (o + 2 < cap) { out[o++] = '\r'; out[o++] = '\n'; }
    }
    const char *fx = "User-Agent: AlexOS/" LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\nAccept-Encoding: gzip, deflate\r\n";
    while (*fx && o + 1 < cap) out[o++] = *fx++;
    out[o] = 0;
}
/* o216: build the Vary key for req_hdrs over the comma-separated vary
   names. Each segment is "name=value" joined by 0x1F; an absent header
   contributes an empty value (so absent-in-both still matches). Sets
   *star when any name is "*". */
static void cache_vary_key(const char *req_hdrs, const char *vary_names, char *out, u32 cap, bool *star) {
    out[0] = 0; *star = false;
    if (!vary_names || !*vary_names) return;
    u32 o = 0, i = 0;
    while (vary_names[i]) {
        while (vary_names[i] == ' ' || vary_names[i] == '\t' || vary_names[i] == ',') i++;
        if (!vary_names[i]) break;
        u32 ns = i;
        while (vary_names[i] && vary_names[i] != ',' && vary_names[i] != ' ' && vary_names[i] != '\t') i++;
        u32 ne = i;
        char nm[32]; u32 nn = 0;
        for (u32 k = ns; k < ne && nn + 1 < sizeof(nm); k++) { char ch = vary_names[k]; if (ch >= 'A' && ch <= 'Z') ch += 32; nm[nn++] = ch; }
        nm[nn] = 0;
        if (nn == 1 && nm[0] == '*') { *star = true; return; }
        char val[128];
        bool has = cache_hdr_lookup(req_hdrs, nm, val, sizeof(val));
        if (!has) val[0] = 0;
        if (o) { if (o + 1 < cap) out[o++] = 0x1F; }
        u32 k = 0; while (nm[k] && o + 1 < cap) out[o++] = nm[k++];
        if (o + 1 < cap) out[o++] = '=';
        k = 0; while (val[k] && o + 1 < cap) out[o++] = val[k++];
    }
    out[o] = 0;
}
/* caller holds net_rx_lock. o216: Vary-aware lookup — an entry hits
   only when its Vary key matches the current request headers. */
static int cache_find_vary(const char *url, const char *req_hdrs){
    cache_ensure();
    for (int i = 0; i < CACHE_N; i++) {
        if (!cache_tab[i].used || !cache_streq(cache_tab[i].url, url)) continue;
        if (!cache_tab[i].vary[0]) return i;
        if (cache_tab[i].vary_star) continue;
        char key[256]; bool star = false;
        cache_vary_key(req_hdrs, cache_tab[i].vary, key, sizeof(key), &star);
        if (!star && cache_streq(key, cache_tab[i].vary_key)) return i;
    }
    return -1;
}
/* caller holds net_rx_lock. Exact (url, vary, vary_key) match for
   store replacement and 304 refresh. */
static int cache_find_key(const char *url, const char *vary, const char *vary_key){
    cache_ensure();
    for (int i = 0; i < CACHE_N; i++)
        if (cache_tab[i].used && cache_streq(cache_tab[i].url, url) &&
            cache_streq(cache_tab[i].vary, vary ? vary : "") &&
            cache_streq(cache_tab[i].vary_key, vary_key ? vary_key : "")) return i;
    return -1;
}
static void cache_touch(int i){ cache_tab[i].tick = ++cache_tick; }
/* Evict entry i; returns the body pointer for the caller to kfree
   AFTER releasing net_rx_lock (no heap work under the lock). */
static u8 *cache_evict_idx(int i){
    u8 *body = 0;
    if (!cache_tab[i].used) return 0;
    body = cache_tab[i].body;
    cache_bytes_total -= cache_tab[i].len;
    cache_tab[i].used = false; cache_tab[i].body = 0; cache_tab[i].len = 0;
    cache_evict_n++;
    return body;
}
static u8 *cache_evict_lru(void){
    int worst = -1; u32 wt = 0xFFFFFFFFu;
    for (int i = 0; i < CACHE_N; i++)
        if (cache_tab[i].used && cache_tab[i].tick < wt) { wt = cache_tab[i].tick; worst = i; }
    if (worst < 0) return 0;
    return cache_evict_idx(worst);
}
/* Store a fresh 200 body. Allocates the copy before taking the lock;
   evicted bodies are freed after unlock. Silently drops when the
   entry is too big or the table cannot make room. */
static void cache_store(const char *url, const u8 *body, u32 len, const char *etag, const char *lastmod, const char *charset, u32 maxage, bool has_maxage, bool no_cache, const char *vary, const char *vary_key){
    if (!url || !body || !len || len > CACHE_ENTRY_CAP) return;
    if (kstrlen(url) >= CACHE_URL_CAP) return;
    u8 *copy = (u8 *)kmalloc(len);
    if (!copy) return;
    kmemcpy(copy, body, len);
    u8 *trash[40]; int ntrash = 0;
    cache_ensure();
    net_rx_lock();
    int old = cache_find_key(url, vary, vary_key);
    if (old >= 0) { u8 *b = cache_evict_idx(old); if (b && ntrash < 40) trash[ntrash++] = b; }
    while (cache_bytes_total + len > CACHE_BYTES_MAX) {
        u32 before = cache_bytes_total;
        u8 *b = cache_evict_lru();
        if (b && ntrash < 40) trash[ntrash++] = b;
        if (cache_bytes_total == before) break;   /* table empty; len <= cap so unreachable */
    }
    int slot = -1;
    for (int i = 0; i < CACHE_N; i++) if (!cache_tab[i].used) { slot = i; break; }
    if (slot < 0) {
        u8 *b = cache_evict_lru();
        if (b && ntrash < 40) trash[ntrash++] = b;
        for (int i = 0; i < CACHE_N; i++) if (!cache_tab[i].used) { slot = i; break; }
    }
    if (slot < 0) { net_rx_unlock(); kfree(copy); for (int i = 0; i < ntrash; i++) kfree(trash[i]); return; }
    cache_ent_t *e = &cache_tab[slot];
    kmemset(e, 0, sizeof(*e));
    e->used = true;
    cache_copy(e->url, url, sizeof(e->url));
    cache_copy(e->etag, etag ? etag : "", sizeof(e->etag));
    cache_copy(e->lastmod, lastmod ? lastmod : "", sizeof(e->lastmod));
    cache_copy(e->charset, charset ? charset : "", sizeof(e->charset));
    cache_copy(e->vary, vary ? vary : "", sizeof(e->vary));
    cache_copy(e->vary_key, vary_key ? vary_key : "", sizeof(e->vary_key));
    { bool st = false; if (vary) { u32 q = 0; while (vary[q]) { if (vary[q] == '*') st = true; q++; } } e->vary_star = st; }
    e->body = copy; e->len = len;
    e->expires_tick = has_maxage ? (sched_ticks_count() + (u64)maxage * 100u) : 0;
    e->no_cache = no_cache;
    e->tick = ++cache_tick;
    cache_bytes_total += len;
    cache_store_n++;
    net_rx_unlock();
    for (int i = 0; i < ntrash; i++) kfree(trash[i]);
    serial_text("[CACHE] store len="); serial_hex32(len);
    serial_text(" url="); cache_print_url(url); serial_text("\r\n");
    serial_text("[CACHE] stats hits="); serial_hex32(cache_hits);
    serial_text(" miss="); serial_hex32(cache_miss_n);
    serial_text(" store="); serial_hex32(cache_store_n);
    serial_text(" evict="); serial_hex32(cache_evict_n);
    serial_text(" bytes="); serial_hex32(cache_bytes_total);
    serial_text("\r\n");
}

/* o183: response-header scanners for the cache (same line-anchored,
   case-insensitive style as http_scan_location_to). */
static void http_scan_etag_to(const char *h, u32 hlen, char *out, u32 cap){
    out[0] = 0;
    for (u32 i = 0; i + 5 < hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "etag:";
        while (k < 5) { char a = h[i + k]; if (a >= 'A' && a <= 'Z') a += 32; if (a != pat[k]) break; k++; }
        if (k != 5) continue;
        u32 j = i + 5;
        while (j < hlen && (h[j] == ' ' || h[j] == '\t')) j++;
        u32 o = 0;
        while (j < hlen && h[j] != '\r' && h[j] != '\n' && o + 1 < cap) out[o++] = h[j++];
        while (o && (out[o - 1] == ' ' || out[o - 1] == '\t')) out[--o] = 0;
        out[o] = 0;
        return;
    }
}
static void http_scan_lastmod_to(const char *h, u32 hlen, char *out, u32 cap){
    out[0] = 0;
    for (u32 i = 0; i + 14 < hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "last-modified:";
        while (k < 14) { char a = h[i + k]; if (a >= 'A' && a <= 'Z') a += 32; if (a != pat[k]) break; k++; }
        if (k != 14) continue;
        u32 j = i + 14;
        while (j < hlen && (h[j] == ' ' || h[j] == '\t')) j++;
        u32 o = 0;
        while (j < hlen && h[j] != '\r' && h[j] != '\n' && o + 1 < cap) out[o++] = h[j++];
        while (o && (out[o - 1] == ' ' || out[o - 1] == '\t')) out[--o] = 0;
        out[o] = 0;
        return;
    }
}
/* o216: scan one "Vary:" line; copies the raw value (up to EOL) trimmed. */
static void http_scan_vary_to(const char *h, u32 hlen, char *out, u32 cap){
    out[0] = 0;
    for (u32 i = 0; i + 5 < hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "vary:";
        while (k < 5) { char a = h[i + k]; if (a >= 'A' && a <= 'Z') a += 32; if (a != pat[k]) break; k++; }
        if (k != 5) continue;
        u32 j = i + 5;
        while (j < hlen && (h[j] == ' ' || h[j] == '\t')) j++;
        u32 o = 0;
        while (j < hlen && h[j] != '\r' && h[j] != '\n' && o + 1 < cap) out[o++] = h[j++];
        while (o && (out[o - 1] == ' ' || out[o - 1] == '\t')) out[--o] = 0;
        out[o] = 0;
        return;
    }
}
static void http_scan_cc_to(const char *h, u32 hlen, u32 *maxage_out, bool *has_maxage, bool *no_store, bool *no_cache){
    *maxage_out = 0; *has_maxage = false; *no_store = false; *no_cache = false;
    for (u32 i = 0; i + 14 < hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "cache-control:";
        while (k < 14) { char a = h[i + k]; if (a >= 'A' && a <= 'Z') a += 32; if (a != pat[k]) break; k++; }
        if (k != 14) continue;
        u32 j = i + 14;
        u32 eol = j;
        while (eol < hlen && h[eol] != '\r' && h[eol] != '\n') eol++;
        for (u32 a = j; a + 8 <= eol; a++) {
            u32 m = 0; const char *mp = "max-age=";
            while (m < 8) { char c = h[a + m]; if (c >= 'A' && c <= 'Z') c += 32; if (c != mp[m]) break; m++; }
            if (m != 8) continue;
            u32 v = 0, q = a + 8; bool any = false;
            while (q < eol && h[q] >= '0' && h[q] <= '9') { if (v < 4000000000u) v = v * 10 + (u32)(h[q] - '0'); q++; any = true; }
            if (any) { *maxage_out = v; *has_maxage = true; }
            break;
        }
        for (u32 a = j; a + 8 <= eol; a++) {
            u32 m = 0; const char *mp = "no-store";
            while (m < 8) { char c = h[a + m]; if (c >= 'A' && c <= 'Z') c += 32; if (c != mp[m]) break; m++; }
            if (m == 8) { *no_store = true; break; }
        }
        for (u32 a = j; a + 8 <= eol; a++) {
            u32 m = 0; const char *mp = "no-cache";
            while (m < 8) { char c = h[a + m]; if (c >= 'A' && c <= 'Z') c += 32; if (c != mp[m]) break; m++; }
            if (m == 8) { *no_cache = true; break; }
        }
        return;
    }
}
static bool http_has_set_cookie(const char *h, u32 hlen){
    for (u32 i = 0; i + 11 < hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "set-cookie:";
        while (k < 11) { char a = h[i + k]; if (a >= 'A' && a <= 'Z') a += 32; if (a != pat[k]) break; k++; }
        if (k == 11) return true;
    }
    return false;
}

/* O41: last response status/Location across the GET helpers. */
static int g_http_status;
static char g_http_location[256];
static char g_http_charset[24];
static char g_http_headers[1024];
int net_http_last_status(void){ return g_http_status; }
const char *net_http_last_location(void){ return g_http_location; }
const char *net_http_last_charset(void){ return g_http_charset; }
const char *net_http_last_headers(void){ return g_http_headers; }
static void http_scan_charset_to(const char *h, u32 hlen, char *out, u32 cap){
    out[0] = 0;
    for(u32 i = 0; i + 8 < hlen; i++){
        u32 k = 0; const char *pat = "charset=";
        while(k < 8){
            char a = h[i + k]; if(a >= 'A' && a <= 'Z') a += 32;
            if(a != pat[k]) break;
            k++;
        }
        if(k != 8) continue;
        u32 j = i + 8, o = 0;
        if(j < hlen && (h[j] == '"' || h[j] == '\'')) j++;
        while(j < hlen && o < 23){
            char a = h[j];
            if(a == '"' || a == '\'' || a == ' ' || a == ';' || a == '\r' || a == '\n') break;
            if(a >= 'A' && a <= 'Z') a += 32;
            out[o++] = a; j++;
        }
        out[o] = 0;
        return;
    }
}
static void http_scan_charset(const char *h, u32 hlen){
    http_scan_charset_to(h, hlen, g_http_charset, sizeof(g_http_charset));
}
/* O213: scan one Strict-Transport-Security header value (first
 * match, case-insensitive name). Mirrors http_scan_location_to. */
static void http_scan_sts_to(const char *h, u32 hlen, char *out, u32 cap){
    out[0] = 0;
    for(u32 i = 0; i + 26 < hlen; i++){
        if(i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "strict-transport-security:";
        while(k < 26){
            char a = h[i + k]; if(a >= 'A' && a <= 'Z') a += 32;
            if(a != pat[k]) break;
            k++;
        }
        if(k != 26) continue;
        u32 j = i + 26;
        while(j < hlen && (h[j] == ' ' || h[j] == '\t')) j++;
        u32 o = 0;
        while(j < hlen && h[j] != '\r' && h[j] != '\n' && o + 1 < cap) out[o++] = h[j++];
        out[o] = 0;
        return;
    }
}
static void http_scan_location_to(const char *h, u32 hlen, char *out, u32 cap){
    out[0] = 0;
    for(u32 i = 0; i + 9 < hlen; i++){
        if(i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "location:";
        while(k < 9){
            char a = h[i + k]; if(a >= 'A' && a <= 'Z') a += 32;
            if(a != pat[k]) break;
            k++;
        }
        if(k != 9) continue;
        u32 j = i + 9;
        while(j < hlen && (h[j] == ' ' || h[j] == '\t')) j++;
        u32 o = 0;
        while(j < hlen && h[j] != '\r' && h[j] != '\n' && o + 1 < cap) out[o++] = h[j++];
        out[o] = 0;
        return;
    }
}
static void http_scan_location(const char *h, u32 hlen){
    http_scan_location_to(h, hlen, g_http_location, sizeof(g_http_location));
}

/* ---------------- o187: file download helpers ----------------
 * Filename parsing/sanitising lives here (header-scan helpers only);
 * the drain-state helpers (pick path / sink / activate / finish) sit
 * just above http_drain, after the http_drain_t definition. */
#define DL_MAX (64u * 1024u * 1024u)   /* one download, sanity cap */
static u32 dl_slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void dl_put_u64(u64 v) {
    char nb[24]; int nn = 0;
    if (!v) nb[nn++] = '0';
    else { char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; }
    nb[nn] = 0; serial_text(nb);
}
/* Keep only [A-Za-z0-9._-], map the rest to '_', strip leading dots.
 * Returns the sanitised length (0 = nothing usable left). */
static u32 dl_sanitize(const char *in, char *out, u32 cap) {
    u32 o = 0;
    for (u32 i = 0; in[i] && o + 1 < cap; i++) {
        char c = in[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        out[o++] = ok ? c : '_';
    }
    out[o] = 0;
    u32 s = 0;
    while (out[s] == '.') s++;
    if (s) { u32 j = 0; while (out[s + j]) { out[j] = out[s + j]; j++; } out[j] = 0; o = j; }
    return o;
}
/* URL-tail fallback: last '/' segment of req_path, cut at '?'/'#'. */
static void dl_url_name(const char *path, char *out, u32 cap) {
    out[0] = 0;
    if (!path) return;
    const char *tail = path;
    for (const char *p = path; *p; p++) if (*p == '/') tail = p + 1;
    char raw[128]; u32 o = 0;
    while (tail[o] && tail[o] != '?' && tail[o] != '#' && o + 1 < sizeof(raw)) { raw[o] = tail[o]; o++; }
    raw[o] = 0;
    dl_sanitize(raw, out, cap);
}
static int dl_hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
/* Scan one Content-Disposition header line. Sets *is_attach when the
 * value starts with "attachment"; out gets the filename (filename*=
 * RFC 5987 preferred, else filename=), or "" when none. The header
 * region is (h, hlen); matching is case-insensitive, line-anchored. */
static void http_scan_cd_to(const char *h, u32 hlen, char *out, u32 cap, bool *is_attach) {
    out[0] = 0; *is_attach = false;
    for (u32 i = 0; i + 19 < hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        u32 k = 0; const char *pat = "content-disposition:";
        while (k < 20) {
            char a = h[i + k]; if (a >= 'A' && a <= 'Z') a += 32;
            if (a != pat[k]) break;
            k++;
        }
        if (k != 20) continue;
        u32 j = i + 20, le = j;
        while (le < hlen && h[le] != '\r' && h[le] != '\n') le++;
        while (j < le && (h[j] == ' ' || h[j] == '\t')) j++;
        u32 a = 0; const char *ap = "attachment";
        while (a < 10 && j + a < le) {
            char c = h[j + a]; if (c >= 'A' && c <= 'Z') c += 32;
            if (c != ap[a]) break;
            a++;
        }
        if (a != 10) return;   /* present but not an attachment */
        *is_attach = true;
        /* filename*= first (RFC 5987: charset''pct-encoded). */
        for (u32 q = j; q + 10 < le; q++) {
            u32 m = 0; const char *fp = "filename*=";
            while (m < 10) {
                char c = h[q + m]; if (c >= 'A' && c <= 'Z') c += 32;
                if (c != fp[m]) break;
                m++;
            }
            if (m != 10) continue;
            u32 v = q + 10;
            while (v < le && (h[v] == ' ' || h[v] == '\t')) v++;
            u32 cs = v;
            while (v < le && h[v] != '\'') v++;
            bool utf8 = (v - cs == 5);
            if (utf8) {
                const char *u8 = "utf-8"; u32 t = 0;
                while (t < 5) { char c = h[cs + t]; if (c >= 'A' && c <= 'Z') c += 32; if (c != u8[t]) break; t++; }
                utf8 = (t == 5);
            }
            if (!utf8 || v >= le) break;
            v++;   /* past first ' */
            while (v < le && h[v] != '\'') v++;
            if (v >= le) break;
            v++;   /* past second ', value starts */
            u32 o = 0;
            while (v < le && h[v] != ';' && h[v] != '\r' && h[v] != '\n' && o + 1 < cap) {
                if (h[v] == '%' && v + 2 < le && dl_hexv(h[v + 1]) >= 0 && dl_hexv(h[v + 2]) >= 0) {
                    out[o++] = (char)(dl_hexv(h[v + 1]) * 16 + dl_hexv(h[v + 2])); v += 3;
                } else out[o++] = h[v++];
            }
            out[o] = 0;
            if (o) return;
            break;
        }
        /* filename= (quoted with \ escapes, or bare token). */
        for (u32 q = j; q + 9 < le; q++) {
            u32 m = 0; const char *fp = "filename=";
            while (m < 9) {
                char c = h[q + m]; if (c >= 'A' && c <= 'Z') c += 32;
                if (c != fp[m]) break;
                m++;
            }
            if (m != 9) continue;
            if (q + 9 < le && h[q + 9] == '*') continue;   /* the *= form, handled above */
            u32 v = q + 9;
            while (v < le && (h[v] == ' ' || h[v] == '\t')) v++;
            u32 o = 0;
            if (v < le && h[v] == '"') {
                v++;
                while (v < le && h[v] != '"' && o + 1 < cap) {
                    if (h[v] == '\\' && v + 1 < le) v++;
                    out[o++] = h[v++];
                }
            } else {
                while (v < le && h[v] != ';' && h[v] != ' ' && h[v] != '\t' && h[v] != '\r' && h[v] != '\n' && o + 1 < cap) out[o++] = h[v++];
            }
            out[o] = 0;
            return;
        }
        return;
    }
}

/* o189: request-line path cap raised 376 -> 1024 (o186 gap), Cookie
   header cap raised 512 -> 2048 (o181 section 9.1). The four builders
   below used absolute rn caps that bit each other (path 380, Host 480,
   Cookie 700, extra 1900...): a long path starved Host and a full
   cookie jar starved the tail. Segments now append through req_app*()
   bounded by the buffer end, with reserves so Host is always written
   whole and the terminator always fits. */
#define NET_REQ_PATH_CAP 1024
#define NET_REQ_COOKIE_CAP 2048
static void req_app(char *req, u32 *rn, u32 cap, const char *s) {
    while (*s && *rn + 1 < cap) req[(*rn)++] = *s++;
}
static void req_app_lim(char *req, u32 *rn, u32 cap, const char *s, u32 lim) {
    while (*s && lim && *rn + 1 < cap) { req[(*rn)++] = *s++; lim--; }
}
static void req_app_res(char *req, u32 *rn, u32 cap, u32 reserve, const char *s) {
    u32 end = cap > reserve ? cap - reserve : 0;
    while (*s && *rn + 1 < end) req[(*rn)++] = *s++;
}
static void req_app_n_res(char *req, u32 *rn, u32 cap, u32 reserve, const char *s, u32 n) {
    u32 end = cap > reserve ? cap - reserve : 0;
    for (u32 i = 0; i < n && *rn + 1 < end; i++) req[(*rn)++] = s[i];
}
/* o218-drain: length of an optional header block excluding one trailing
   CRLF. hdrs_app/cache_cond_add build blocks as "Name: value\r\n" lines;
   the builders below terminate the last line themselves with the leading
   CRLF of the next block, so a trailing CRLF here would emit a blank
   line and split the request in two on the server (o208 B6: the server
   answered the phantom second request "User-Agent: ..." with a 373 B
   400 page, and the drain then counted it as body). */
static u32 hdr_block_len(const char *s) {
    u32 n = 0; while (s[n]) n++;
    if (n >= 2 && s[n-2] == '\r' && s[n-1] == '\n') n -= 2;
    else if (n >= 1 && s[n-1] == '\n') n -= 1;
    return n;
}
long net_http_get(const char* url, char* out, u64 cap){
    if(!present || net_busy) return -1;
    if(!(url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]==':'&&url[5]=='/'&&url[6]=='/')) return -1;
    const char* p = url + 7;
    char host[96]; u32 hn = 0;
    while(*p && *p != '/' && *p != ':' && hn < 95) host[hn++] = *p++;
    host[hn] = 0;
    u32 port = 80;
    if(*p == ':'){ p++; port = 0; while(*p >= '0' && *p <= '9'){ port = port * 10 + (u32)(*p - '0'); p++; } }
    if(!*p){ p = "/"; }
    const char* path = p;
    if(!hn) return -1;
    net_busy = true;
    long result = -1;
    u32 ip = 0;
    if(!host_is_ip(host, &ip) && !dns_resolve_locked(host, &ip)){ net_busy = false; return -1; }
    { char is[16]; net_format_ip(ip, is); serial_text("[NET] http host "); serial_text(host); serial_text(" -> "); serial_text(is); serial_text("\r\n"); }
    kmemset(&tc, 0, sizeof(tc));
    tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = ip; tc.dst_port = (u16)port;
    tc.src_port = tcp_sport_counter++; if(tcp_sport_counter > 60000) tcp_sport_counter = 50000;
    u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
    tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
    tcp_rxlen = 0; tc.fin_got = false; tc.rst_got = false;
    bool connected = false;
    for(int attempt = 0; attempt < 3 && !connected; attempt++){
        tc.snd_nxt = iss;
        tcp_send(TF_SYN, 0, 0);
        u64 dl = sched_ticks_count() + 250;
        while(tc.state != 2 && !tc.rst_got && sched_ticks_count() < dl){ net_poll(); thread_sleep_ticks(1); }
        connected = (tc.state == 2);
    }
    if(connected && !tc.rst_got){
        static char req[2048]; u32 rn = 0;
        req_app(req, &rn, sizeof(req), "GET ");
        req_app_lim(req, &rn, sizeof(req), path, NET_REQ_PATH_CAP);
        req_app(req, &rn, sizeof(req), " HTTP/1.0\r\nHost: ");
        req_app(req, &rn, sizeof(req), host);
        req_app(req, &rn, sizeof(req), "\r\nUser-Agent: AlexOS/" LONGOS_VERSION "\r\n\r\n");
        req[rn] = 0;
        u32 req_seq = tc.snd_nxt;
        tcp_send(TF_PSH | TF_ACK, (const u8*)req, rn);
        u64 dl = sched_ticks_count() + 200;              /* await data ack, else retransmit once */
        while(seq_before(tc.snd_una, req_seq + rn) && !tc.fin_got && sched_ticks_count() < dl){ net_poll(); thread_sleep_ticks(1); }
        if(seq_before(tc.snd_una, req_seq + rn) && !tc.fin_got){ tc.snd_nxt = req_seq; tcp_send(TF_PSH | TF_ACK, (const u8*)req, rn); }
        u64 overall = sched_ticks_count() + 1500;        /* 15 s cap */
        u64 last_data = sched_ticks_count(); u32 last_len = 0;
        while(!tc.fin_got && sched_ticks_count() < overall){
            net_poll(); thread_sleep_ticks(1);
            if(tcp_rxlen != last_len){ last_len = tcp_rxlen; last_data = sched_ticks_count(); }
            else if(tcp_rxlen > 0 && sched_ticks_count() - last_data > 200) break;   /* idle 2 s after data */
        }
        tcp_send(TF_FIN | TF_ACK, 0, 0);
        tcp_pump(20);
        /* split headers/body: CRLFCRLF, with an LF-only fallback */
        u32 bl = tcp_rxlen, body_off = 0;
        for(u32 i = 0; i + 3 < bl; i++)
            if(tcp_rxbuf[i]=='\r'&&tcp_rxbuf[i+1]=='\n'&&tcp_rxbuf[i+2]=='\r'&&tcp_rxbuf[i+3]=='\n'){ body_off = i + 4; break; }
        if(!body_off)
            for(u32 i = 0; i + 1 < bl; i++)
                if(tcp_rxbuf[i]=='\n'&&tcp_rxbuf[i+1]=='\n'){ body_off = i + 2; break; }
        /* o179: misaligned head -> fail, not a body (same as http_drain). */
        bool head_ok = true;
        if(body_off && (bl < 5 || tcp_rxbuf[0]!='H' || tcp_rxbuf[1]!='T' || tcp_rxbuf[2]!='T' || tcp_rxbuf[3]!='P' || tcp_rxbuf[4]!='/')) head_ok = false;
        u64 want_len = 0; bool has_want = false;
        /* Transfer-Encoding: chunked (N2): many real servers answer
           chunked even to HTTP/1.0 requests; without decoding, the
           caller got raw chunk-size lines as body garbage. Decode in
           place — decoding only shrinks the data, so a forward copy
           with wp <= rp throughout is safe. Trailers are dropped. */
        if(body_off){
            bool chunked = false;
            for(u32 i = 0; i + 18 < body_off && !chunked; i++){
                const char* pat = "transfer-encoding";
                u32 k = 0;
                while(k < 17){
                    char a = tcp_rxbuf[i + k]; if(a >= 'A' && a <= 'Z') a += 32;
                    if(a != pat[k]) break;
                    k++;
                }
                if(k == 17){
                    u32 j = i + 17;
                    while(j < body_off && tcp_rxbuf[j] != '\n'){
                        char a = tcp_rxbuf[j]; if(a >= 'A' && a <= 'Z') a += 32;
                        if(a == 'c' && j + 6 < body_off){
                            const char* cw = "chunked"; u32 m = 0;
                            while(m < 7){ char b2 = tcp_rxbuf[j + m]; if(b2 >= 'A' && b2 <= 'Z') b2 += 32; if(b2 != cw[m]) break; m++; }
                            if(m == 7){ chunked = true; break; }
                        }
                        j++;
                    }
                }
            }
            if(chunked){
                u32 rp = body_off, wp = body_off;
                while(rp < bl){
                    u32 sz = 0; bool any = false;
                    while(rp < bl){
                        char c = tcp_rxbuf[rp]; u32 v;
                        if(c >= '0' && c <= '9') v = (u32)(c - '0');
                        else if(c >= 'a' && c <= 'f') v = (u32)(c - 'a' + 10);
                        else if(c >= 'A' && c <= 'F') v = (u32)(c - 'A' + 10);
                        else break;
                        sz = sz * 16 + v; rp++; any = true;
                    }
                    while(rp < bl && tcp_rxbuf[rp] != '\n') rp++;   /* size-line rest (extensions) */
                    if(rp < bl) rp++;
                    if(!any || sz == 0) break;                      /* terminal chunk: trailers ignored */
                    u32 n = sz; if(rp + n > bl) n = bl - rp;
                    kmemcpy(tcp_rxbuf + wp, tcp_rxbuf + rp, n);
                    wp += n; rp += sz;
                    if(rp + 1 < bl && tcp_rxbuf[rp] == '\r' && tcp_rxbuf[rp + 1] == '\n') rp += 2;
                    else if(rp < bl && tcp_rxbuf[rp] == '\n') rp++;
                    if(n < sz) break;                               /* capture truncated mid-chunk */
                }
                bl = wp;
            }
            /* o179: Content-Length check (non-chunked only). */
            if(!chunked){
                for(u32 i = 0; i + 15 < body_off && !has_want; i++){
                    if(i && tcp_rxbuf[i - 1] != '\n') continue;
                    const char *pat = "content-length:"; u32 k = 0;
                    while(k < 15){ char a = tcp_rxbuf[i + k]; if(a >= 'A' && a <= 'Z') a += 32; if(a != pat[k]) break; k++; }
                    if(k == 15){
                        u32 j = i + 15;
                        while(j < body_off && (tcp_rxbuf[j] == ' ' || tcp_rxbuf[j] == '\t')) j++;
                        u64 v = 0;
                        while(j < body_off && tcp_rxbuf[j] >= '0' && tcp_rxbuf[j] <= '9'){ v = v * 10 + (u64)(tcp_rxbuf[j] - '0'); j++; }
                        want_len = v; has_want = true;
                    }
                }
            }
        }
        char code[4] = {'0','0','0',0};                  /* HTTP/1.x NNN */
        if(bl > 9){ code[0] = tcp_rxbuf[9]; code[1] = tcp_rxbuf[10]; code[2] = tcp_rxbuf[11]; }
        serial_text("[NET] http "); serial_text(code); serial_text(" bytes=");
        { char nb[12]; int nn = 0; u32 v = bl - body_off; if(!v) nb[nn++] = '0'; char t[12]; int tn = 0; while(v){ t[tn++] = (char)('0' + v % 10); v /= 10; } while(tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
        serial_text("\r\n");
        u32 body_len = bl - body_off;
        u32 ncopy = body_len > cap ? (u32)cap : body_len;
        kmemcpy(out, tcp_rxbuf + body_off, ncopy);
        result = (head_ok && (!has_want || body_len == want_len)) ? (long)ncopy : -1;
    }
    tc.active = false; tc.state = 0;
    net_busy = false;
    return result;
}

/* ---------------- o211: HTTP cache lookup (public) ----------------
 * Fresh-hit lookup in the HTTP memory cache, same semantics as the
 * lookup inside net_http_get_cb (fresh iff !no_cache && expires_tick
 * && now < expires_tick). Used by fetch_binary (browser.c) and the
 * o211 preload pass. Returns body length, or -1. */
long net_http_cache_lookup(const char *url, u8 *out, u32 cap) {
    long n;
    if (!url || !out || !cap) return -1;
    cache_ensure();
    net_rx_lock();
    {
        int ci = cache_find_vary(url, "");   /* o216: no headers to compare — only vary-empty entries hit */
        if (ci < 0) {
            cache_miss_n++;
            serial_text("[CACHE] miss url=");
            cache_print_url(url);
            serial_text("\r\n");
            net_rx_unlock();
            return -1;
        }
        {
            cache_ent_t *e = &cache_tab[ci];
            u64 now = sched_ticks_count();
            if (e->no_cache || !e->expires_tick || now >= e->expires_tick) {
                cache_miss_n++;
                serial_text("[CACHE] stale url=");
                cache_print_url(url);
                serial_text("\r\n");
                net_rx_unlock();
                return -1;
            }
            n = (long)(e->len > cap ? cap : e->len);
            kmemcpy(out, e->body, (u32)n);
            cache_touch(ci);
            cache_hits++;
            g_http_status = 200;
            serial_text("[CACHE] hit len=");
            serial_hex32((u32)n);
            serial_text(" url=");
            cache_print_url(url);
            serial_text("\r\n");
        }
    }
    net_rx_unlock();
    return n;
}

/* ---------------- o211: persistent HTTP/2 connection ----------------
 * One h2 connection per origin (a single static record: h2
 * multiplexes, so one connection is enough; the HTTP/1.1 pool keeps
 * its own PER_HOST cap of 2). Lookup is by (scheme, host, port);
 * liveness is re-checked on lookup (TCP slot active + no RST/FIN,
 * TLS session open); idle past H2CONN_IDLE_TTL it is closed on the
 * next lookup. A GOAWAY'd connection is closed after its open
 * streams drain.
 *
 * Lock discipline (o179 option B, o204 line 136): the record is only
 * touched by the fetch caller (browser/shell thread); the leaf
 * spinlock h2conn_lock wraps pure-memory ops only -- never the I/O
 * close (tls_sess_close sends close_notify, net_tcp_slot_free sends
 * FIN), which runs after the record is marked invalid under the lock.
 * I/O beats take lx_net_lock (net_busy, 500-tick deadline, sleeps)
 * first, then net_rx_lock, and never hold either across a sleep. The
 * h2m frame loop runs synchronously in the caller's thread, exactly
 * like o210's h2_get. */
#define H2CONN_MAGIC 0x4832434Eu   /* "H2CN" */
#define H2CONN_IDLE_TTL 6000u     /* ticks (10 ms): 60 s idle TTL */
static h2conn_t h2conn;
static volatile int h2conn_lock_word = 0;
static void h2conn_lock(void){ while(__sync_lock_test_and_set(&h2conn_lock_word, 1)) __asm__ volatile("pause"); }
static void h2conn_unlock(void){ __sync_lock_release(&h2conn_lock_word); }

static bool h2conn_valid_nolock(void) {
    return h2conn.magic == H2CONN_MAGIC && h2conn.valid;
}

static void h2conn_close(void) {
    bool was_tls;
    int slot, idx;
    h2conn_lock();
    if (!h2conn_valid_nolock()) { h2conn_unlock(); return; }
    was_tls = h2conn.is_tls;
    slot = h2conn.tcp_slot;
    idx = h2conn.tls_idx;
    h2conn.valid = false;
    h2conn.tcp_slot = -1;
    h2conn.tls_idx = -1;
    h2conn_unlock();
    if (was_tls && idx >= 0) { tls_sess_close(idx); tls_sess_free(idx); }
    if (slot >= 0) net_tcp_slot_free(slot);
    serial_text("[H2M] conn closed\r\n");
}

static bool h2conn_alive_nolock(void) {
    if (!h2conn_valid_nolock()) return false;
    if (h2conn.tcp_slot < 0 || h2conn.tcp_slot >= TCP_SLOTS) return false;
    if (!tc_slots[h2conn.tcp_slot].active ||
        tc_slots[h2conn.tcp_slot].rst_got ||
        tc_slots[h2conn.tcp_slot].fin_got) return false;
    if (h2conn.is_tls && !tls_sess_open(h2conn.tls_idx)) return false;
    return true;
}

/* Lookup by (scheme, host, port). Returns &h2conn, or 0. A stale or
 * idle connection is closed (outside the leaf lock) and 0 returned. */
static h2conn_t *h2conn_lookup(bool is_tls, const char *host, u16 port) {
    h2conn_lock();
    if (!h2conn_valid_nolock() || h2conn.is_tls != is_tls ||
        h2conn.port != port || !ck_streq(h2conn.host, host)) {
        h2conn_unlock();
        return 0;
    }
    if (!h2conn_alive_nolock()) {
        h2conn_unlock();
        h2conn_close();
        return 0;
    }
    if (sched_ticks_count() - h2conn.last_used > H2CONN_IDLE_TTL) {
        h2conn_unlock();
        h2conn_close();
        return 0;
    }
    h2conn.last_used = sched_ticks_count();
    h2conn_unlock();
    return &h2conn;
}

/* --- h2m io adapters over the connection's TCP slot / TLS session --- */
static int h2m_tcp_send(void *ctx, const u8 *data, u32 len) {
    h2conn_t *c = (h2conn_t *)ctx;
    return net_tcp_conn_send(c->tcp_slot, data, len) ? 0 : -1;
}
static int h2m_tcp_recv(void *ctx, u8 *out, u32 cap) {
    h2conn_t *c = (h2conn_t *)ctx;
    int r = net_tcp_conn_read(c->tcp_slot, out, cap, 100);
    if (r < 0 && c->tcp_slot >= 0 && c->tcp_slot < TCP_SLOTS &&
        tc_slots[c->tcp_slot].active && !tc_slots[c->tcp_slot].rst_got)
        return 0;   /* transient net_busy contention, not a dead conn */
    return r;
}
static int h2m_tls_send(void *ctx, const u8 *data, u32 len) {
    h2conn_t *c = (h2conn_t *)ctx;
    u32 off = 0;
    /* tls_sess_write caps each call at 4096 and reports the (possibly
     * truncated) count, so chunk explicitly; h2 frames are <= 2057. */
    while (off < len) {
        u32 n = len - off > 4096 ? 4096 : len - off;
        int r;
        if (!lx_net_lock()) return -1;
        net_rx_lock();
        r = tls_sess_write(c->tls_idx, data + off, n);
        net_rx_unlock();
        net_busy = false;
        if (r <= 0) return -1;
        off += (u32)r;
    }
    return 0;
}
static int h2m_tls_recv(void *ctx, u8 *out, u32 cap) {
    h2conn_t *c = (h2conn_t *)ctx;
    int r;
    if (!lx_net_lock()) {
        /* o211: the pool TLS read path never pumps the network (see
         * below); pump here too so a contended lock does not also
         * starve the intake. No lock is held on this path. */
        net_poll();
        return 0;   /* busy: nothing yet, retry later */
    }
    net_rx_lock();
    r = tls_sess_read(c->tls_idx, out, cap);
    net_rx_unlock();
    net_busy = false;
    if (r == 0 && !tls_sess_open(c->tls_idx)) return -1;  /* peer closed */
    if (r == 0) {
        /* o211 (run2 B5 / run3 B1): net.c is polling-only -- the
         * chip's interrupts stay masked and every receive is
         * harvested by net_poll(). The pool TLS read chain
         * (tls_sess_read -> tls13_read_nb -> tls_recv_avail ->
         * net_tcp_slot_read_nb) only copies from the slot rxbuf and
         * never pumps, and h2_recv_exact only sleeps between
         * retries, so an h2m open/drive waited on the beat thread
         * happening to pump -- and timed out after 15 s
         * (H2_FRAME_TICKS) when it did not. The legacy path does
         * not hit this because net_tcp_read pumps in its wait loop.
         * Pump here (locks already released above) so the h2m TLS
         * path is self-pumping like every other blocking helper. */
        net_poll();
    }
    return r;
}

/* Drive one pool session's handshake to completion (0), failure (-1),
 * or the 30 s deadline. Each beat takes lx_net_lock then net_rx_lock
 * and never holds either across the sleep between beats. */
static int h2conn_tls_hs(int idx) {
    u64 dl = sched_ticks_count() + 3000;
    while (sched_ticks_count() < dl) {
        int r;
        if (!lx_net_lock()) { thread_sleep_ticks(1); net_poll(); continue; }
        net_rx_lock();
        r = tls_sess_hs_step(idx);
        net_rx_unlock();
        net_busy = false;
        if (r == 0) return 0;
        if (r < 0) return -1;
        net_poll();
        thread_sleep_ticks(1);
    }
    return -1;
}

/* Open a fresh h2 connection for (is_tls, host, port, ip). Returns 0,
 * -1 on failure (partial connection closed), or -2 when the TLS peer
 * did not negotiate h2 (the caller falls back to its legacy HTTP/1.0
 * path, which opens its own connection). The session deadline is
 * 120 s from now (same cap as o210's h2_get). */
static int h2conn_open(bool is_tls, const char *host, u16 port, u32 ip) {
    h2_io_t io;
    int slot, idx = -1;
    u64 dl;
    if (h2conn_valid_nolock()) h2conn_close();
    slot = net_tcp_slot_alloc();
    if (slot < 0) return -1;
    if (!net_tcp_conn_connect(slot, ip, port)) {
        net_tcp_slot_free(slot);
        return -1;
    }
    if (is_tls) {
        const char *alpn;
        tls_store_ensure();
        idx = tls_sess_alloc();
        if (idx < 0) { net_tcp_slot_free(slot); return -1; }
        tls_sess_begin(idx, host, slot);
        if (h2conn_tls_hs(idx) < 0) {
            tls_sess_close(idx); tls_sess_free(idx);
            net_tcp_slot_free(slot);
            return -1;
        }
        alpn = tls_sess_alpn(idx);
        if (!alpn || alpn[0] != 'h' || alpn[1] != '2' || alpn[2] != 0) {
            /* No h2 negotiated: close ours; the caller falls back to
             * its legacy HTTP/1.0 path over a fresh TLS connection. */
            tls_sess_close(idx); tls_sess_free(idx);
            net_tcp_slot_free(slot);
            return -2;
        }
        /* A bad chain fails hs_step before we get here (o188 checks
         * run inside the handshake); a completed handshake is pinned. */
    }
    h2conn_lock();
    h2conn.magic = H2CONN_MAGIC;
    h2conn.valid = true;
    h2conn.is_tls = is_tls;
    {
        u32 i = 0;
        while (host[i] && i + 1 < sizeof(h2conn.host)) {
            h2conn.host[i] = host[i];
            i++;
        }
        h2conn.host[i] = 0;
    }
    h2conn.port = port;
    h2conn.ip = ip;
    h2conn.tcp_slot = slot;
    h2conn.tls_idx = idx;
    h2conn.last_used = sched_ticks_count();
    h2conn_unlock();
    io.ctx = &h2conn;
    if (is_tls) { io.send = h2m_tls_send; io.recv_some = h2m_tls_recv; }
    else { io.send = h2m_tcp_send; io.recv_some = h2m_tcp_recv; }
    dl = sched_ticks_count() + 12000;
    if (h2m_open(&h2conn.sess, &io, dl) < 0) {
        h2conn_close();
        return -1;
    }
    serial_text("[H2M] conn open ");
    serial_text(host);
    serial_text(is_tls ? " tls\r\n" : " h2c\r\n");
    return 0;
}

/* o211: negative cache for origins that did not negotiate h2. Without
 * it every fetch to an HTTP/1.1-only origin would pay two TLS
 * handshakes (a failed h2 probe, then the legacy path). 4 entries,
 * 60 s TTL, pure memory under the h2conn leaf lock. */
#define NOH2_N 4
typedef struct {
    char host[96];
    u16 port;
    bool is_tls;
    u64 until;
} noh2_ent_t;
static noh2_ent_t noh2_tab[NOH2_N];
static u32 noh2_magic;
#define NOH2_MAGIC 0x4E4F4832u   /* "NOH2" */
static void noh2_ensure(void) {
    if (noh2_magic != NOH2_MAGIC) {
        int i;
        for (i = 0; i < NOH2_N; i++) {
            noh2_tab[i].host[0] = 0;
            noh2_tab[i].port = 0;
            noh2_tab[i].is_tls = false;
            noh2_tab[i].until = 0;
        }
        noh2_magic = NOH2_MAGIC;
    }
}
static bool noh2_known(bool is_tls, const char *host, u16 port) {
    int i;
    u64 now;
    noh2_ensure();
    now = sched_ticks_count();
    h2conn_lock();
    for (i = 0; i < NOH2_N; i++) {
        if (noh2_tab[i].is_tls == is_tls && noh2_tab[i].port == port &&
            ck_streq(noh2_tab[i].host, host) && now < noh2_tab[i].until) {
            h2conn_unlock();
            return true;
        }
    }
    h2conn_unlock();
    return false;
}
static void noh2_remember(bool is_tls, const char *host, u16 port) {
    int i, worst = 0;
    u64 now, wuntil = 0xFFFFFFFFFFFFFFFFu;
    noh2_ensure();
    now = sched_ticks_count();
    h2conn_lock();
    for (i = 0; i < NOH2_N; i++) {
        if (noh2_tab[i].until < wuntil) { wuntil = noh2_tab[i].until; worst = i; }
        if (noh2_tab[i].is_tls == is_tls && noh2_tab[i].port == port &&
            ck_streq(noh2_tab[i].host, host)) { worst = i; break; }
    }
    {
        u32 k = 0;
        while (host[k] && k + 1 < sizeof(noh2_tab[worst].host)) {
            noh2_tab[worst].host[k] = host[k];
            k++;
        }
        noh2_tab[worst].host[k] = 0;
    }
    noh2_tab[worst].port = port;
    noh2_tab[worst].is_tls = is_tls;
    noh2_tab[worst].until = now + 6000;
    h2conn_unlock();
}

/* PUSH_PROMISE completion: store the pushed body in the HTTP cache
 * when the pushed response carried a cache-control max-age (parsed
 * by the h2m layer from the pushed HEADERS). No max-age means the
 * entry could never be served fresh, so it is not stored. */
static void h2_push_store(void *ctx, const char *url, const u8 *body,
                          u32 len, int status, u32 max_age,
                          bool has_max_age) {
    (void)ctx;
    if (status != 200 || !body || !len) return;
    if (!has_max_age || max_age == 0) return;
    cache_store(url, body, len, "", "", "", max_age, true, false, "", "");
    serial_text("[H2M] push stored ");
    serial_text(url);
    serial_text("\r\n");
}

/* Priority class for a URL, by suffix (o211: CSS/JS ahead of images). */
static u8 h2_cls_for_url(const char *url) {
    u32 n = 0;
    while (url[n]) n++;
    if (n >= 4 && url[n-4] == '.' && url[n-3] == 'c' && url[n-2] == 's' &&
        url[n-1] == 's') return H2M_CLS_CSS;
    if (n >= 3 && url[n-3] == '.' && url[n-2] == 'j' && url[n-1] == 's')
        return H2M_CLS_JS;
    if (n >= 4 && url[n-4] == '.') {
        char e0 = url[n-3], e1 = url[n-2], e2 = url[n-1];
        if (e0 >= 'A' && e0 <= 'Z') e0 += 32;
        if (e1 >= 'A' && e1 <= 'Z') e1 += 32;
        if (e2 >= 'A' && e2 <= 'Z') e2 += 32;
        if ((e0 == 'p' && e1 == 'n' && e2 == 'g') ||
            (e0 == 'j' && e1 == 'p' && e2 == 'g') ||
            (e0 == 'g' && e1 == 'i' && e2 == 'f') ||
            (e0 == 's' && e1 == 'v' && e2 == 'g') ||
            (e0 == 'b' && e1 == 'm' && e2 == 'p') ||
            (e0 == 'i' && e1 == 'c' && e2 == 'o'))
            return H2M_CLS_IMG;
        if (n >= 5 && url[n-5] == '.') {
            char f0 = url[n-4], f1 = url[n-3], f2 = url[n-2], f3 = url[n-1];
            if (f0 >= 'A' && f0 <= 'Z') f0 += 32;
            if (f1 >= 'A' && f1 <= 'Z') f1 += 32;
            if (f2 >= 'A' && f2 <= 'Z') f2 += 32;
            if (f3 >= 'A' && f3 <= 'Z') f3 += 32;
            if ((f0 == 'j' && f1 == 'p' && f2 == 'e' && f3 == 'g') ||
                (f0 == 'w' && f1 == 'e' && f2 == 'b' && f3 == 'p'))
                return H2M_CLS_IMG;
        }
    }
    return H2M_CLS_OTHER;
}

/* Split an https:// or h2c:// URL into (is_tls, host, port, path).
 * Returns 0 or -1. The authority (host[:port]) is rebuilt for the
 * :authority pseudo-header. */
static int h2_split_url(const char *url, bool *is_tls, char *host, u32 hcap,
                        u16 *port, const char **path, char *auth, u32 acap) {
    const char *p;
    bool tls;
    u32 hn = 0;
    if (url[0] == 'h' && url[1] == 't' && url[2] == 't' && url[3] == 'p' &&
        url[4] == 's' && url[5] == ':' && url[6] == '/' && url[7] == '/') {
        tls = true;
        p = url + 8;
        *port = 443;
    } else if (url[0] == 'h' && url[1] == '2' && url[2] == 'c' &&
               url[3] == ':' && url[4] == '/' && url[5] == '/') {
        tls = false;
        p = url + 6;
        *port = 80;
    } else return -1;
    while (*p && *p != '/' && *p != ':' && hn + 1 < hcap)
        host[hn++] = *p++;
    host[hn] = 0;
    if (*p == ':') {
        u32 pv = 0;
        p++;
        while (*p >= '0' && *p <= '9') { pv = pv * 10 + (u32)(*p - '0'); p++; }
        if (pv && pv < 65536) *port = (u16)pv;
    }
    if (!*p) p = "/";
    if (!hn) return -1;
    *is_tls = tls;
    *path = p;
    {
        u32 an = 0;
        while (host[an] && an + 1 < acap) { auth[an] = host[an]; an++; }
        if ((*port != 443 && tls) || (*port != 80 && !tls)) {
            char pb[8];
            int pl = 0;
            u32 pv = *port;
            if (an + 1 < acap) auth[an++] = ':';
            if (pv == 0) pb[pl++] = '0';
            while (pv) { pb[pl++] = (char)('0' + pv % 10); pv /= 10; }
            while (pl > 0 && an + 1 < acap) auth[an++] = pb[--pl];
        }
        auth[an] = 0;
    }
    return 0;
}

/* Drive the earliest open stream on the connection to completion
 * (used to free a peer concurrency slot). A pushed stream completes
 * through the push callback inside the drive (its slot is freed
 * there); a regular stream left open by an earlier failed fetch is
 * released here. Returns 0 when a stream was driven to completion. */
static int h2conn_drive_earliest(h2conn_t *c) {
    int i;
    for (i = 0; i < H2M_MAX_STREAMS; i++) {
        h2m_stream_t *st = &c->sess.streams[i];
        int rc;
        if (!st->id || st->done || st->failed) continue;
        rc = h2m_drive(&c->sess, st->id);
        if (!st->is_push) h2m_release(&c->sess, st->id);
        return rc == 0 ? 0 : -1;
    }
    return -1;
}

/* Fetch one URL over the persistent h2 connection for its origin.
 * Returns body length, or -1 with *err_label set ("noh2" when the
 * peer did not negotiate h2, "goaway", "protocol", "timeout", "tcp",
 * "busy" when the peer concurrent-stream cap is full). On "goaway"
 * the connection is closed (the h2c caller downgrades to HTTP/1.1;
 * the https caller fails honestly, o210口径). A completed 200 body
 * is stored in the HTTP cache (o183 semantics). */
static long h2conn_fetch(bool is_tls, const char *host, u16 port, u32 ip,
                         const char *url, const char *path,
                         const char *auth, u8 cls,
                         u8 *out, u32 cap, const char **err_label) {
    h2conn_t *c = h2conn_lookup(is_tls, host, port);
    u32 id = 0;
    int rc;
    *err_label = "protocol";
    if (!c) {
        int o = h2conn_open(is_tls, host, port, ip);
        if (o == -2) { *err_label = "noh2"; return -1; }
        if (o < 0) { *err_label = "tcp"; return -1; }
        c = &h2conn;
    }
    c->sess.on_push_complete = h2_push_store;
    c->sess.push_ctx = 0;
    c->sess.deadline = sched_ticks_count() + 12000;
    rc = h2m_request(&c->sess, "GET", is_tls ? "https" : "http", path,
                     auth, cls, out, cap, &id);
    if (rc == -2) {
        /* Peer cap full (usually an in-flight pushed stream): drive
         * the earliest open stream to completion, then retry once. */
        if (h2conn_drive_earliest(c) == 0)
            rc = h2m_request(&c->sess, "GET", is_tls ? "https" : "http",
                             path, auth, cls, out, cap, &id);
        if (rc == -2) { *err_label = "busy"; return -1; }
    }
    if (rc < 0) { h2conn_close(); return -1; }
    rc = h2m_drive(&c->sess, id);
    if (rc == -2) { *err_label = "timeout"; h2conn_close(); return -1; }
    if (rc < 0) {
        *err_label = c->sess.goaway ? "goaway" : "protocol";
        if (c->sess.goaway) h2conn_close();
        else h2m_release(&c->sess, id);
        return -1;
    }
    {
        u32 len = 0;
        int status = 0;
        u32 max_age = 0;
        bool has_max_age = false;
        if (h2m_stream_state(&c->sess, id, &len, &status) < 0) {
            h2m_release(&c->sess, id);
            return -1;
        }
        h2m_stream_cc(&c->sess, id, &max_age, &has_max_age);
        h2m_release(&c->sess, id);
        g_http_status = status;
        if (status == 200 && len > 0 && len <= CACHE_ENTRY_CAP)
            cache_store(url, out, len, "", "", "", max_age, has_max_age,
                        false, "", "");
        return (long)len;
    }
}

#define MF_MAX 8           /* h2m stream table size */
#define MF_BUF_CAP CACHE_ENTRY_CAP   /* 256 KiB; overlong bodies RST and
   fall back to the normal fetch_binary path */
/* One entry of a multi-fetch batch. */
typedef struct {
    const char *url;
    char path[512];
    char auth[112];
    u8 cls;
    u8 *buf;
    u32 id;
    bool open, done;
} mf_ent_t;

static void mf_finish(h2conn_t *c, mf_ent_t *e, int *stored) {
    u32 len = 0;
    int status = 0;
    u32 max_age = 0;
    bool has_max_age = false;
    if (h2m_stream_state(&c->sess, e->id, &len, &status) < 0) return;
    h2m_stream_cc(&c->sess, e->id, &max_age, &has_max_age);
    if (status == 200 && len > 0)
        cache_store(e->url, e->buf, len, "", "", "", max_age, has_max_age,
                    false, "", "");
    if (status == 200 && len > 0) (*stored)++;
}

int net_h2_multi_fetch(const char **urls, int n) {
    mf_ent_t ents[MF_MAX];
    int ne = 0, stored = 0, i;
    bool is_tls = false, first = true;
    char host[96];
    u16 port = 0;
    u32 ip = 0;
    h2conn_t *c;
    if (!urls || n <= 0) return -1;
    if (n > MF_MAX) n = MF_MAX;
    /* Parse: single origin only (the browser preload pass guarantees
     * same-origin URLs); anything else is skipped. */
    for (i = 0; i < n; i++) {
        bool tls;
        char h[96];
        u16 p;
        const char *path;
        char auth[112];
        mf_ent_t *e;
        if (!urls[i] || !urls[i][0]) continue;
        if (h2_split_url(urls[i], &tls, h, sizeof(h), &p, &path, auth,
                         sizeof(auth)) < 0) continue;
        /* Already fresh in the cache (e.g. server-pushed): skip the
         * stream, count it as served. */
        {
            static u8 mf_probe[64];
            if (net_http_cache_lookup(urls[i], mf_probe,
                                      sizeof(mf_probe)) >= 0) {
                stored++;
                continue;
            }
        }
        if (first) {
            is_tls = tls;
            {
                u32 k = 0;
                while (h[k] && k + 1 < sizeof(host)) {
                    host[k] = h[k];
                    k++;
                }
                host[k] = 0;
            }
            port = p;
            first = false;
        } else if (tls != is_tls || p != port || !ck_streq(h, host)) {
            continue;
        }
        if (ne >= MF_MAX) break;
        e = &ents[ne++];
        e->url = urls[i];
        {
            u32 k = 0;
            while (path[k] && k + 1 < sizeof(e->path)) {
                e->path[k] = path[k];
                k++;
            }
            e->path[k] = 0;
        }
        {
            u32 k = 0;
            while (auth[k] && k + 1 < sizeof(e->auth)) {
                e->auth[k] = auth[k];
                k++;
            }
            e->auth[k] = 0;
        }
        e->cls = h2_cls_for_url(urls[i]);
        e->buf = 0;
        e->id = 0;
        e->open = false;
        e->done = false;
    }
    if (ne == 0) return -1;
    if (!host_is_ip(host, &ip) && !dns_resolve_locked(host, &ip)) return -1;
    c = h2conn_lookup(is_tls, host, port);
    if (!c) {
        int o = h2conn_open(is_tls, host, port, ip);
        if (o == -2) {
            /* Server does not speak h2: sequential fallback over the
             * legacy paths, still warming the cache. */
            static u8 mf_fallback_buf[524288];
            int fstored = 0;
            for (i = 0; i < ne; i++) {
                long got = is_tls
                    ? net_https_get(ents[i].url, (char *)mf_fallback_buf,
                                    sizeof(mf_fallback_buf))
                    : net_h2c_get(ents[i].url, (char *)mf_fallback_buf,
                                  sizeof(mf_fallback_buf));
                if (got > 0 && g_http_status == 200 &&
                    (u32)got <= CACHE_ENTRY_CAP) {
                    cache_store(ents[i].url, mf_fallback_buf, (u32)got,
                                "", "", "", 0, false, false, "", "");
                    fstored++;
                }
            }
            return fstored;
        }
        if (o < 0) return -1;
        c = &h2conn;
    }
    c->sess.on_push_complete = h2_push_store;
    c->sess.push_ctx = 0;
    c->sess.deadline = sched_ticks_count() + 12000;
    /* Open all streams first (multiplexed), driving the earliest open
     * stream to completion whenever the peer concurrency cap is hit. */
    for (i = 0; i < ne; i++) {
        mf_ent_t *e = &ents[i];
        int tries = 0;
        e->buf = (u8 *)kmalloc(MF_BUF_CAP);
        if (!e->buf) continue;
        while (tries < 2) {
            int rc = h2m_request(&c->sess, "GET",
                                 is_tls ? "https" : "http",
                                 e->path, e->auth, e->cls,
                                 e->buf, MF_BUF_CAP, &e->id);
            if (rc == 0) { e->open = true; break; }
            if (rc == -2) {
                /* Cap hit: drive the earliest open stream to free a
                 * slot, then retry once. */
                int j;
                for (j = 0; j < ne; j++) {
                    if (ents[j].open && !ents[j].done) {
                        int dr = h2m_drive(&c->sess, ents[j].id);
                        if (dr == 0) mf_finish(c, &ents[j], &stored);
                        if (ents[j].buf) {
                            kfree(ents[j].buf);
                            ents[j].buf = 0;
                        }
                        h2m_release(&c->sess, ents[j].id);
                        ents[j].open = false;
                        ents[j].done = true;
                        break;
                    }
                }
                tries++;
                continue;
            }
            break;
        }
        if (!e->open) {
            if (e->buf) { kfree(e->buf); e->buf = 0; }
        }
        if (c->sess.goaway) break;   /* no new streams after GOAWAY */
    }
    /* Drive the remaining open streams to completion (the drive
     * demuxes frames for all streams, so side-completed ones return
     * at once). */
    for (i = 0; i < ne; i++) {
        mf_ent_t *e = &ents[i];
        if (!e->open || e->done) continue;
        {
            int dr = h2m_drive(&c->sess, e->id);
            if (dr == 0) mf_finish(c, e, &stored);
            if (e->buf) { kfree(e->buf); e->buf = 0; }
            h2m_release(&c->sess, e->id);
            e->open = false;
            e->done = true;
        }
        if (c->sess.goaway && i + 1 < ne) {
            /* GOAWAY: in-flight streams may still finish; keep
             * driving the rest, but open nothing new (none left). */
        }
    }
    if (c->sess.goaway) h2conn_close();
    return stored;
}

/* ---------------- HTTPS GET (O39, gap-audit P0) ----------------
   The browser's https:// path: same contract as net_http_get
   (body into out, length or -1) over the O33 TLS client. Trust
   state of the last load is exposed for the UI to report honestly:
   net_https_unpinned() (legacy TOFU flag; since O166 chains must
   anchor in the /CA.BND root store, it is always false after a
   successful connect) and net_https_error() (the TLS failure
   label on -1). */
static bool https_unpinned_flag;
static const char *https_err_label;
bool net_https_unpinned(void){ return https_unpinned_flag; }
const char *net_https_error(void){ return https_err_label; }

/* o210: h2_io adapters. TLS: tls_write/tls_read (legacy singleton,
 * net_busy held by tls_connect). TCP: net_tcp_send/net_tcp_read
 * (slot 0, net_busy held by net_tcp_connect). */
static int h2_tls_send(void *ctx, const u8 *data, u32 len) {
    (void)ctx;
    return tls_write(data, len) < 0 ? -1 : 0;
}
static int h2_tls_recv(void *ctx, u8 *out, u32 cap) {
    (void)ctx;
    return tls_read(out, cap, 300);
}
static int h2_tcp_send(void *ctx, const u8 *data, u32 len) {
    (void)ctx;
    return net_tcp_send(data, len) ? 0 : -1;
}
static int h2_tcp_recv(void *ctx, u8 *out, u32 cap) {
    (void)ctx;
    return net_tcp_read(out, cap, 100);
}

long net_https_get(const char *url, char *out, u64 cap){
    if(!present || net_busy) return -1;
    if(!(url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]=='s'&&url[5]==':'&&url[6]=='/'&&url[7]=='/')) return -1;
    const char *p = url + 8;
    char host[96]; u32 hn = 0;
    while(*p && *p != '/' && *p != ':' && hn < 95) host[hn++] = *p++;
    host[hn] = 0;
    u32 port = 443;
    if(*p == ':'){ p++; port = 0; while(*p >= '0' && *p <= '9'){ port = port * 10 + (u32)(*p - '0'); p++; } }
    if(!*p) p = "/";
    const char *path = p;
    if(!hn) return -1;
    /* o216: https caches too (same Vary rules as the sync/anet paths).
       Fresh hit serves without a connection; a stale entry stages
       conditional headers for the legacy request below (the h2 attempt
       does its own conditional handling via h2conn_fetch's store). */
    char vh_https[768]; vh_https[0] = 0;
    char cond_https[256]; cond_https[0] = 0;
    {
        char ck_e[NET_REQ_COOKIE_CAP]; char sh_e[96]; ck_site_host(sh_e, sizeof(sh_e));
        (void)net_cookie_header(host, path, true, sh_e, "GET", true, ck_e, sizeof(ck_e));
        cache_canon_hdrs(ck_e, "", "", vh_https, sizeof(vh_https));
        cache_ensure();
        net_rx_lock();
        int ci = cache_find_vary(url, vh_https);
        if (ci >= 0) {
            cache_ent_t *e = &cache_tab[ci];
            u64 now = sched_ticks_count();
            if (!e->no_cache && e->expires_tick && now < e->expires_tick) {
                u32 slen = e->len;
                cache_touch(ci);
                cache_hits++;
                g_http_status = 200;
                { int q = 0; while (q < 23 && e->charset[q]) { g_http_charset[q] = e->charset[q]; q++; } g_http_charset[q] = 0; }
                u32 ncopy = slen > cap ? (u32)cap : slen;
                kmemcpy(out, e->body, ncopy);
                serial_text("[CACHE] hit len="); serial_hex32(slen);
                serial_text(" url="); cache_print_url(url); serial_text("\r\n");
                net_rx_unlock();
                return (long)ncopy;
            }
            if (e->etag[0]) cache_cond_add(cond_https, sizeof(cond_https), "If-None-Match", e->etag);
            if (e->lastmod[0]) cache_cond_add(cond_https, sizeof(cond_https), "If-Modified-Since", e->lastmod);
            cache_miss_n++;
            serial_text("[CACHE] reval url="); cache_print_url(url); serial_text("\r\n");
        } else {
            cache_miss_n++;
            serial_text("[CACHE] miss url="); cache_print_url(url); serial_text("\r\n");
        }
        net_rx_unlock();
    }
    /* o211: try the persistent h2 connection first. A live connection
     * for this origin serves the fetch with no new handshake; a fresh
     * one is opened (TCP + pool TLS, ALPN must be h2). "noh2" (peer
     * did not negotiate h2) and "tcp" (connect failed) fall through
     * to the legacy path below; any other failure is honest. */
    {
        char auth[112];
        u32 an = 0;
        const char *herr = 0;
        u32 ip = 0;
        long hn2;
        while (host[an]) { auth[an] = host[an]; an++; }
        if (port != 443) {
            char pb[8]; int pl = 0; u32 pv = port;
            auth[an++] = ':';
            if (pv == 0) pb[pl++] = '0';
            while (pv) { pb[pl++] = (char)('0' + pv % 10); pv /= 10; }
            while (pl > 0) auth[an++] = pb[--pl];
        }
        auth[an] = 0;
        https_err_label = 0;
        if (!noh2_known(true, host, (u16)port) &&
            (host_is_ip(host, &ip) || dns_resolve_locked(host, &ip))) {
            hn2 = h2conn_fetch(true, host, (u16)port, ip, url, path, auth,
                               h2_cls_for_url(url), (u8 *)out, (u32)cap,
                               &herr);
            if (hn2 >= 0) {
                https_unpinned_flag = false;
                serial_text("[NET] https h2m ok status=");
                serial_hex32((u32)g_http_status);
                serial_text(" bytes=");
                serial_hex32((u32)hn2);
                serial_text("\r\n");
                return hn2;
            }
            if (herr && ck_streq(herr, "noh2"))
                noh2_remember(true, host, (u16)port);
            else if (!herr || !ck_streq(herr, "tcp")) {
                https_err_label = herr ? herr : "protocol";
                serial_text("[NET] https h2m fail ");
                serial_text(https_err_label);
                serial_text("\r\n");
                return -1;
            }
            /* "tcp": fall through to the legacy path (slot 0 may
             * still connect). */
        }
    }
    /* NB: do NOT take net_busy here — tls_connect's raw session
       open acquires it itself and would refuse us (label "tcp"). */
    https_err_label = 0;
    const char *err = tls_connect(host, (u16)port);
    if(err){
        https_err_label = err;
        serial_text("[NET] https fail "); serial_text(err); serial_text("\r\n");
        return -1;
    }
    https_unpinned_flag = tls_unpinned();
    /* o210: ALPN "h2" means the server wants HTTP/2 over this TLS
     * session. The frame layer takes over from here; anything else
     * falls through to the existing HTTP/1.0 path below. A GOAWAY
     * before the response completes is an honest failure here (no
     * downgrade over the same TLS connection); the h2c path is where
     * the GOAWAY downgrade lives. */
    {
        const char *alpn = tls_get_alpn();
        if (alpn[0] == 'h' && alpn[1] == '2' && alpn[2] == 0) {
            static u8 h2buf[524288];
            h2_io_t io;
            u32 outlen = 0;
            int status = 0, rc;
            char auth[112]; u32 an = 0;
            while (host[an]) { auth[an] = host[an]; an++; }
            if (port != 443) {
                char pb[8]; int pl = 0; u32 pv = port;
                auth[an++] = ':';
                if (pv == 0) pb[pl++] = '0';
                while (pv) { pb[pl++] = (char)('0' + pv % 10); pv /= 10; }
                while (pl > 0) auth[an++] = pb[--pl];
            }
            auth[an] = 0;
            io.send = h2_tls_send; io.recv_some = h2_tls_recv; io.ctx = 0;
            rc = h2_get(&io, "GET", "https", path, auth, h2buf,
                        sizeof(h2buf), &outlen, &status);
            tls_close();
            if (rc == H2_GOAWAY) {
                https_err_label = "goaway";
                serial_text("[NET] https h2 goaway, no downgrade over TLS\r\n");
                return -1;
            }
            if (rc != H2_OK) {
                https_err_label = "protocol";
                serial_text("[NET] https h2 fail\r\n");
                return -1;
            }
            g_http_status = status;
            {
                u32 ncopy = outlen > cap ? (u32)cap : outlen;
                kmemcpy(out, h2buf, ncopy);
                serial_text("[NET] https h2 ok status=");
                serial_hex32((u32)status);
                serial_text(" bytes=");
                serial_hex32(ncopy);
                serial_text("\r\n");
                return (long)ncopy;
            }
        }
    }
    static char req[2048]; u32 rn = 0;
    req_app(req, &rn, sizeof(req), "GET ");
    req_app_lim(req, &rn, sizeof(req), path, NET_REQ_PATH_CAP);
    req_app(req, &rn, sizeof(req), " HTTP/1.0\r\nHost: ");
    req_app(req, &rn, sizeof(req), host);
    { char ck[NET_REQ_COOKIE_CAP]; char sh[96]; ck_site_host(sh, sizeof(sh));
      u32 cl = net_cookie_header(host, path, true, sh, "GET", true, ck, sizeof(ck));
      if (cl) { req_app(req, &rn, sizeof(req), "\r\n"); req_app_n_res(req, &rn, sizeof(req), 512, ck, cl); } }
    if (cond_https[0]) { req_app(req, &rn, sizeof(req), "\r\n"); req_app_res(req, &rn, sizeof(req), 256, cond_https); }
    req_app(req, &rn, sizeof(req), "\r\nUser-Agent: AlexOS/");
    req_app(req, &rn, sizeof(req), LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\nConnection: close\r\nAccept-Encoding: gzip, deflate\r\n\r\n");
    req[rn] = 0;
    static u8 rb[524288];   /* O41: was 16 KiB - real pages were truncated */
    u32 tot = 0;
    if(tls_write((const u8 *)req, rn) >= 0){
        int r;
        while(tot < sizeof(rb) && (r = tls_read(rb + tot, sizeof(rb) - tot, 300)) > 0) tot += (u32)r;
    }
    tls_close();
    /* header/body split, same rules as net_http_get */
    u32 bl = tot, body_off = 0;
    for(u32 i = 0; i + 3 < bl; i++)
        if(rb[i]=='\r'&&rb[i+1]=='\n'&&rb[i+2]=='\r'&&rb[i+3]=='\n'){ body_off = i + 4; break; }
    if(!body_off)
        for(u32 i = 0; i + 1 < bl; i++)
            if(rb[i]=='\n'&&rb[i+1]=='\n'){ body_off = i + 2; break; }
    if(!body_off){ serial_text("[NET] https fail protocol\r\n"); https_err_label = "protocol"; return -1; }
    if(bl < 5 || rb[0]!='H' || rb[1]!='T' || rb[2]!='T' || rb[3]!='P' || rb[4]!='/'){ serial_text("[NET] https fail protocol\r\n"); https_err_label = "protocol"; return -1; }   /* o179: not an HTTP response line */
    g_http_status = (bl > 11) ? (rb[9] - '0') * 100 + (rb[10] - '0') * 10 + (rb[11] - '0') : 0;
    http_scan_location((const char *)rb, body_off);
    http_scan_charset((const char *)rb, body_off);
    /* o216: https legacy path now stores Set-Cookie (same jar as http).
       Flush here: same posture as the HSTS flush below (net_busy set,
       net_rx_lock free). */
    http_scan_set_cookie((const char *)rb, body_off, host, path);
    cookie_flush_if_dirty();
    /* O213: HSTS — record Strict-Transport-Security from https/1.1
     * responses only (the h2 path returns early above and is not
     * recorded; STS on http responses is ignored per RFC 6797 8.1). */
    {
        static char sts[256];
        http_scan_sts_to((const char *)rb, body_off, sts, sizeof(sts));
        if (sts[0]) {
            hsts_note(host, sts);
            /* Fix C (round-1 B5b): flush HERE, not only at the
             * cookie-jar points. The https page path calls
             * net_https_get directly (never net_http_req_cb), and
             * browser_tick returns early when nothing is pending,
             * so net_async_pump never runs after an idle page load —
             * the entry stayed memory-only and the next boot saw an
             * empty table. The flush is dirty-gated (no-op when the
             * table did not change) and runs with net_busy set but
             * net_rx_lock free, the same posture as the site-1 flush. */
            hsts_flush_if_dirty();
        }
    }
    bool chunked = false;
    for(u32 i = 0; i + 18 < body_off && !chunked; i++){
        const char *pat = "transfer-encoding"; u32 k = 0;
        while(k < 17){ char a = (char)rb[i + k]; if(a >= 'A' && a <= 'Z') a += 32; if(a != pat[k]) break; k++; }
        if(k == 17){
            u32 j = i + 17;
            while(j < body_off && rb[j] != '\n'){
                char a = (char)rb[j]; if(a >= 'A' && a <= 'Z') a += 32;
                if(a == 'c' && j + 6 < body_off){
                    const char *cw = "chunked"; u32 m = 0;
                    while(m < 7){ char b2 = (char)rb[j + m]; if(b2 >= 'A' && b2 <= 'Z') b2 += 32; if(b2 != cw[m]) break; m++; }
                    if(m == 7){ chunked = true; break; }
                }
                j++;
            }
        }
    }
    u32 body_len;
    if(chunked){
        u32 rp = body_off, wp = body_off;
        while(rp < bl){
            u32 sz = 0; bool any = false;
            while(rp < bl){
                char c = (char)rb[rp]; u32 v;
                if(c >= '0' && c <= '9') v = (u32)(c - '0');
                else if(c >= 'a' && c <= 'f') v = (u32)(c - 'a' + 10);
                else if(c >= 'A' && c <= 'F') v = (u32)(c - 'A' + 10);
                else break;
                sz = sz * 16 + v; rp++; any = true;
            }
            while(rp < bl && rb[rp] != '\n') rp++;
            if(rp < bl) rp++;
            if(!any || sz == 0) break;
            u32 n = sz; if(rp + n > bl) n = bl - rp;
            kmemcpy(rb + wp, rb + rp, n);
            wp += n; rp += sz;
            if(rp + 1 < bl && rb[rp] == '\r' && rb[rp + 1] == '\n') rp += 2;
            else if(rp < bl && rb[rp] == '\n') rp++;
        }
        body_len = wp - body_off;
    } else body_len = bl - body_off;
    /* o209: Content-Encoding on the (already de-chunked) body. The
       decoded body goes straight to the caller's buffer; an
       unsupported encoding or a failed inflate fails honestly. */
    const u8 *body_ptr = rb + body_off;
    u8 *dec = 0;
    int enc = gz_scan_encoding((const char *)rb, body_off);
    if (enc < 0) { serial_text("[GZ] https unsupported encoding\r\n"); https_err_label = "encoding"; return -1; }
    if (enc) {
        dec = (u8 *)kmalloc(GZ_MAX_DECODED);
        if (!dec) { https_err_label = "encoding"; return -1; }
        u32 decn = 0;
        bool ok = (enc == 1)
            ? img_gzip_inflate(rb + body_off, body_len, dec, GZ_MAX_DECODED, &decn)
            : img_deflate_inflate(rb + body_off, body_len, dec, GZ_MAX_DECODED, &decn);
        if (!ok) { kfree(dec); serial_text("[GZ] https inflate fail\r\n"); https_err_label = "encoding"; return -1; }
        serial_text("[GZ] https ok enc="); serial_hex32((u32)enc);
        serial_text(" wire="); serial_hex32(body_len);
        serial_text(" decoded="); serial_hex32(decn); serial_text("\r\n");
        body_ptr = dec; body_len = decn;
    }
    /* o216: 304 on revalidation serves the stored body (report 200). */
    if (g_http_status == 304 && cond_https[0]) {
        cache_ensure();
        net_rx_lock();
        int ci = cache_find_vary(url, vh_https);
        if (ci >= 0) {
            cache_ent_t *e = &cache_tab[ci];
            cache_touch(ci);
            { char et304[64]; char lm304[48]; char vy304[128];
              http_scan_etag_to((const char *)rb, body_off, et304, sizeof(et304));
              http_scan_lastmod_to((const char *)rb, body_off, lm304, sizeof(lm304));
              http_scan_vary_to((const char *)rb, body_off, vy304, sizeof(vy304));
              u32 ma304 = 0; bool hma304 = false, ns304 = false, nc304 = false;
              http_scan_cc_to((const char *)rb, body_off, &ma304, &hma304, &ns304, &nc304);
              if (hma304) e->expires_tick = sched_ticks_count() + (u64)ma304 * 100u;
              if (et304[0]) cache_copy(e->etag, et304, sizeof(e->etag));
              if (lm304[0]) cache_copy(e->lastmod, lm304, sizeof(e->lastmod));
              if (vy304[0]) {
                  char vk304[256]; bool vs304 = false;
                  cache_vary_key(vh_https, vy304, vk304, sizeof(vk304), &vs304);
                  cache_copy(e->vary, vy304, sizeof(e->vary));
                  cache_copy(e->vary_key, vk304, sizeof(e->vary_key));
                  e->vary_star = vs304;
              }
              e->no_cache = nc304;
            }
            u32 slen = e->len;
            cache_hits++;
            g_http_status = 200;
            u32 n304 = slen > cap ? (u32)cap : slen;
            kmemcpy(out, e->body, n304);
            serial_text("[CACHE] 304 url="); cache_print_url(url); serial_text("\r\n");
            net_rx_unlock();
            if (dec) kfree(dec);
            return (long)n304;
        }
        net_rx_unlock();
        if (dec) kfree(dec);
        https_err_label = "protocol";
        return -1;
    }
    /* o216: store a fresh 200 (decoded body) unless no-store / Set-Cookie. */
    if (g_http_status == 200 && body_len > 0 && body_len <= CACHE_ENTRY_CAP) {
        char et[64]; char lm[48]; char vy[128]; char cs[24];
        http_scan_etag_to((const char *)rb, body_off, et, sizeof(et));
        http_scan_lastmod_to((const char *)rb, body_off, lm, sizeof(lm));
        http_scan_vary_to((const char *)rb, body_off, vy, sizeof(vy));
        http_scan_charset((const char *)rb, body_off);
        { int q = 0; while (q < 23 && g_http_charset[q]) { cs[q] = g_http_charset[q]; q++; } cs[q] = 0; }
        u32 ma = 0; bool hma = false, ns = false, nc = false;
        http_scan_cc_to((const char *)rb, body_off, &ma, &hma, &ns, &nc);
        if (!hma) {
            u64 dv = 0, ev = 0; bool hd = false, he = false;
            http_scan_dates_to((const char *)rb, body_off, &dv, &hd, &ev, &he);
            if (hd && he && ev > dv) { u64 diff = ev - dv; ma = diff > 0xFFFFFFFFull ? 0xFFFFFFFFu : (u32)diff; hma = true; }
        }
        if (!ns && !http_has_set_cookie((const char *)rb, body_off)) {
            char vk[256]; bool vs = false;
            cache_vary_key(vh_https, vy, vk, sizeof(vk), &vs);
            cache_store(url, body_ptr, body_len, et, lm, cs, ma, hma, nc, vy, vk);
        }
    }
    u32 ncopy = body_len > cap ? (u32)cap : body_len;
    kmemcpy(out, body_ptr, ncopy);
    if (dec) kfree(dec);
    serial_text("[NET] https ok bytes="); serial_hex32(ncopy);
    serial_text(https_unpinned_flag ? " unpinned=1\r\n" : " unpinned=0\r\n");
    return (long)ncopy;
}

/* ---------------- o210: h2c GET ----------------
 * HTTP/2 prior-knowledge over cleartext TCP, same body contract as
 * net_http_get. Returns the body length, -1 on error, or -2 when the
 * server sent GOAWAY before completing the response (the browser
 * downgrades to HTTP/1.1 on -2). net_tcp_connect takes net_busy
 * itself, so this function must NOT pre-take it (same discipline
 * as tls_connect in net_https_get); dns_resolve_locked is safe to
 * call without net_busy (o208 Part A does the same). */
long net_h2c_get(const char *url, char *out, u64 cap) {
    if (!present || net_busy) return -1;
    if (!(url[0] == 'h' && url[1] == '2' && url[2] == 'c' && url[3] == ':' &&
          url[4] == '/' && url[5] == '/')) return -1;
    const char *p = url + 6;
    char host[96]; u32 hn = 0;
    while (*p && *p != '/' && *p != ':' && hn < 95) host[hn++] = *p++;
    host[hn] = 0;
    u32 port = 80;
    if (*p == ':') {
        p++; port = 0;
        while (*p >= '0' && *p <= '9') { port = port * 10 + (u32)(*p - '0'); p++; }
    }
    if (!*p) p = "/";
    const char *path = p;
    if (!hn) return -1;
    https_err_label = 0;
    u32 ip = 0;
    if (!host_is_ip(host, &ip) && !dns_resolve_locked(host, &ip)) return -1;
    { char is[16]; net_format_ip(ip, is); serial_text("[NET] h2c host "); serial_text(host); serial_text(" -> "); serial_text(is); serial_text("\r\n"); }
    /* :authority carries the port when it is not the default. */
    char auth[112]; u32 an = 0;
    while (host[an]) { auth[an] = host[an]; an++; }
    if (port != 80) {
        char pb[8]; int pl = 0; u32 pv = port;
        auth[an++] = ':';
        if (pv == 0) pb[pl++] = '0';
        while (pv) { pb[pl++] = (char)('0' + pv % 10); pv /= 10; }
        while (pl > 0) auth[an++] = pb[--pl];
    }
    auth[an] = 0;
    /* o211: try the persistent h2 connection first (same contract as
     * the https path above). GOAWAY still returns -2 so the caller
     * downgrades to HTTP/1.1; "tcp" falls through to the legacy
     * slot-0 path below. */
    {
        const char *herr = 0;
        long hn2 = h2conn_fetch(false, host, (u16)port, ip, url, path,
                                auth, h2_cls_for_url(url), (u8 *)out,
                                (u32)cap, &herr);
        if (hn2 >= 0) {
            serial_text("[NET] h2c h2m ok status=");
            serial_hex32((u32)g_http_status);
            serial_text(" bytes=");
            serial_hex32((u32)hn2);
            serial_text("\r\n");
            return hn2;
        }
        if (herr && ck_streq(herr, "goaway")) {
            https_err_label = "goaway";
            return -2;
        }
        if (!herr || !ck_streq(herr, "tcp")) {
            https_err_label = herr ? herr : "protocol";
            serial_text("[NET] h2c h2m fail ");
            serial_text(https_err_label);
            serial_text("\r\n");
            return -1;
        }
    }
    if (!net_tcp_connect(ip, (u16)port)) { https_err_label = "tcp"; return -1; }
    {
        static u8 h2cbuf[524288];
        h2_io_t io;
        u32 outlen = 0;
        int status = 0, rc;
        io.send = h2_tcp_send; io.recv_some = h2_tcp_recv; io.ctx = 0;
        rc = h2_get(&io, "GET", "http", path, auth, h2cbuf,
                    sizeof(h2cbuf), &outlen, &status);
        net_tcp_close();
        if (rc == H2_GOAWAY) { https_err_label = "goaway"; return -2; }
        if (rc != H2_OK) {
            https_err_label = "protocol";
            serial_text("[NET] h2c fail\r\n");
            return -1;
        }
        g_http_status = status;
        {
            u32 ncopy = outlen > cap ? (u32)cap : outlen;
            kmemcpy(out, h2cbuf, ncopy);
            serial_text("[NET] h2c ok status=");
            serial_hex32((u32)status);
            serial_text(" bytes=");
            serial_hex32(ncopy);
            serial_text("\r\n");
            return (long)ncopy;
        }
    }
}

/* ---------------- HTTP streaming (O14) ----------------
   A second, streaming GET: the body is delivered to a sink callback
   as it arrives and tcp_rxbuf is drained continuously, so bodies are
   not bounded by the 16 KB receive buffer. Chunked responses are
   decoded incrementally. The legacy net_http_get above is unchanged
   for its buffered callers (browser, catalog, ush fetch). */
typedef bool (*http_sink_fn)(void *ctx, const u8 *data, u32 n);

typedef struct { int state; u32 remain; char line[24]; u32 llen; } chunkdec_t;

static u32 chunk_feed(chunkdec_t *d, const u8 *p, u32 n, http_sink_fn sink, void *ctx, u64 *delivered, bool *ok) {
    u32 i = 0;
    while (i < n && d->state != 3) {
        if (d->state == 0) {                       /* chunk-size line */
            char c = (char)p[i++];
            if (c == '\n') {
                u32 sz = 0; bool any = false;
                for (u32 k = 0; k < d->llen; k++) {
                    char ch = d->line[k]; u32 v;
                    if (ch >= '0' && ch <= '9') v = (u32)(ch - '0');
                    else if (ch >= 'a' && ch <= 'f') v = (u32)(ch - 'a' + 10);
                    else if (ch >= 'A' && ch <= 'F') v = (u32)(ch - 'A' + 10);
                    else break;                    /* '\r' or ';' ends the number */
                    sz = sz * 16 + v; any = true;
                }
                d->llen = 0;
                if (!any) { d->state = 99; *ok = false; return i; }
                if (!sz) { d->state = 3; break; }  /* terminal chunk */
                d->remain = sz; d->state = 1;
            } else {
                if (d->llen >= sizeof(d->line)) { d->state = 99; *ok = false; return i; }
                d->line[d->llen++] = c;
            }
        } else if (d->state == 1) {                /* chunk data */
            u32 take = d->remain < (n - i) ? d->remain : (n - i);
            if (take && !sink(ctx, p + i, take)) { *ok = false; return i; }
            if (take) *delivered += take;
            i += take; d->remain -= take;
            if (!d->remain) { d->state = 2; d->remain = 2; }
        } else if (d->state == 2) {                /* trailing CRLF */
            while (i < n && d->remain) {
                if (p[i] == '\r' || p[i] == '\n') { i++; d->remain--; }
                else break;
            }
            if (!d->remain) d->state = 0;
        } else break;
    }
    return i;
}

static u64 http_consumed;   /* bytes drained from tcp_rxbuf by the streaming GET */
static void rx_consume(u32 n) {
    for (u32 i = n; i < tcp_rxlen; i++) tcp_rxbuf[i - n] = tcp_rxbuf[i];
    tcp_rxlen -= n;
    http_consumed += n;
}

typedef struct {
    bool headers_done, chunked, bad;
    chunkdec_t dec;
    u64 delivered;
    u64 content_len; bool has_content_len;   /* o179: Content-Length check */
    char code[4];
    http_sink_fn sink; void *ctx;
    const char *req_host; const char *req_path;
    /* o182: record mode — the async engine drains into a per-transfer
       record instead of the g_http_* globals, so a JS fetch in flight
       cannot corrupt a concurrent synchronous page load's status. */
    bool rec_mode;
    int rec_status;
    char rec_location[256];
    char rec_charset[24];
    /* o183: cache validators + body capture (non-chunked only) */
    char rec_etag[64];
    char rec_lastmod[48];
    char rec_vary[128];   /* o216: response Vary names, raw */
    u32 rec_maxage; bool rec_has_maxage;
    bool rec_no_store; bool rec_no_cache; bool rec_set_cookie;
    bool rec_conn_close;   /* o207: response said "Connection: close" */
    char hdr_out[1024];  /* o189: raw response header block for getResponseHeader */
    u8 *cap_buf; u32 cap_len; u32 cap_cap; bool cap_over;
    /* o187: download mode (sync path only; async drains memset this
       whole struct, so these start zeroed there). */
    dl_result_t *dl_out; const char *dl_force_name;
    bool dl_active; bool dl_forced;
    char dl_fname[128]; char dl_path[176];
    u64 dl_off; sha256_ctx dl_hash;
    bool dl_open; bool dl_failed;
    /* o200 B11: bounce buffer (pump downloads only). While the pump
       holds net_rx_lock, dl_sink_cb appends here instead of writing
       to disk; Part C flushes it outside both locks. dl_boff =
       bytes already flushed; dl_blen = bytes pending in the buffer.
       dl_btag = the pump slot that owns the heap buffer (its
       pointer/cap live in the static dlp_bb arrays, NOT in this
       struct -- dlp_rec_t is kmemset on submit and on take_done). */
    u8 *dl_bbuf; u32 dl_blen; u32 dl_bcap; u64 dl_boff;
    bool dl_bounce; int dl_btag;
    /* o200 pump-race: dl_seq = the download identity printed as
       [DOWNLOAD] started tag=. dl_btag stays the pump slot index
       (bounce-array addressing); dl_seq is the per-boot sequence. */
    int dl_seq;
    /* o209: HTTP compression. gz_enc: 0 identity, 1 gzip, 2 deflate.
       Compressed bytes are staged in gz_buf (geometric growth,
       cap GZ_MAX_COMPRESSED); on completion gz_finish inflates
       into the sink (cap GZ_MAX_DECODED).
       gz_decoded = decoded bytes delivered to the sink. o215:
       downloads decode too (dl_active may set gz_enc); a download
       whose compressed body exceeds the staging cap, or whose
       decoded body exceeds the bounce cap, falls back to storing
       the raw wire bytes (see gz_stage_sink / gz_finish). */
    int gz_enc; bool gz_bad; bool gz_done;
    u8 *gz_buf; u32 gz_len; u32 gz_cap;
    u32 gz_decoded;
    /* o215: Content-Range parse (206 responses). cr_valid set when a
       well-formed "bytes S-E/T" header was seen; cr_total is the full
       resource length ("*" leaves it at ~(u64)0). */
    bool cr_valid; u64 cr_start, cr_end, cr_total;
    char rec_content_range[128];
    /* o215: download resume. dl_resumed set when this transfer
       continues a kept partial file; dl_resume_from is the byte
       offset the Range request started at (0 = fresh download).
       dl_resume_abandoned is set by dl_activate when the server
       answered 200 to a Range request (or a 206 whose total is not
       past the resume offset): Part C unlinks the stale partial and
       restarts from 0 (fs ops cannot run under net_rx_lock). */
    bool dl_resumed; u64 dl_resume_from; bool dl_resume_abandoned; bool dl_range_bad;
} http_drain_t;

/* o207: is this response fully received (so the drain loop may stop
 * without waiting for the peer to close)? Content-Length reached,
 * chunked terminator seen, or a status that by definition carries no
 * body (204/304). Anything else (no length, not chunked) is
 * close-delimited and must NOT return to the pool. */
static bool http_drain_complete(http_drain_t *d){
    if(!d->headers_done || d->bad) return false;
    if(d->rec_status == 204 || d->rec_status == 304) return true;
    if(d->has_content_len && d->delivered >= d->content_len) return true;
    if(d->chunked && d->dec.state == 3) return true;
    return false;
}

/* o187: download drain-state helpers. The SYNC sink writes
 * straight to disk (fs_write_range + incremental SHA-256), the same
 * shape as store.c inst_sink (O14/O15 streaming install).
 * o200 B11 CORRECTION to the old claim below ("no new lock order"):
 * the claim was wrong -- it only considered lock ORDER, not the
 * tick. The pump holds net_rx_lock (spinlock) while the sink takes
 * fs_lock, whose wait is thread_sleep_ticks(1); a shell thread
 * spinning on net_rx_lock with IF=0 starves the BSP-only HPET, the
 * tick freezes, and the beat's fs_lock sleep never expires
 * (run4/run5/run7 wedge, B9 where=0xD2). Pump downloads therefore
 * drain into a bounce buffer (dl_sink_cb, dl_bounce) and Part C
 * flushes it to disk outside both locks; the sync path keeps the
 * direct write (single-stream, shell context). */
static bool dl_pick_path(const char *name, char *out, u32 cap) {
    char base[128];
    dl_sanitize(name, base, sizeof(base));
    if (!base[0]) return false;
    u32 n = 0;
    while (n < 200) {   /* cap the literal: 96-char names + suffix */
        if (n > 99) return false;
        char cand[176]; u32 o = 0;
        const char *pre = "/DOWNLOADS/";
        while (*pre && o + 1 < sizeof(cand)) cand[o++] = *pre++;
        if (n == 0) {
            for (u32 i = 0; base[i] && o + 1 < sizeof(cand); i++) cand[o++] = base[i];
        } else {
            /* insert -N before the last '.' (or append when dotless) */
            int dot = -1;
            for (u32 i = 0; base[i]; i++) if (base[i] == '.') dot = (int)i;
            char num[8]; int nn = 0;
            num[nn++] = '-'; u32 v = n; char rb[8]; int ri = 0;
            if (!v) rb[ri++] = '0';
            while (v) { rb[ri++] = (char)('0' + v % 10); v /= 10; }
            while (ri) num[nn++] = rb[--ri];
            num[nn] = 0;
            u32 stem = (dot >= 0) ? (u32)dot : dl_slen(base);
            for (u32 i = 0; i < stem && o + 1 < sizeof(cand); i++) cand[o++] = base[i];
            for (int i = 0; num[i] && o + 1 < sizeof(cand); i++) cand[o++] = num[i];
            if (dot >= 0) for (u32 i = (u32)dot; base[i] && o + 1 < sizeof(cand); i++) cand[o++] = base[i];
        }
        cand[o] = 0;
        bool isdir = false; u32 sz = 0;
        if (!fs_path_info(cand, &isdir, &sz)) {
            u32 k = 0; while (cand[k] && k + 1 < cap) { out[k] = cand[k]; k++; }
            out[k] = 0;
            return true;
        }
        n++;
    }
    return false;
}
/* o200 B11: bounce-buffer owner arrays (per pump tag). The heap
   buffers live here, not in dlp_rec_t (kmemset on submit/take). */
#define DL_BBUF_INIT (64u * 1024u)
#define DL_BBUF_CAP (256u * 1024u)
/* o200 B11: DLP_MAX moved up from the pump section (it was defined
   at ~5197, after dl_sink_cb) so the bounce owner arrays can use it. */
#define DLP_MAX 4
static u8 *dlp_bb[DLP_MAX];
static u32 dlp_bb_cap[DLP_MAX];
static bool dlp_bb_ensure(http_drain_t *d, u32 need) {
    if (need <= d->dl_bcap) return true;
    u32 nc = d->dl_bcap ? d->dl_bcap : DL_BBUF_INIT;
    while (nc < need) nc *= 2;
    if (nc > DL_BBUF_CAP) nc = DL_BBUF_CAP;
    if (nc < need) return false;
    u8 *nb = (u8 *)kmalloc(nc);
    if (!nb) return false;
    if (d->dl_bbuf && d->dl_blen) kmemcpy(nb, d->dl_bbuf, d->dl_blen);
    if (d->dl_bbuf) kfree(d->dl_bbuf);
    d->dl_bbuf = nb; d->dl_bcap = nc;
    if (d->dl_btag >= 0 && d->dl_btag < DLP_MAX) {
        dlp_bb[d->dl_btag] = nb; dlp_bb_cap[d->dl_btag] = nc;
    }
    return true;
}
static bool dl_sink_cb(void *v, const u8 *data, u32 n) {
    http_drain_t *d = (http_drain_t *)v;
    if (d->dl_failed) return false;
    if (d->dl_off + n > DL_MAX) { d->dl_failed = true; return false; }
    if (d->dl_bounce) {
        /* o200 B11: buffer only -- no fs calls under net_rx_lock. */
        if (!dlp_bb_ensure(d, d->dl_blen + n)) { d->dl_failed = true; return false; }
        if (n) kmemcpy(d->dl_bbuf + d->dl_blen, data, n);
        sha256_update(&d->dl_hash, data, n);
        d->dl_blen += n;
        d->dl_off += n;
        return true;
    }
    if (!d->dl_open) {
        (void)fs_mkdir("/DOWNLOADS");
        if (!fs_create_file(d->dl_path, "", 0)) { d->dl_failed = true; return false; }
        d->dl_open = true;
    }
    sha256_update(&d->dl_hash, data, n);
    if (!fs_write_range(d->dl_path, d->dl_off, data, n)) { d->dl_failed = true; return false; }
    d->dl_off += n;
    return true;
}
static const char *dl_basename(const char *p) {
    const char *b = p;
    while (*p) { if (*p == '/') b = p + 1; p++; }
    return b;
}
static void dlp_hex32(u32 v);  /* o200 B14: defined with the pump */
/* o215: kept partials (download resume). When a pump download is
   cancelled, dl_cancel_finish keeps the partial file on disk and
   records it here: path + whether the bytes on disk are the raw file
   bytes (resumable) or decoded gzip bytes (not resumable -- a Range
   request addresses wire bytes, so a decoded prefix cannot be
   spliced). net_dl_submit consults this table plus an fs stat; the
   fs is the source of truth for the size, the table only gates
   resumability. Entries are dropped when the file is resumed past
   (dl_range_bad) or unlinked. Bounded: 8 slots, oldest evicted. */
#define DLP_KEPT_MAX 8
typedef struct { bool used; char path[176]; bool resumable; } dlp_kept_t;
static dlp_kept_t dlp_kept[DLP_KEPT_MAX];
static bool dlp_path_eq(const char *a, const char *b) {
    u32 i = 0; while (a[i] && b[i]) { if (a[i] != b[i]) return false; i++; }
    return a[i] == 0 && b[i] == 0;
}
static void dlp_kept_set(const char *path, bool resumable) {
    if (!path || !path[0]) return;
    int freei = -1;
    for (int i = 0; i < DLP_KEPT_MAX; i++) {
        if (dlp_kept[i].used && dlp_path_eq(dlp_kept[i].path, path)) {
            dlp_kept[i].resumable = resumable; return;
        }
        if (!dlp_kept[i].used && freei < 0) freei = i;
    }
    if (freei < 0) { freei = 0; }   /* oldest slot (index 0) evicted */
    dlp_kept[freei].used = true; dlp_kept[freei].resumable = resumable;
    u32 k = 0; while (path[k] && k + 1 < sizeof(dlp_kept[freei].path)) { dlp_kept[freei].path[k] = path[k]; k++; }
    dlp_kept[freei].path[k] = 0;
}
static bool dlp_kept_get(const char *path, bool *resumable_out) {
    for (int i = 0; i < DLP_KEPT_MAX; i++) {
        if (dlp_kept[i].used && dlp_path_eq(dlp_kept[i].path, path)) {
            if (resumable_out) *resumable_out = dlp_kept[i].resumable;
            return true;
        }
    }
    return false;
}
static void dlp_kept_drop(const char *path) {
    if (!path) return;
    for (int i = 0; i < DLP_KEPT_MAX; i++)
        if (dlp_kept[i].used && dlp_path_eq(dlp_kept[i].path, path)) dlp_kept[i].used = false;
}
/* o215: sha256 of a whole file on disk (resume: the incremental hash
   only covered the resumed segment). Reads in 64 KiB chunks; any
   read failure fails the download honestly. Lock-free context only. */
static bool dl_sha_file(const char *path, u8 *dig) {
    u8 *buf = (u8 *)kmalloc(65536);
    if (!buf) return false;
    sha256_ctx h; sha256_init(&h);
    u64 off = 0;
    for (;;) {
        u64 got = 0;
        if (!fs_read_range(path, off, buf, 65536, &got)) { kfree(buf); return false; }
        if (!got) break;
        sha256_update(&h, buf, (u32)got);
        off += got;
    }
    kfree(buf);
    sha256_final(&h, dig);
    return true;
}
static void dl_activate(http_drain_t *d, const char *hdrs, u32 hlen) {
    char raw[128]; bool attach = false;
    http_scan_cd_to(hdrs, hlen, raw, sizeof(raw), &attach);
    bool force = d->dl_force_name != 0;
    if (!force && !attach) return;
    char name[128];
    name[0] = 0;
    if (force && d->dl_force_name[0]) dl_sanitize(d->dl_force_name, name, sizeof(name));
    else if (attach && raw[0]) dl_sanitize(raw, name, sizeof(name));
    if (!name[0]) dl_url_name(d->req_path, name, sizeof(name));
    if (!name[0]) { name[0] = 'd'; name[1] = 'o'; name[2] = 'w'; name[3] = 'n'; name[4] = 'l'; name[5] = 'o'; name[6] = 'a'; name[7] = 'd'; name[8] = 0; }
    d->dl_active = true; d->dl_forced = force;
    /* o215: resume decision (pump path only; dl_resumed is set at
       submit time from the kept-partial table + fs stat). The header
       block already parsed Content-Range into cr_* above. */
    if (d->dl_resumed) {
        if (d->rec_status == 200) {
            /* Server ignored the Range request: restart from 0. The
               stale partial is unlinked in Part C (fs ops cannot run
               under net_rx_lock); offsets reset here (pure memory). */
            d->dl_resumed = false; d->dl_resume_from = 0;
            d->dl_resume_abandoned = true;
            serial_text("[RANGE] server ignored range, restarting\r\n");
        } else if (d->cr_valid && d->cr_total != ~(u64)0 && d->dl_resume_from >= d->cr_total) {
            d->dl_range_bad = true; d->bad = true;
            serial_text("[RANGE] resume offset past total, failing\r\n");
        } else if (d->cr_valid && d->cr_start != d->dl_resume_from) {
            d->dl_range_bad = true; d->bad = true;
            serial_text("[RANGE] server started at wrong offset, failing\r\n");
        } else if (!d->cr_valid) {
            /* 206 without Content-Range: non-compliant, but the Range
               we asked for is the only sane reading; proceed and let
               the final from-disk sha catch a wrong range. */
            serial_text("[RANGE] 206 without content-range, trusting\r\n");
        }
    }
    u32 i = 0; while (name[i] && i + 1 < sizeof(d->dl_fname)) { d->dl_fname[i] = name[i]; i++; } d->dl_fname[i] = 0;
    if (d->dl_bounce) {
        /* o200 B13: do NOT stat the disk here -- dl_pick_path takes
           fs_lock (sleeping) while http_drain runs under net_rx_lock
           (spinlock). The path is resolved in Part C (flush / finish),
           where neither lock is held. o215: resumed/abandoned
           transfers keep the submit-time path (the kept partial, or
           the same name for a fresh restart after a 200 fallback). */
        if (!d->dl_resumed && !d->dl_resume_abandoned) d->dl_path[0] = 0;
    } else {
        char path[176];
        if (!dl_pick_path(name, path, sizeof(path))) { d->dl_active = false; return; }   /* no free name: stay a page load */
        i = 0; while (path[i] && i + 1 < sizeof(d->dl_path)) { d->dl_path[i] = path[i]; i++; } d->dl_path[i] = 0;
    }
    if (d->dl_resumed) {
        /* o215: continue appending at the kept offset. dl_open=true so
           Part C never recreates (or truncates) the partial file. */
        d->dl_off = d->dl_resume_from; d->dl_boff = d->dl_resume_from;
        d->dl_open = true;
    } else {
        d->dl_off = 0; d->dl_boff = 0; d->dl_open = false;
    }
    d->dl_failed = false;
    sha256_init(&d->dl_hash);
    if (d->dl_out) {
        d->dl_out->active = true; d->dl_out->forced = force;
        { const char *bn = dl_basename(d->dl_path[0] ? d->dl_path : d->dl_fname);
          i = 0; while (bn[i] && i + 1 < sizeof(d->dl_out->filename)) { d->dl_out->filename[i] = bn[i]; i++; } d->dl_out->filename[i] = 0; }
        if (d->dl_path[0]) {
            i = 0; while (d->dl_path[i] && i + 1 < sizeof(d->dl_out->path)) { d->dl_out->path[i] = d->dl_path[i]; i++; } d->dl_out->path[i] = 0;
        } else d->dl_out->path[0] = 0;
        d->dl_out->bytes = 0;
        /* o215: a 206 range length is only the remainder; the full
           total is resume_from + range length. */
        d->dl_out->total = d->has_content_len ? d->content_len + (d->dl_resumed ? d->dl_resume_from : 0) : 0;
        d->dl_out->has_total = d->has_content_len;
        d->dl_out->status = d->rec_status;
    }
    serial_text("[DOWNLOAD] started tag="); dlp_hex32((u32)d->dl_seq);
    serial_text(" name="); serial_text(d->dl_fname);
    serial_text(" total=");
    if (d->has_content_len) dl_put_u64(d->content_len); else serial_text("?");
    if (d->dl_resumed) { serial_text(" resumed="); dl_put_u64(d->dl_resume_from); }
    serial_text("\r\n");
}
static void dl_finish(http_drain_t *d, long result) {
    if (!d->dl_out) return;
    if (!d->dl_path[0]) {
        /* o200 B13: pump path deferred resolution; resolve now (this
           runs lock-free: Part C or the sync path). */
        if (!dl_pick_path(d->dl_fname, d->dl_path, sizeof(d->dl_path))) { d->dl_failed = true; }
        else {
            u32 i = 0; while (d->dl_path[i] && i + 1 < sizeof(d->dl_out->path)) { d->dl_out->path[i] = d->dl_path[i]; i++; } d->dl_out->path[i] = 0;
        }
    }
    if (!d->dl_open && !d->dl_failed && result >= 0) {
        (void)fs_mkdir("/DOWNLOADS");
        if (!fs_create_file(d->dl_path, "", 0)) d->dl_failed = true;
        else d->dl_open = true;
    }
    d->dl_out->bytes = d->dl_off;
    d->dl_out->status = d->rec_status;
    /* o215: decoded downloads report the decoded length; resumed ones
       the full file length (range length + resume offset). */
    d->dl_out->total = d->gz_decoded ? d->gz_decoded
        : (d->has_content_len ? d->content_len + (d->dl_resumed ? d->dl_resume_from : 0) : 0);
    d->dl_out->has_total = d->has_content_len || d->gz_decoded != 0;
    if (result < 0 || d->dl_failed || d->bad || d->dl_range_bad) {
        /* o215: a resumed/abandoned transfer keeps its partial on
           failure (it is still a valid prefix for the next retry);
           a range mismatch drops the kept entry and unlinks (this
           server cannot be resumed against). Fresh downloads keep
           the o187 behavior (unlink). */
        bool keep = (d->dl_resumed || d->dl_resume_abandoned) && !d->dl_range_bad;
        if (d->dl_open && !keep) fs_unlink(d->dl_path);
        if (d->dl_range_bad) dlp_kept_drop(d->dl_path);
        d->dl_out->failed = true;
        serial_text("[DOWNLOAD] failed name="); serial_text(dl_basename(d->dl_path));
        serial_text(" bytes="); dl_put_u64(d->dl_off); serial_text("\r\n");
        return;
    }
    /* o215: a completed download (fresh or resumed) leaves no kept
       partial behind: drop the entry so a later re-download of the
       same name starts fresh instead of ranging at the full size. */
    dlp_kept_drop(d->dl_path);
    u8 dig[32]; char hex[65];
    if (d->dl_resumed) {
        /* o215: the incremental hash only covered the resumed segment;
           recompute over the whole assembled file on disk. */
        if (!dl_sha_file(d->dl_path, dig)) {
            d->dl_out->failed = true;
            serial_text("[DOWNLOAD] failed name="); serial_text(dl_basename(d->dl_path));
            serial_text(" sha-readback\r\n");
            return;
        }
    } else {
        sha256_final(&d->dl_hash, dig);
    }
    sha256_hex(dig, hex);
    u32 i = 0; while (hex[i] && i + 1 < sizeof(d->dl_out->sha)) { d->dl_out->sha[i] = hex[i]; i++; } d->dl_out->sha[i] = 0;
    serial_text("[DOWNLOAD] finished name="); serial_text(dl_basename(d->dl_path));
    serial_text(" bytes="); dl_put_u64(d->dl_off);
    serial_text(" sha256="); serial_text(hex); serial_text("\r\n");
}


/* o189: Expires support. The guest has no wall clock, but the Date
   header gives a baseline: Expires - Date is an equivalent max-age.
   Only RFC 1123 dates are parsed ("Wdy, DD Mon YYYY HH:MM:SS GMT");
   a missing or unparsable Date means Expires is ignored. */
static u64 http_date_epoch(u32 y, u32 m, u32 d, u32 hh, u32 mm, u32 ss) {
    /* days_from_civil (Howard Hinnant) */
    u32 yy = (m <= 2) ? y - 1 : y;
    u32 era = yy / 400;
    u32 yoe = yy - era * 400;
    u32 mp = (m > 2) ? m - 3 : m + 9;
    u32 doy = (153 * mp + 2) / 5 + d - 1;
    u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    u64 days = (u64)era * 146097 + doe - 719468;
    return days * 86400ull + (u64)hh * 3600 + (u64)mm * 60 + ss;
}
static bool http_parse_date(const char *s, u32 n, u64 *out) {
    u32 i = 0;
    while (i < n && s[i] != ',') i++;
    if (i >= n) return false;
    i++;
    while (i < n && s[i] == ' ') i++;
    u32 dd = 0; bool any = false;
    while (i < n && s[i] >= '0' && s[i] <= '9') { dd = dd * 10 + (u32)(s[i] - '0'); i++; any = true; }
    if (!any || dd < 1 || dd > 31) return false;
    while (i < n && s[i] == ' ') i++;
    static const char *mons = "JanFebMarAprMayJunJulAugSepOctNovDec";
    u32 mo = 0;
    for (u32 m = 0; m < 12; m++) {
        if (i + 2 < n && s[i] == mons[m * 3] && s[i + 1] == mons[m * 3 + 1] && s[i + 2] == mons[m * 3 + 2]) { mo = m + 1; break; }
    }
    if (!mo) return false;
    i += 3;
    while (i < n && s[i] == ' ') i++;
    u32 yy = 0; any = false;
    while (i < n && s[i] >= '0' && s[i] <= '9') { yy = yy * 10 + (u32)(s[i] - '0'); i++; any = true; }
    if (!any || yy < 1970 || yy > 2100) return false;
    while (i < n && s[i] == ' ') i++;
    u32 hh = 0, mm = 0, ss = 0;
    u32 v = 0; any = false;
    while (i < n && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (u32)(s[i] - '0'); i++; any = true; }
    if (!any || v > 23) return false;
    hh = v;
    if (i >= n || s[i] != ':') return false; i++;
    v = 0; any = false;
    while (i < n && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (u32)(s[i] - '0'); i++; any = true; }
    if (!any || v > 59) return false;
    mm = v;
    if (i >= n || s[i] != ':') return false; i++;
    v = 0; any = false;
    while (i < n && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (u32)(s[i] - '0'); i++; any = true; }
    if (!any || v > 59) return false;
    ss = v;
    *out = http_date_epoch(yy, mo, dd, hh, mm, ss);
    return true;
}
static bool http_line_is(const char *h, u32 i, const char *name, u32 nlen) {
    for (u32 k = 0; k < nlen; k++) {
        char a = h[i + k]; if (a >= 'A' && a <= 'Z') a += 32;
        if (a != name[k]) return false;
    }
    return true;
}
static void http_scan_dates_to(const char *h, u32 hlen, u64 *date_out, bool *has_date, u64 *exp_out, bool *has_exp) {
    *has_date = false; *has_exp = false; *date_out = 0; *exp_out = 0;
    for (u32 i = 0; i + 5 < hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        bool is_date = http_line_is(h, i, "date:", 5);
        bool is_exp = !is_date && i + 8 < hlen && http_line_is(h, i, "expires:", 8);
        if (!is_date && !is_exp) continue;
        u32 j = i + (is_date ? 5 : 8);
        while (j < hlen && (h[j] == ' ' || h[j] == '\t')) j++;
        u32 eol = j;
        while (eol < hlen && h[eol] != '\r' && h[eol] != '\n') eol++;
        u64 v = 0;
        if (http_parse_date(h + j, eol - j, &v)) {
            if (is_date && !*has_date) { *date_out = v; *has_date = true; }
            if (is_exp && !*has_exp) { *exp_out = v; *has_exp = true; }
        }
    }
}

/* o189: chunked capture wrapper. chunk_feed hands decoded bytes to
   this sink; it appends them to cap_buf (same cap/overflow rules as
   the non-chunked path) and forwards to the real sink (download or
   page/XHR). Without it chunked bodies bypassed the cache. */
static bool cap_sink_cb(void *v, const u8 *data, u32 n) {
    http_drain_t *d = (http_drain_t *)v;
    if (d->cap_buf) {
        if (d->cap_over || d->cap_len + n > d->cap_cap) d->cap_over = true;
        else { kmemcpy(d->cap_buf + d->cap_len, data, n); d->cap_len += n; }
    }
    if (d->dl_active) return dl_sink_cb(d, data, n);
    return d->sink(d->ctx, data, n);
}

/* ================= o209: HTTP compression =================
   Compressed bodies are staged in gz_buf (geometric growth, cap
   512 KiB) and inflated once, at completion, into the sink via
   cap_sink_cb in 8 KiB chunks (same granularity the chunked path
   delivers, so no sink ever sees one oversized call). d.delivered
   stays wire bytes; gz_decoded counts the decoded bytes. */
#define GZ_CHUNK          8192u
static int gz_scan_encoding(const char *h, u32 hlen) {
    /* 0 identity, 1 gzip, 2 deflate, -1 unsupported. First
       Content-Encoding header wins; a multi-token value is
       unsupported (we never send a multi-token Accept-Encoding). */
    for (u32 i = 0; i + 17 <= hlen; i++) {
        if (i && h[i - 1] != '\n') continue;
        if (!http_line_is(h, i, "content-encoding:", 17)) continue;
        u32 j = i + 17;
        while (j < hlen && (h[j] == ' ' || h[j] == '\t')) j++;
        char tok[16]; u32 tn = 0;
        while (j < hlen && tn + 1 < sizeof(tok)) {
            char c = h[j];
            if (c == '\r' || c == '\n' || c == ',' || c == ';' || c == ' ' || c == '\t') break;
            if (c >= 'A' && c <= 'Z') c += 32;
            tok[tn++] = c; j++;
        }
        tok[tn] = 0;
        if (!tn) return 0;
        if (tn == 4 && tok[0] == 'g' && tok[1] == 'z' && tok[2] == 'i' && tok[3] == 'p') return 1;
        if (tn == 7 && tok[0] == 'd' && tok[1] == 'e' && tok[2] == 'f' && tok[3] == 'l' && tok[4] == 'a' && tok[5] == 't' && tok[6] == 'e') return 2;
        if (tn == 8 && tok[0] == 'i' && tok[1] == 'd' && tok[2] == 'e' && tok[3] == 'n' && tok[4] == 't' && tok[5] == 'i' && tok[6] == 't' && tok[7] == 'y') return 0;
        return -1;
    }
    return 0;
}
static bool gz_stage_sink(void *v, const u8 *data, u32 n) {
    http_drain_t *d = (http_drain_t *)v;
    if (d->gz_bad) return false;
    if (d->gz_len + n > GZ_MAX_COMPRESSED) {
        if (d->dl_active) {
            /* o215: download fallback to raw storage (o209 behavior):
               flush the staged compressed bytes to the sink as-is,
               then run raw for the rest of this response. Pages keep
               the honest failure below (their cap is a product limit). */
            u32 off = 0;
            while (off < d->gz_len) {
                u32 take = d->gz_len - off > GZ_CHUNK ? GZ_CHUNK : d->gz_len - off;
                if (!cap_sink_cb(d, d->gz_buf + off, take)) { d->gz_bad = true; d->bad = true; return false; }
                off += take;
            }
            d->gz_len = 0;
            d->gz_enc = 0;   /* raw from here on; gz_finish is a no-op */
            serial_text("[GZ] raw-fallback compressed-cap\r\n");
            if (!cap_sink_cb(d, data, n)) { d->gz_bad = true; d->bad = true; return false; }
            return true;
        }
        d->gz_bad = true; d->bad = true; return false;
    }
    if (!d->gz_buf) {
        d->gz_cap = 8192;
        d->gz_buf = (u8 *)kmalloc(d->gz_cap);
        if (!d->gz_buf) { d->gz_bad = true; d->bad = true; return false; }
    }
    while (d->gz_len + n > d->gz_cap) {
        u32 nc = d->gz_cap * 2;
        if (nc > GZ_MAX_COMPRESSED) nc = GZ_MAX_COMPRESSED;
        u8 *nb = (u8 *)kmalloc(nc);
        if (!nb) { d->gz_bad = true; d->bad = true; return false; }
        kmemcpy(nb, d->gz_buf, d->gz_len);
        kfree(d->gz_buf); d->gz_buf = nb; d->gz_cap = nc;
    }
    if (n) kmemcpy(d->gz_buf + d->gz_len, data, n);
    d->gz_len += n;
    return true;
}
static void gz_finish(http_drain_t *d) {
    /* Inflate the staged body into the sink. Called once, at
       completion (or at FIN/close-delimited end). Sets d->bad on
       any failure so the transfer fails honestly instead of
       serving truncated bytes. */
    if (!d->gz_enc || d->gz_bad || d->gz_done) return;
    d->gz_done = true;
    u8 *out = (u8 *)kmalloc(GZ_MAX_DECODED);
    if (!out) { d->gz_bad = true; d->bad = true; return; }
    u32 outn = 0;
    bool ok = (d->gz_enc == 1)
        ? img_gzip_inflate(d->gz_buf, d->gz_len, out, GZ_MAX_DECODED, &outn)
        : img_deflate_inflate(d->gz_buf, d->gz_len, out, GZ_MAX_DECODED, &outn);
    if (!ok) {
        serial_text("[GZ] inflate fail enc="); serial_hex32((u32)d->gz_enc);
        serial_text(" wire="); { char nb[12]; int nn = 0; u32 v = d->gz_len; if (!v) nb[nn++] = '0'; char t[12]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
        serial_text("\r\n");
        kfree(out); d->gz_bad = true; d->bad = true; return;
    }
    if (d->dl_active && d->dl_bounce && outn > (u64)DL_BBUF_CAP - d->dl_blen) {
        /* o215: decoded body exceeds the bounce cap: fall back to raw
           storage (the staged compressed bytes), o209 behavior. The
           sync path (dl_bounce=false, direct fs writes) has no such
           cap and decodes up to GZ_MAX_DECODED. */
        u32 off2 = 0;
        while (off2 < d->gz_len) {
            u32 take = d->gz_len - off2 > GZ_CHUNK ? GZ_CHUNK : d->gz_len - off2;
            if (!cap_sink_cb(d, d->gz_buf + off2, take)) { kfree(out); d->gz_bad = true; d->bad = true; return; }
            off2 += take;
        }
        d->gz_decoded = 0;
        d->gz_enc = 0;
        kfree(out);
        serial_text("[GZ] raw-fallback decoded-cap\r\n");
        return;
    }
    u32 off = 0;
    while (off < outn) {
        u32 take = outn - off > GZ_CHUNK ? GZ_CHUNK : outn - off;
        if (!cap_sink_cb(d, out + off, take)) { kfree(out); d->gz_bad = true; d->bad = true; return; }
        off += take;
    }
    d->gz_decoded = outn;
    kfree(out);
    serial_text("[GZ] ok enc="); serial_hex32((u32)d->gz_enc);
    serial_text(" wire="); { char nb[12]; int nn = 0; u32 v = d->gz_len; if (!v) nb[nn++] = '0'; char t[12]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
    serial_text(" decoded="); { char nb[12]; int nn = 0; u32 v = outn; if (!v) nb[nn++] = '0'; char t[12]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
    serial_text("\r\n");
}
static void gz_maybe_finish(http_drain_t *d, bool closed) {
    if (!d->gz_enc || d->gz_bad || d->gz_done) return;
    if (http_drain_complete(d) || closed) gz_finish(d);
}
static void gz_free_buf(http_drain_t *d) {
    /* Lock-free heap release: call only outside net_rx_lock
       (take_done / post-drain paths, like cap_buf). */
    if (d->gz_buf) { kfree(d->gz_buf); d->gz_buf = 0; }
    d->gz_len = 0; d->gz_cap = 0;
}
static void http_drain(http_drain_t *d) {
    /* o179: the whole drain (header scan + sink + delivered +
       rx_consume) is one atomic step vs concurrent appends. */
    net_rx_lock();
    if (!d->headers_done) {
        u32 bl = tcp_rxlen, body_off = 0;
        for (u32 i = 0; i + 3 < bl; i++)
            if (tcp_rxbuf[i]=='\r'&&tcp_rxbuf[i+1]=='\n'&&tcp_rxbuf[i+2]=='\r'&&tcp_rxbuf[i+3]=='\n') { body_off = i + 4; break; }
        if (!body_off)
            for (u32 i = 0; i + 1 < bl; i++)
                if (tcp_rxbuf[i]=='\n'&&tcp_rxbuf[i+1]=='\n') { body_off = i + 2; break; }
        if (!body_off) { net_rx_unlock(); return; }   /* headers incomplete */
        if (bl < 5 || tcp_rxbuf[0] != 'H' || tcp_rxbuf[1] != 'T' || tcp_rxbuf[2] != 'T' || tcp_rxbuf[3] != 'P' || tcp_rxbuf[4] != '/') { d->bad = true; net_rx_unlock(); return; }   /* o179: not an HTTP response line */
        if (bl > 9) { d->code[0] = tcp_rxbuf[9]; d->code[1] = tcp_rxbuf[10]; d->code[2] = tcp_rxbuf[11]; }
        d->rec_status = (bl > 11) ? (tcp_rxbuf[9] - '0') * 100 + (tcp_rxbuf[10] - '0') * 10 + (tcp_rxbuf[11] - '0') : 0;
        http_scan_location_to((const char *)tcp_rxbuf, body_off, d->rec_location, sizeof(d->rec_location));
        http_scan_charset_to((const char *)tcp_rxbuf, body_off, d->rec_charset, sizeof(d->rec_charset));
        if (!d->rec_mode) {
            g_http_status = d->rec_status;
            http_scan_location((const char *)tcp_rxbuf, body_off);
            http_scan_charset((const char *)tcp_rxbuf, body_off);
        }
        /* o183: cache validators (both modes; the record is the source of truth) */
        http_scan_etag_to((const char *)tcp_rxbuf, body_off, d->rec_etag, sizeof(d->rec_etag));
        http_scan_lastmod_to((const char *)tcp_rxbuf, body_off, d->rec_lastmod, sizeof(d->rec_lastmod));
        http_scan_vary_to((const char *)tcp_rxbuf, body_off, d->rec_vary, sizeof(d->rec_vary));
        http_scan_cc_to((const char *)tcp_rxbuf, body_off, &d->rec_maxage, &d->rec_has_maxage, &d->rec_no_store, &d->rec_no_cache);
        /* o189: Expires as max-age relative to Date (no wall clock). */
        if (!d->rec_has_maxage) {
            u64 dv = 0, ev = 0; bool hd = false, he = false;
            http_scan_dates_to((const char *)tcp_rxbuf, body_off, &dv, &hd, &ev, &he);
            if (hd && he && ev > dv) {
                u64 diff = ev - dv;
                d->rec_maxage = diff > 0xFFFFFFFFull ? 0xFFFFFFFFu : (u32)diff;
                d->rec_has_maxage = true;
            }
        }
        d->rec_set_cookie = http_has_set_cookie((const char *)tcp_rxbuf, body_off);
        if (d->req_host && d->req_path) http_scan_set_cookie((const char *)tcp_rxbuf, body_off, d->req_host, d->req_path);
        for (u32 i = 0; i + 18 < body_off && !d->chunked; i++) {
            const char *pat = "transfer-encoding";
            u32 k = 0;
            while (k < 17) {
                char a = tcp_rxbuf[i + k]; if (a >= 'A' && a <= 'Z') a += 32;
                if (a != pat[k]) break;
                k++;
            }
            if (k == 17) {
                for (u32 j = i + 17; j < body_off && tcp_rxbuf[j] != '\n' && !d->chunked; j++) {
                    char a = tcp_rxbuf[j]; if (a >= 'A' && a <= 'Z') a += 32;
                    if (a == 'c' && j + 6 < body_off) {
                        const char *cw = "chunked"; u32 m = 0;
                        while (m < 7) { char b2 = tcp_rxbuf[j + m]; if (b2 >= 'A' && b2 <= 'Z') b2 += 32; if (b2 != cw[m]) break; m++; }
                        if (m == 7) d->chunked = true;
                    }
                }
            }
        }
        /* o207: "Connection: close" means the peer will close after
           this response -- the connection cannot return to the pool.
           Same line-anchored scan shape as transfer-encoding above. */
        for (u32 i = 0; i + 11 < body_off && !d->rec_conn_close; i++) {
            if (i && tcp_rxbuf[i - 1] != '\n') continue;   /* header must start a line */
            const char *pat = "connection:";
            u32 k = 0;
            while (k < 11) {
                char a = tcp_rxbuf[i + k]; if (a >= 'A' && a <= 'Z') a += 32;
                if (a != pat[k]) break;
                k++;
            }
            if (k == 11) {
                for (u32 j = i + 11; j + 4 < body_off && tcp_rxbuf[j] != '\n'; j++) {
                    char a = tcp_rxbuf[j]; if (a >= 'A' && a <= 'Z') a += 32;
                    if (a == 'c' && j + 4 < body_off) {
                        const char *cw = "close"; u32 m = 0;
                        while (m < 5) { char b2 = tcp_rxbuf[j + m]; if (b2 >= 'A' && b2 <= 'Z') b2 += 32; if (b2 != cw[m]) break; m++; }
                        if (m == 5) d->rec_conn_close = true;
                    }
                }
            }
        }
        for (u32 i = 0; i + 15 < body_off && !d->has_content_len; i++) {
            if (i && tcp_rxbuf[i - 1] != '\n') continue;   /* header must start a line */
            const char *pat = "content-length:";
            u32 k = 0;
            while (k < 15) {
                char a = tcp_rxbuf[i + k]; if (a >= 'A' && a <= 'Z') a += 32;
                if (a != pat[k]) break;
                k++;
            }
            if (k == 15) {
                u32 j = i + 15;
                while (j < body_off && (tcp_rxbuf[j] == ' ' || tcp_rxbuf[j] == '\t')) j++;
                u64 v = 0;
                while (j < body_off && tcp_rxbuf[j] >= '0' && tcp_rxbuf[j] <= '9') { v = v * 10 + (u64)(tcp_rxbuf[j] - '0'); j++; }
                d->content_len = v; d->has_content_len = true;
            }
        }
        /* o215: Content-Range parse ("bytes S-E/T"), same line-anchored
           scan shape as Content-Length above. Malformed values are
           ignored (cr_valid stays false); the raw header still reaches
           JS via hdr_out. */
        for (u32 i = 0; i + 14 < body_off && !d->cr_valid; i++) {
            if (i && tcp_rxbuf[i - 1] != '\n') continue;   /* header must start a line */
            const char *pat = "content-range:";
            u32 k = 0;
            while (k < 14) {
                char a = tcp_rxbuf[i + k]; if (a >= 'A' && a <= 'Z') a += 32;
                if (a != pat[k]) break;
                k++;
            }
            if (k == 14) {
                u32 j = i + 14;
                while (j < body_off && (tcp_rxbuf[j] == ' ' || tcp_rxbuf[j] == '\t')) j++;
                /* expect "bytes " */
                const char *bw = "bytes"; u32 m = 0;
                while (m < 5 && j + m < body_off) {
                    char a = tcp_rxbuf[j + m]; if (a >= 'A' && a <= 'Z') a += 32;
                    if (a != bw[m]) break;
                    m++;
                }
                if (m == 5 && j + 5 < body_off && tcp_rxbuf[j + 5] == ' ') {
                    j += 6;
                    u64 sv = 0, ev = 0, tv = ~(u64)0; bool any = false;
                    while (j < body_off && tcp_rxbuf[j] >= '0' && tcp_rxbuf[j] <= '9') { sv = sv * 10 + (u64)(tcp_rxbuf[j] - '0'); j++; any = true; }
                    if (any && j < body_off && tcp_rxbuf[j] == '-') {
                        j++;
                        bool any2 = false;
                        while (j < body_off && tcp_rxbuf[j] >= '0' && tcp_rxbuf[j] <= '9') { ev = ev * 10 + (u64)(tcp_rxbuf[j] - '0'); j++; any2 = true; }
                        if (any2 && j < body_off && tcp_rxbuf[j] == '/') {
                            j++;
                            if (j < body_off && tcp_rxbuf[j] == '*') { tv = ~(u64)0; j++; }
                            else {
                                tv = 0; bool any3 = false;
                                while (j < body_off && tcp_rxbuf[j] >= '0' && tcp_rxbuf[j] <= '9') { tv = tv * 10 + (u64)(tcp_rxbuf[j] - '0'); j++; any3 = true; }
                                if (!any3) tv = ~(u64)0;
                            }
                            d->cr_start = sv; d->cr_end = ev; d->cr_total = tv; d->cr_valid = true;
                            u32 ci = 0; const char *cp = "content-range:";
                            while (cp[ci] && ci + 1 < sizeof(d->rec_content_range)) { d->rec_content_range[ci] = cp[ci]; ci++; }
                            d->rec_content_range[ci] = 0;
                            serial_text("[RANGE] 206 range="); { char nb[24]; int nn = 0; u64 v = sv; if (!v) nb[nn++] = '0'; char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
                            serial_text("-"); { char nb[24]; int nn = 0; u64 v = ev; if (!v) nb[nn++] = '0'; char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
                            serial_text(" total="); if (tv == ~(u64)0) serial_text("*"); else { char nb[24]; int nn = 0; u64 v = tv; if (!v) nb[nn++] = '0'; char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
                            serial_text("\r\n");
                        }
                    }
                }
            }
        }
        if (d->dl_out && (d->rec_status == 200 || d->rec_status == 206)) dl_activate(d, (const char *)tcp_rxbuf, body_off);
        /* o209: Content-Encoding. o215: downloads decode too (see the
           struct comment); an unsupported encoding still fails
           honestly instead of serving compressed bytes as a page. */
        {
            int enc = gz_scan_encoding((const char *)tcp_rxbuf, body_off);
            if (enc < 0) { d->bad = true; serial_text("[GZ] unsupported encoding\r\n"); }
            else d->gz_enc = enc;
        }
        /* o189: keep the raw response headers (capped at 1023 bytes)
           for XHR getResponseHeader. tcp_rxbuf still holds the header
           block here; rx_consume() below shifts it away. */
        { u32 hn = body_off < sizeof(d->hdr_out) - 1 ? body_off : sizeof(d->hdr_out) - 1;
          for (u32 i = 0; i < hn; i++) d->hdr_out[i] = (char)tcp_rxbuf[i];
          d->hdr_out[hn] = 0; }
        d->headers_done = true;
        rx_consume(body_off);
    }
    if (d->headers_done && tcp_rxlen && !d->bad) {
        /* o216 F4: 204/304 never carry a body. Any bytes left in the
           receive buffer are stale (a previous response on this pooled
           connection was not fully consumed); delivering them as this
           response's body corrupts the fetch -- the stale bytes land in
           the ajob buffer ahead of the 304-served cached body, so
           .text() returns the stale page (run6 k3: a 400 error page
           followed by "ETAG:#1"). Discard them so the pooled
           connection stays clean. */
        if (d->rec_status == 204 || d->rec_status == 304) {
            rx_consume(tcp_rxlen);
        } else if (d->chunked) {
            bool ok = true;
            u32 used = chunk_feed(&d->dec, tcp_rxbuf, tcp_rxlen, d->gz_enc ? gz_stage_sink : cap_sink_cb, d, &d->delivered, &ok);
            if (!ok) d->bad = true;
            if (used) rx_consume(used);
        } else if (d->dl_active) {
            /* o215: a gzipped download stages like a page (decoded at
               completion by gz_finish); identity downloads stream
               straight to the bounce as before. */
            /* o218-drain: cap at Content-Length; bytes past the body
               stay buffered, never counted as delivered. */
            u32 take = tcp_rxlen;
            if (d->has_content_len) {
                if (d->delivered >= d->content_len) take = 0;
                else if (take > d->content_len - d->delivered) take = d->content_len - d->delivered;
            }
            if (d->gz_enc) {
                if (take && !gz_stage_sink(d, tcp_rxbuf, take)) { d->bad = true; net_rx_unlock(); return; }
            } else if (take && !dl_sink_cb(d, tcp_rxbuf, take)) { d->bad = true; net_rx_unlock(); return; }
            d->delivered += take;
            rx_consume(take);
        } else if (d->gz_enc) {
            /* o209: stage the compressed bytes; the decoded body is
               fed to the sink once, at completion, by gz_finish. */
            /* o218-drain: cap at Content-Length (compressed length). */
            u32 take = tcp_rxlen;
            if (d->has_content_len) {
                if (d->delivered >= d->content_len) take = 0;
                else if (take > d->content_len - d->delivered) take = d->content_len - d->delivered;
            }
            if (take && !gz_stage_sink(d, tcp_rxbuf, take)) { d->bad = true; net_rx_unlock(); return; }
            d->delivered += take;
            rx_consume(take);
        } else {
            /* o218-drain: cap at Content-Length; bytes past the body
               stay buffered, never counted as delivered. */
            u32 take = tcp_rxlen;
            if (d->has_content_len) {
                if (d->delivered >= d->content_len) take = 0;
                else if (take > d->content_len - d->delivered) take = d->content_len - d->delivered;
            }
            if (take && !d->sink(d->ctx, tcp_rxbuf, take)) { d->bad = true; net_rx_unlock(); return; }
            d->delivered += take;
            /* o183: capture for the cache (o189: chunked bodies are
               captured too, via cap_sink_cb in the chunked branch) */
            if (d->cap_buf) {
                if (d->cap_over || d->cap_len + take > d->cap_cap) d->cap_over = true;
                else { kmemcpy(d->cap_buf + d->cap_len, tcp_rxbuf, take); d->cap_len += take; }
            }
            rx_consume(take);
        }
    }
    /* o209: inflate the staged body now that the response is
       complete (Content-Length reached / chunked terminator seen /
       204/304). Close-delimited bodies finish at FIN, via the
       caller's gz_maybe_finish(d, true). */
    gz_maybe_finish(d, false);
    net_rx_unlock();
}

/* o153: method/body-parameterized HTTP request (GET + POST share the
   connect/drain machinery). net_http_get_cb stays the GET entry. */
/* ---------------- o186: multipart/form-data streaming upload ----
 * A handle owns the part list. Text values and Blob bytes are
 * heap-copied at add time; file parts keep only the path and are
 * read on demand through fs_read_range, so a multi-MiB file never
 * sits whole in memory. The total body length is known up front
 * (Content-Length); mp_fill() emits the body as a virtual byte
 * stream: per part "--boundary\r\n" + headers + content + "\r\n",
 * then the closing "--boundary--\r\n". The fill cursor advances as
 * bytes are produced; the caller keeps the filled chunk in a scratch
 * buffer until it is ACKed, so a retransmit re-sends the scratch
 * without re-filling. mp_fill() may sleep (fs_read_range takes
 * fs_lock): call it ONLY outside net_rx_lock (async pump Part A, or
 * the synchronous send path, which holds no lock). */
#define MP_MAX_PARTS 8
#define MP_MAX_TEXT (4u * 1024u)
#define MP_MAX_TOTAL (64u * 1024u * 1024u)
#define MP_CHUNK 1400
#define MP_SEQ_MAGIC 0x4D505351u   /* "MPSQ" */
typedef struct {
    u8 is_file;
    char hdr[384];
    u32 hdr_len;
    u8 *mem; u32 mem_len;
    char path[256];
    u64 file_len; u64 file_off;
} mp_part_t;
typedef struct {
    char boundary[64];
    mp_part_t parts[MP_MAX_PARTS];
    int nparts;
    u64 total;
    int cur_part;   /* part being emitted; == nparts once at the final line */
    int cur_stage;  /* 0 prefix, 1 headers, 2 content, 3 trailing CRLF */
    u64 cur_off;    /* offset within the current stage */
    bool final_done;
} mp_handle_t;
static u32 mp_seq;
static u32 mp_seq_magic;
static u32 mp_slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void mp_copy(char *d, const char *s, u32 cap) {
    u32 i = 0; while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; } d[i] = 0;
}
static int mp_dec(char *out, u64 v) {
    char rb[24]; int ri = 0, li = 0;
    if (!v) { out[0] = '0'; out[1] = 0; return 1; }
    while (v) { rb[ri++] = (char)('0' + v % 10); v /= 10; }
    while (ri) out[li++] = rb[--ri];
    out[li] = 0; return li;
}
/* Copy with " and CR/LF neutralised (multipart quoted-string safety). */
static u32 mp_sanitize(char *d, const char *s, u32 cap) {
    u32 o = 0;
    for (u32 i = 0; s[i] && o + 1 < cap; i++) {
        char c = s[i];
        if (c == '"' || c == '\r' || c == '\n') c = '_';
        d[o++] = c;
    }
    d[o] = 0; return o;
}
static void mp_guess_type(const char *path, char *out, u32 cap) {
    const char *dot = 0;
    for (u32 i = 0; path[i]; i++) if (path[i] == '.') dot = path + i;
    const char *t = "application/octet-stream";
    if (dot) {
        if (!mp_slen(dot)) t = "application/octet-stream";
        else if (dot[1] == 't' && dot[2] == 'x' && dot[3] == 't' && !dot[4]) t = "text/plain";
        else if (dot[1] == 'h' && dot[2] == 't' && dot[3] == 'm' && dot[4] == 'l' && !dot[5]) t = "text/html";
        else if (dot[1] == 'h' && dot[2] == 't' && dot[3] == 'm' && !dot[4]) t = "text/html";
        else if (dot[1] == 'j' && dot[2] == 's' && dot[3] == 'o' && dot[4] == 'n' && !dot[5]) t = "application/json";
        else if (dot[1] == 'j' && dot[2] == 's' && !dot[3]) t = "text/javascript";
        else if (dot[1] == 'p' && dot[2] == 'n' && dot[3] == 'g' && !dot[4]) t = "image/png";
        else if (dot[1] == 'j' && dot[2] == 'p' && dot[3] == 'g' && !dot[4]) t = "image/jpeg";
        else if (dot[1] == 'g' && dot[2] == 'i' && dot[3] == 'f' && !dot[4]) t = "image/gif";
    }
    mp_copy(out, t, cap);
}
void *net_mp_new(void) {
    mp_handle_t *h = (mp_handle_t *)kmalloc(sizeof(mp_handle_t));
    if (!h) return 0;
    kmemset(h, 0, sizeof(*h));
    if (mp_seq_magic != MP_SEQ_MAGIC) { mp_seq_magic = MP_SEQ_MAGIC; mp_seq = 0; }
    mp_seq++;
    u64 t = sched_ticks_count();
    u32 x = (u32)t ^ (u32)(t >> 32) ^ (mp_seq * 2654435761u);
    char b[64]; mp_copy(b, "----AlexOSFormBoundary", sizeof(b));
    u32 o = mp_slen(b);
    static const char *hx = "0123456789ABCDEF";
    for (int i = 7; i >= 0; i--) { b[o++] = hx[(x >> (i * 4)) & 15]; }
    b[o] = 0;
    mp_copy(h->boundary, b, sizeof(h->boundary));
    /* closing line is always emitted: "--" boundary "--\r\n" */
    h->total = 2 + mp_slen(h->boundary) + 2 + 2;
    return h;
}
void net_mp_free(void *vh) {
    mp_handle_t *h = (mp_handle_t *)vh;
    if (!h) return;
    for (int i = 0; i < h->nparts; i++) if (h->parts[i].mem) kfree(h->parts[i].mem);
    kfree(h);
}
static bool mp_add_part(mp_handle_t *h, const char *name, const char *filename, const char *type, const u8 *mem, u32 mem_len, const char *path, u64 file_len) {
    if (!h || !name || h->nparts >= MP_MAX_PARTS) return false;
    char nm[64]; mp_sanitize(nm, name, sizeof(nm));
    char fn[96]; fn[0] = 0;
    if (filename) mp_sanitize(fn, filename, sizeof(fn));
    char ty[64]; mp_copy(ty, type ? type : "application/octet-stream", sizeof(ty));
    /* header: Content-Disposition (+ filename) + Content-Type (+ blank line) */
    char hb[384]; u32 o = 0;
    const char *p1 = "Content-Disposition: form-data; name=\"";
    while (*p1 && o + 1 < sizeof(hb)) hb[o++] = *p1++;
    for (u32 i = 0; nm[i] && o + 1 < sizeof(hb); i++) hb[o++] = nm[i];
    const char *p2 = "\"";
    while (*p2 && o + 1 < sizeof(hb)) hb[o++] = *p2++;
    if (fn[0]) {
        const char *p3 = "; filename=\"";
        while (*p3 && o + 1 < sizeof(hb)) hb[o++] = *p3++;
        for (u32 i = 0; fn[i] && o + 1 < sizeof(hb); i++) hb[o++] = fn[i];
        const char *p4 = "\"";
        while (*p4 && o + 1 < sizeof(hb)) hb[o++] = *p4++;
    }
    const char *p5 = "\r\nContent-Type: ";
    while (*p5 && o + 1 < sizeof(hb)) hb[o++] = *p5++;
    for (u32 i = 0; ty[i] && o + 1 < sizeof(hb); i++) hb[o++] = ty[i];
    const char *p6 = "\r\n\r\n";
    while (*p6 && o + 1 < sizeof(hb)) hb[o++] = *p6++;
    hb[o] = 0;
    u64 content_len = path ? file_len : mem_len;
    u64 add = (u64)(2 + mp_slen(h->boundary) + 2) + o + content_len + 2;
    if (h->total + add > MP_MAX_TOTAL) return false;
    mp_part_t *pt = &h->parts[h->nparts];
    kmemset(pt, 0, sizeof(*pt));
    for (u32 i = 0; i < o; i++) pt->hdr[i] = hb[i];
    pt->hdr_len = o;
    if (path) {
        pt->is_file = 1;
        mp_copy(pt->path, path, sizeof(pt->path));
        pt->file_len = file_len; pt->file_off = 0;
    } else {
        if (mem_len) {
            pt->mem = (u8 *)kmalloc(mem_len);
            if (!pt->mem) return false;
            kmemcpy(pt->mem, mem, mem_len);
        }
        pt->mem_len = mem_len;
    }
    h->total += add;
    h->nparts++;
    return true;
}
bool net_mp_add_text(void *vh, const char *name, const char *value) {
    mp_handle_t *h = (mp_handle_t *)vh;
    if (!h || !name || !value) return false;
    u32 vl = mp_slen(value);
    if (vl > MP_MAX_TEXT) return false;
    return mp_add_part(h, name, 0, "text/plain", (const u8 *)value, vl, 0, 0);
}
bool net_mp_add_blob(void *vh, const char *name, const void *data, u32 len, const char *filename, const char *type) {
    mp_handle_t *h = (mp_handle_t *)vh;
    if (!h || !name || (!data && len)) return false;
    if (len > MP_MAX_BLOB) return false;
    char fn[96];
    if (filename && filename[0]) mp_copy(fn, filename, sizeof(fn));
    else mp_copy(fn, "blob", sizeof(fn));
    return mp_add_part(h, name, fn, type && type[0] ? type : "application/octet-stream", (const u8 *)data, len, 0, 0);
}
bool net_mp_add_file(void *vh, const char *name, const char *path) {
    mp_handle_t *h = (mp_handle_t *)vh;
    if (!h || !name || !path) return false;
    bool isdir = false; u64 size = 0;
    if (!fs_path_info64(path, &isdir, &size) || isdir) return false;
    char fn[96]; const char *base = path;
    for (u32 i = 0; path[i]; i++) if (path[i] == '/') base = path + i + 1;
    mp_copy(fn, base[0] ? base : "file", sizeof(fn));
    char ty[64]; mp_guess_type(path, ty, sizeof(ty));
    return mp_add_part(h, name, fn, ty, 0, 0, path, size);
}
u64 net_mp_total(void *vh) {
    mp_handle_t *h = (mp_handle_t *)vh;
    return h ? h->total : 0;
}
void net_mp_content_type(void *vh, char *out, u32 cap) {
    mp_handle_t *h = (mp_handle_t *)vh;
    if (!h || !out || !cap) return;
    mp_copy(out, "multipart/form-data; boundary=", cap);
    u32 o = mp_slen(out);
    for (u32 i = 0; h->boundary[i] && o + 1 < cap; i++) out[o++] = h->boundary[i];
    out[o] = 0;
}
/* Emit the next <=cap bytes of the body into buf. Returns bytes
   produced (0 = body fully emitted), or -1 on a file read error.
   Advances the fill cursor; the caller keeps the chunk until ACKed. */
static int mp_fill(void *vh, u8 *buf, u32 cap) {
    mp_handle_t *h = (mp_handle_t *)vh;
    if (!h || !buf || !cap) return -1;
    u32 produced = 0;
    while (produced < cap) {
        if (h->cur_part >= h->nparts) {
            if (h->final_done) break;
            char fin[96]; u32 fl = 0;
            fin[fl++] = '-'; fin[fl++] = '-';
            for (u32 i = 0; h->boundary[i] && fl < sizeof(fin); i++) fin[fl++] = h->boundary[i];
            fin[fl++] = '-'; fin[fl++] = '-'; fin[fl++] = '\r'; fin[fl++] = '\n';
            u32 n = fl - (u32)h->cur_off; if (n > cap - produced) n = cap - produced;
            kmemcpy(buf + produced, fin + h->cur_off, n);
            produced += n; h->cur_off += n;
            if (h->cur_off >= fl) h->final_done = true;
            continue;
        }
        mp_part_t *p = &h->parts[h->cur_part];
        if (h->cur_stage == 0) {
            char pre[96]; u32 pl = 0;
            pre[pl++] = '-'; pre[pl++] = '-';
            for (u32 i = 0; h->boundary[i] && pl < sizeof(pre); i++) pre[pl++] = h->boundary[i];
            pre[pl++] = '\r'; pre[pl++] = '\n';
            u32 n = pl - (u32)h->cur_off; if (n > cap - produced) n = cap - produced;
            kmemcpy(buf + produced, pre + h->cur_off, n);
            produced += n; h->cur_off += n;
            if (h->cur_off >= pl) { h->cur_stage = 1; h->cur_off = 0; }
        } else if (h->cur_stage == 1) {
            u32 n = p->hdr_len - (u32)h->cur_off; if (n > cap - produced) n = cap - produced;
            kmemcpy(buf + produced, p->hdr + h->cur_off, n);
            produced += n; h->cur_off += n;
            if (h->cur_off >= p->hdr_len) { h->cur_stage = 2; h->cur_off = 0; }
        } else if (h->cur_stage == 2) {
            if (p->is_file) {
                u64 remain = p->file_len - p->file_off;
                if (remain == 0) { h->cur_stage = 3; h->cur_off = 0; continue; }
                u32 n = remain > (u64)(cap - produced) ? (cap - produced) : (u32)remain;
                u64 got = 0;
                if (!fs_read_range(p->path, p->file_off, buf + produced, n, &got) || got != n) return -1;
                produced += (u32)got; p->file_off += got; h->cur_off += got;
                if (p->file_off >= p->file_len) { h->cur_stage = 3; h->cur_off = 0; }
            } else {
                u32 n = p->mem_len - (u32)h->cur_off; if (n > cap - produced) n = cap - produced;
                kmemcpy(buf + produced, p->mem + h->cur_off, n);
                produced += n; h->cur_off += n;
                if (h->cur_off >= p->mem_len) { h->cur_stage = 3; h->cur_off = 0; }
            }
        } else {
            u32 n = 2 - (u32)h->cur_off; if (n > cap - produced) n = cap - produced;
            const char *crlf = "\r\n";
            kmemcpy(buf + produced, crlf + h->cur_off, n);
            produced += n; h->cur_off += n;
            if (h->cur_off >= 2) { h->cur_part++; h->cur_stage = 0; h->cur_off = 0; }
        }
    }
    return (int)produced;
}
/* Stream a multipart body in the synchronous path: <=1400-byte
   chunks, each ACK-awaited with one retransmit (net_tcp_send
   discipline). No net_rx_lock is held here (tcp_send takes it per
   segment); mp_fill's fs reads are legal in this context. */
static bool http_send_mp_stream(void *mp) {
    u8 scratch[MP_CHUNK];
    for (;;) {
        int n = mp_fill(mp, scratch, sizeof(scratch));
        if (n < 0) return false;
        if (n == 0) return true;
        u32 seq = tc.snd_nxt;
        tcp_send(TF_PSH | TF_ACK, scratch, (u32)n);
        u64 dl = sched_ticks_count() + 200;
        while (seq_before(tc.snd_una, seq + (u32)n) && !tc.fin_got && !tc.rst_got && sched_ticks_count() < dl) { net_poll(); thread_sleep_ticks(1); }
        if (seq_before(tc.snd_una, seq + (u32)n) && !tc.fin_got) {
            if (tc.rst_got) return false;
            tc.snd_nxt = seq; tcp_send(TF_PSH | TF_ACK, scratch, (u32)n);
            dl = sched_ticks_count() + 200;
            while (seq_before(tc.snd_una, seq + (u32)n) && !tc.fin_got && !tc.rst_got && sched_ticks_count() < dl) { net_poll(); thread_sleep_ticks(1); }
            if (seq_before(tc.snd_una, seq + (u32)n) && !tc.fin_got) return false;
        }
    }
}

static long net_http_req_cb(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, void *mp, http_sink_fn sink, void *ctx, bool use_cache, dl_result_t *dl, const char *force_name, bool top_level) {
    /* o178hunt: a failed request must never report the previous request's status */
    g_http_status = 0; g_http_location[0] = 0; g_http_charset[0] = 0; g_http_headers[0] = 0;
    /* o187: the download out-param starts inert; the drain fills it. */
    if (dl) {
        dl->active = false; dl->failed = false; dl->forced = false;
        dl->filename[0] = 0; dl->path[0] = 0;
        dl->bytes = 0; dl->total = 0; dl->has_total = false;
        dl->status = 0; dl->sha[0] = 0;
    }
    /* o183: cache eligibility + conditional-request staging */
    bool cache_ok = false;
    char cond[256]; cond[0] = 0;
    /* o216: Cookie header as sent by the last attempt (for the Vary key) */
    char ck_sent[NET_REQ_COOKIE_CAP]; ck_sent[0] = 0;
    u8 *cap_buf = 0;
    cookie_load_once();   /* o181: lock-free here; guarantees load precedes any drain/store below */
    if (!present || net_busy || !sink) return -1;
    if (!(url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]==':'&&url[5]=='/'&&url[6]=='/')) return -1;
    const char* p = url + 7;
    char host[96]; u32 hn = 0;
    while (*p && *p != '/' && *p != ':' && hn < 95) host[hn++] = *p++;
    host[hn] = 0;
    u32 port = 80;
    if (*p == ':') { p++; port = 0; while (*p >= '0' && *p <= '9') { port = port * 10 + (u32)(*p - '0'); p++; } }
    if (!*p) { p = "/"; }
    const char* path = p;
    const char* req_path = p;   /* o154: path is consumed by the build loop below; keep a copy */
    if (!hn) return -1;
    /* o183: fresh cache hit serves without touching the wire; a stale
       entry stages conditional headers for revalidation. */
    cache_ok = use_cache && method[0] == 'G' && method[1] == 'E' && method[2] == 'T' && !method[3] && (!extra_headers || !*extra_headers);
    if (cache_ok) {
        cache_ensure();
        net_rx_lock();
        /* o216: Vary lookup over the canonical header block (Cookie as it
           will be sent + fixed defaults; cond excluded on both sides). */
        char ck_early[NET_REQ_COOKIE_CAP]; char sh0[96]; ck_site_host(sh0, sizeof(sh0));
        (void)net_cookie_header(host, req_path, false, sh0, method, top_level, ck_early, sizeof(ck_early));
        char vary_hdrs[768];
        cache_canon_hdrs(ck_early, extra_headers, "", vary_hdrs, sizeof(vary_hdrs));
        int ci = cache_find_vary(url, vary_hdrs);
        if (ci >= 0) {
            cache_ent_t *e = &cache_tab[ci];
            u64 now = sched_ticks_count();
            if (!e->no_cache && e->expires_tick && now < e->expires_tick) {
                u32 slen = e->len;
                cache_touch(ci);
                cache_hits++;
                g_http_status = 200; g_http_location[0] = 0;
                { int q = 0; while (q < 23 && e->charset[q]) { g_http_charset[q] = e->charset[q]; q++; } g_http_charset[q] = 0; }
                bool ok = sink(ctx, e->body, slen);
                serial_text("[CACHE] hit len="); serial_hex32(slen);
                serial_text(" url="); cache_print_url(url); serial_text("\r\n");
                net_rx_unlock();
                return ok ? (long)slen : -1;
            }
            cond[0] = 0;
            if (e->etag[0]) cache_cond_add(cond, sizeof(cond), "If-None-Match", e->etag);
            if (e->lastmod[0]) cache_cond_add(cond, sizeof(cond), "If-Modified-Since", e->lastmod);
            cache_miss_n++;
            serial_text("[CACHE] reval url="); cache_print_url(url); serial_text("\r\n");
        } else {
            cache_miss_n++;
            serial_text("[CACHE] miss url="); cache_print_url(url); serial_text("\r\n");
        }
        net_rx_unlock();
    }
    net_busy = true;
    /* o207: pool lookup precedes DNS (keyed by host string): a hit
       skips resolution entirely -- the harness counts the "[NET] http
       host" line to prove the second request did no DNS. */
    int pool_slot = -1; bool pool_reused = false;
    u32 pool_ip = 0;
    { int ps = pool_lookup(host, (u16)port, &pool_ip); if (ps >= 0) { pool_slot = ps; pool_reused = true; } }
    u32 ip = 0;
    if (pool_reused) {
        ip = pool_ip;
    } else if (!host_is_ip(host, &ip) && !dns_resolve_locked(host, &ip)) { net_busy = false; return -1; }
    if (!pool_reused) { char is[16]; net_format_ip(ip, is); serial_text("[NET] http host "); serial_text(host); serial_text(" -> "); serial_text(is); serial_text("\r\n"); }
    long result = -1;
    int used_slot = 0;   /* slot of the last attempt (0 = legacy fallback) */
    int saved_tc_cur = tc_cur;   /* sync path runs with tc_cur == 0 */
    /* o207: at most two attempts -- attempt 0 may reuse a pooled
       connection, attempt 1 is always fresh (stale-retry). tc_cur is
       the attempt's slot throughout; net_poll's demux and the
       RTO/ACK pumps save/restore it, so this is safe. */
    for (int pattempt = 0; pattempt < 2; pattempt++) {
        bool fresh = (pattempt == 1) || !pool_reused;
        int slot;
        bool connected = false;
        if (!fresh) {
            slot = pool_slot;
            tc_cur = slot;
            connected = true;   /* validated by pool_lookup */
        } else {
            slot = net_tcp_slot_alloc();
            if (slot < 0) slot = 0;   /* no slot: legacy slot 0, no pooling */
            tc_cur = slot;
            kmemset(&tc, 0, sizeof(tc));
            tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = ip; tc.dst_port = (u16)port;
            tc.src_port = tcp_sport_counter++; if (tcp_sport_counter > 60000) tcp_sport_counter = 50000;
            u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
            tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
            tcp_rxlen = 0; tc.fin_got = false; tc.rst_got = false;
            for (int attempt = 0; attempt < 3 && !connected; attempt++) {
                tc.snd_nxt = iss;
                tcp_send(TF_SYN, 0, 0);
                u64 dl = sched_ticks_count() + 250;
                while (tc.state != 2 && !tc.rst_got && sched_ticks_count() < dl) { net_poll(); thread_sleep_ticks(1); }
                connected = (tc.state == 2);
            }
        }
        used_slot = slot;
        if (!connected || tc.rst_got) {
            /* Connect failed (or the peer RST during connect). A
               reused slot goes stale-retry; a fresh slot just fails. */
            if (slot != 0) pool_drop(slot);
            result = -1;
            if (pattempt == 0 && pool_reused) {
                serial_text("[POOL] stale-retry host="); serial_text(host); serial_text(" (connect)\r\n");
                pool_reused = false; pool_slot = -1; continue;
            }
            break;
        }
        if (connected && !tc.rst_got) {
        /* o207: per-attempt reset (o178hunt invariant): attempt 1
           must not inherit attempt 0's status on stale-retry. */
        g_http_status = 0; g_http_location[0] = 0; g_http_charset[0] = 0; g_http_headers[0] = 0;
        static char req[8192]; u32 rn = 0;
        req_app_lim(req, &rn, sizeof(req), method, 8);
        req_app(req, &rn, sizeof(req), " ");
        req_app_lim(req, &rn, sizeof(req), path, NET_REQ_PATH_CAP);
        req_app(req, &rn, sizeof(req), " HTTP/1.1\r\nHost: ");
        req_app(req, &rn, sizeof(req), host);
        { char *ck = ck_sent; char sh[96]; ck_site_host(sh, sizeof(sh));
          u32 cl = net_cookie_header(host, req_path, false, sh, method, top_level, ck, sizeof(ck_sent));
          serial_text("[NET] cookie send host="); serial_text(host); serial_text(" path="); serial_text(req_path);
          serial_text(" n="); serial_hex32((u32)g_ncookies); serial_text(" cl="); serial_hex32(cl);
          if (cl) { serial_text(" "); serial_text(ck); }
          serial_text("\r\n");
          if (cl) { req_app_res(req, &rn, sizeof(req), 512, "\r\n"); req_app_n_res(req, &rn, sizeof(req), 512, ck, cl); } }
        if (extra_headers && *extra_headers) { req_app_res(req, &rn, sizeof(req), 256, "\r\n"); req_app_n_res(req, &rn, sizeof(req), 256, extra_headers, hdr_block_len(extra_headers)); }
        if (cond[0]) { req_app_res(req, &rn, sizeof(req), 256, "\r\n"); req_app_n_res(req, &rn, sizeof(req), 256, cond, hdr_block_len(cond)); }
        req_app_res(req, &rn, sizeof(req), 128, "\r\nUser-Agent: AlexOS/" LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\nConnection: keep-alive\r\n");
        /* o209: advertise gzip/deflate (separate append: the UA block
           above is already sized to its 128-byte reserve). */
        req_app_res(req, &rn, sizeof(req), 96, "Accept-Encoding: gzip, deflate\r\n");
        /* o186: a multipart handle replaces the flat urlencoded body:
           headers carry its Content-Type/Length; the body streams
           afterwards (never staged in req[]). wire_len covers headers
           + streamed body for the ACK wait below. */
        u32 wire_len = rn;
        if (mp) {
            char ctb[128]; net_mp_content_type(mp, ctb, sizeof(ctb));
            req_app_res(req, &rn, sizeof(req), 64, "Content-Type: ");
            req_app_res(req, &rn, sizeof(req), 64, ctb);
            req_app_res(req, &rn, sizeof(req), 64, "\r\nContent-Length: ");
            char lb[24]; int ll = mp_dec(lb, net_mp_total(mp)); lb[ll] = 0;
            req_app_res(req, &rn, sizeof(req), 64, lb);
            req_app(req, &rn, sizeof(req), "\r\n\r\n");
            wire_len = rn + (u32)net_mp_total(mp);
        } else if (body && body_len) {
            req_app_res(req, &rn, sizeof(req), 64, "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: ");
            char lb[12]; int li = 0; u32 v = body_len; if (!v) lb[li++] = '0';
            char rb[12]; int ri = 0; while (v) { rb[ri++] = (char)('0' + v % 10); v /= 10; }
            while (ri) lb[li++] = rb[--ri]; lb[li] = 0;
            req_app_res(req, &rn, sizeof(req), 64, lb);
            req_app(req, &rn, sizeof(req), "\r\n\r\n");
            for (u32 i = 0; i < body_len && rn + 1 < sizeof(req); i++) req[rn++] = body[i];
            wire_len = rn;
        } else {
            req_app(req, &rn, sizeof(req), "\r\n");
            wire_len = rn;
        }
        req[rn] = 0;
        u32 req_seq = tc.snd_nxt;
        tcp_send(TF_PSH | TF_ACK, (const u8*)req, rn);
        bool send_ok = true;
        if (mp) send_ok = http_send_mp_stream(mp);
        u64 ack_dl = sched_ticks_count() + 200;
        while (send_ok && seq_before(tc.snd_una, req_seq + wire_len) && !tc.fin_got && sched_ticks_count() < ack_dl) { net_poll(); thread_sleep_ticks(1); }
        if (send_ok && seq_before(tc.snd_una, req_seq + wire_len) && !tc.fin_got) {
            if (mp) send_ok = false;   /* no whole-request resend for a streamed body */
            else { tc.snd_nxt = req_seq; tcp_send(TF_PSH | TF_ACK, (const u8*)req, rn); }
        }
        if (!send_ok) {
            /* o186: body never fully left; skip the drain, fail clean. */
            tcp_send(TF_FIN | TF_ACK, 0, 0);
            if (slot != 0) pool_drop(slot);
            result = -1;
            if (pattempt == 0 && pool_reused) {
                serial_text("[POOL] stale-retry host="); serial_text(host); serial_text(" (send)\r\n");
                pool_reused = false; pool_slot = -1; continue;
            }
            break;
        }
        if (cache_ok) cap_buf = (u8 *)kmalloc(CACHE_ENTRY_CAP);
        http_drain_t d;
        d.headers_done = false; d.chunked = false; d.bad = false;
        d.rec_conn_close = false;   /* o207-fix: set-true-only in http_drain; uninitialized stack residue here made sync keep-alive a coin flip (run1 boot4b: x1 evicted, x2 kept on identical responses) */
        d.rec_mode = false;   /* o189: was uninitialized; a nonzero stack
           residue made http_drain skip g_http_status (sync XHR status 0
           while getResponseHeader still worked). */
        d.dec.state = 0; d.dec.remain = 0; d.dec.llen = 0;
        d.delivered = 0;
        d.content_len = 0; d.has_content_len = false;
        d.code[0] = '0'; d.code[1] = '0'; d.code[2] = '0'; d.code[3] = 0;
        d.sink = sink; d.ctx = ctx; d.req_host = host; d.req_path = req_path;
        d.cap_buf = cap_buf; d.cap_cap = cap_buf ? CACHE_ENTRY_CAP : 0; d.cap_len = 0; d.cap_over = false;
        d.dl_out = dl; d.dl_force_name = force_name;
        d.dl_active = false; d.dl_forced = false;
        /* o200 B11: sync path keeps the direct disk write; the
           bounce is pump-only (dl_bounce must be explicit -- this
           is a stack struct, not memset). */
        d.dl_bounce = false; d.dl_btag = -1; d.dl_seq = -1;
        d.dl_bbuf = 0; d.dl_blen = 0; d.dl_bcap = 0; d.dl_boff = 0;
        d.dl_fname[0] = 0; d.dl_path[0] = 0;
        d.dl_off = 0; d.dl_open = false; d.dl_failed = false;
        d.gz_enc = 0; d.gz_bad = false; d.gz_done = false;
        d.gz_buf = 0; d.gz_len = 0; d.gz_cap = 0; d.gz_decoded = 0;
        http_consumed = 0;
        u64 overall = sched_ticks_count() + 12000;       /* 120 s cap: big bodies + slow WAL sinks */
        u64 last_data = sched_ticks_count(); u64 last_len = 0;
        u64 acked = 0;
        while (!tc.fin_got && sched_ticks_count() < overall) {
            net_poll(); thread_sleep_ticks(1);
            http_drain(&d);
            if (d.bad) break;
            if (http_drain_complete(&d)) break;   /* o207: response done, no need to wait for FIN */
            /* Reopen the receive window as soon as space is drained.
               Without this the peer sits at a zero window until its
               persist timer fires - far past any sane idle timeout. */
            if (http_consumed != acked) { acked = http_consumed; tcp_send(TF_ACK, 0, 0); }
            u64 cur = http_consumed + tcp_rxlen;
            if (cur != last_len) { last_len = cur; last_data = sched_ticks_count();
                /* o187: a download is legitimately long (3 MiB at ~11 KiB/s
                   guest-time needs ~285 s); the flat 120 s overall cap was
                   written for page loads. While a download is active and
                   data keeps arriving, push the deadline out another 120 s.
                   The 6 s stall rule above stays the liveness detector. */
                if (d.dl_active) overall = sched_ticks_count() + 12000; }
            else if (cur > 0 && sched_ticks_count() - last_data > 600) break;   /* idle 6 s after data */
        }
        if (!d.bad) http_drain(&d);                      /* flush the tail */
        /* o209: close-delimited (or FIN-ended) bodies finish here;
           gz_finish decodes the staged body into the sink. */
        gz_maybe_finish(&d, true);
        if (d.headers_done) { u32 hi = 0; while (d.hdr_out[hi] && hi + 1 < sizeof(g_http_headers)) { g_http_headers[hi] = d.hdr_out[hi]; hi++; } g_http_headers[hi] = 0; }
        /* o207: keep-alive-eligible responses return the slot to the
           pool (no FIN); anything else closes it. The stale-retry
           decision is after dl_finish/cache_store below (so a failed
           download is cleaned up first). */
        /* o218-drain: never pool a connection with bytes still buffered
           past the body (a pipelined/error response); the next fetch on
           the slot would misparse them as its own response head. */
        bool keep = http_drain_complete(&d) && !d.rec_conn_close && !tc.fin_got && !tc.rst_got && slot != 0 && tcp_rxlen == 0;
        if (keep) {
            pool_keep(slot, host, ip, (u16)port);
        } else {
            tcp_send(TF_FIN | TF_ACK, 0, 0);
            tcp_pump(20);
            if (slot != 0) pool_drop(slot);
        }
        serial_text("[NET] http "); serial_text(d.code); serial_text(" bytes=");
        { char nb[12]; int nn = 0; u64 v = d.delivered; if (!v) nb[nn++] = '0'; char t[12]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
        serial_text("\r\n");
        if (!d.bad && d.headers_done && d.rec_status == 304) {
            /* o183: revalidation hit — serve the stored body, report 200.
               A 304 with no stored entry (unsolicited) fails clean. */
            net_rx_lock();
            /* o216: 304 refreshes the entry this request's headers key to. */
            char vh304[768]; cache_canon_hdrs(ck_sent, extra_headers, "", vh304, sizeof(vh304));
            char vk304[256]; bool vs304 = false;
            cache_vary_key(vh304, d.rec_vary, vk304, sizeof(vk304), &vs304);
            int ci2 = cache_find_key(url, d.rec_vary, vk304);
            bool served = false; u32 slen = 0;
            if (ci2 >= 0 && cache_ok) {
                cache_ent_t *e = &cache_tab[ci2];
                cache_touch(ci2);
                /* o183: the 304's own headers refresh the stored entry */
                if (d.rec_has_maxage) e->expires_tick = sched_ticks_count() + (u64)d.rec_maxage * 100u;
                if (d.rec_etag[0]) cache_copy(e->etag, d.rec_etag, sizeof(e->etag));
                if (d.rec_lastmod[0]) cache_copy(e->lastmod, d.rec_lastmod, sizeof(e->lastmod));
                cache_copy(e->vary, d.rec_vary, sizeof(e->vary));
                cache_copy(e->vary_key, vk304, sizeof(e->vary_key));
                e->vary_star = vs304;
                e->no_cache = d.rec_no_cache;
                cache_hits++;
                g_http_status = 200; g_http_location[0] = 0;
                { int q = 0; while (q < 23 && e->charset[q]) { g_http_charset[q] = e->charset[q]; q++; } g_http_charset[q] = 0; }
                slen = e->len;
                served = sink(ctx, e->body, slen);
                serial_text("[CACHE] 304 url="); cache_print_url(url); serial_text("\r\n");
            }
            net_rx_unlock();
            result = served ? (long)slen : -1;
        } else {
            /* o209: a decoded body reports its decoded length; the
               wire length still governs the Content-Length check. */
            u32 body_len = (d.gz_enc && !d.gz_bad) ? d.gz_decoded : (u32)d.delivered;
            result = (d.headers_done && !d.bad && (!d.has_content_len || d.chunked || d.delivered == d.content_len)) ? (long)body_len : -1;
        }
        if (d.dl_active) dl_finish(&d, result);
        if (result >= 0 && d.rec_status == 200 && cache_ok && !d.rec_no_store && !d.rec_set_cookie && !d.cap_over && !d.dl_active && cap_buf && d.cap_len == ((d.gz_enc && !d.gz_bad) ? d.gz_decoded : (u32)d.delivered) && d.cap_len <= CACHE_ENTRY_CAP) {
            char vh[768]; cache_canon_hdrs(ck_sent, extra_headers, "", vh, sizeof(vh));
            char vk[256]; bool vs = false;
            cache_vary_key(vh, d.rec_vary, vk, sizeof(vk), &vs);
            cache_store(url, cap_buf, d.cap_len, d.rec_etag, d.rec_lastmod, d.rec_charset, d.rec_maxage, d.rec_has_maxage, d.rec_no_cache, d.rec_vary, vk);
        }
        if (cap_buf) { kfree(cap_buf); cap_buf = 0; }
        gz_free_buf(&d);
        if (!keep && pattempt == 0 && pool_reused && d.delivered == 0) {
            serial_text("[POOL] stale-retry host="); serial_text(host); serial_text(" (drain)\r\n");
            pool_reused = false; pool_slot = -1;
            continue;
        }
        break;
    }
    }
    cookie_flush_if_dirty();   /* o181: drain loop done, net_rx_lock released; dirty-only write-back */
    hsts_flush_if_dirty();   /* o213: same flush point as the cookie jar */
    tc_cur = saved_tc_cur;
    if (used_slot == 0) { tc.active = false; tc.state = 0; }   /* o207: legacy slot 0 only; pooled slots stay ESTABLISHED */
    net_busy = false;
    return result;
}

long net_http_get_cb(const char *url, http_sink_fn sink, void *ctx) {
    return net_http_req_cb(url, "GET", 0, 0, 0, 0, sink, ctx, true, 0, 0, true);
}

/* o187: GET with download detection (see net.h). */
long net_http_get_dl(const char *url, http_sink_fn sink, void *ctx, dl_result_t *dl, const char *force_name) {
    return net_http_req_cb(url, "GET", 0, 0, 0, 0, sink, ctx, true, dl, force_name, true);
}

/* o183: GET that bypasses the cache (fetch_binary: fonts/images/
   scripts keep their own caches). */
long net_http_get_cb_nc(const char *url, http_sink_fn sink, void *ctx) {
    return net_http_req_cb(url, "GET", 0, 0, 0, 0, sink, ctx, false, 0, 0, false);
}

long net_http_post_cb(const char *url, const char *body, u32 body_len, http_sink_fn sink, void *ctx) {
    return net_http_req_cb(url, "POST", body, body_len, 0, 0, sink, ctx, true, 0, 0, false);
}

/* o186: synchronous multipart POST (HTML form upload, sync XHR). */
long net_http_post_mp_cb(const char *url, void *mp, http_sink_fn sink, void *ctx) {
    if (!mp) return -1;
    return net_http_req_cb(url, "POST", 0, 0, 0, mp, sink, ctx, true, 0, 0, false);
}

/* o186: synchronous multipart with an explicit method (sync XHR). */
long net_http_mp_cb(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *ctx) {
    if (!mp) return -1;
    return net_http_req_cb(url, method, 0, 0, extra_headers, mp, sink, ctx, true, 0, 0, false);
}

/* o157: XHR entry point (method + body + caller-supplied headers). */
long net_http_xhr_cb(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *ctx) {
    return net_http_req_cb(url, method, body, body_len, extra_headers, 0, sink, ctx, true, 0, 0, false);
}

/* ---------------- o182: true-async HTTP engine ----------------
 * One active transfer + FIFO queue (NET_ASYNC_MAX outstanding).
 * The active transfer owns a dedicated TCP slot (1..7) and a
 * persistent http_drain_t; the browser's own page load keeps slot 0
 * and the synchronous net_http_req_cb untouched.
 * Pumped from browser_tick (beat thread, no js_lock). Each pump
 * advances the active transfer one phase-step; completions are
 * taken from jsdom_pump (under js_lock) or drained synchronously at
 * navigation. Lock discipline (o179): every pump step try-takes
 * net_busy (atomic test-and-set; skip the beat when the line is
 * busy — never sleep-wait on it) and holds net_rx_lock across the
 * tc_cur-sensitive work; DNS resolution runs lock-free in the
 * RESOLVE phase (it sleeps in udp_exchange). tc_cur switches are
 * save/restore, exactly like net_tcp_input's demux. Cookie stores
 * inside http_drain only touch memory + dirty (o181); the disk
 * flush runs at pump end, outside both locks. */
#define ANET_PHASE_QUEUED  0
#define ANET_PHASE_RESOLVE 1
#define ANET_PHASE_CONNECT 2
#define ANET_PHASE_SEND    3
#define ANET_PHASE_DRAIN   4
#define ANET_PHASE_DONE    5
#define ANET_PHASE_TLS_HS  6   /* o214: TLS handshake between CONNECT and SEND */
typedef struct {
    bool used;
    int tag;
    char url[2048];
    char method[16];
    char body[2048]; u32 body_len;
    /* o186: streamed multipart body (FormData / HTML form upload).
       mp_scratch holds the next <=1400-byte chunk, filled in pump
       Part A (lock-free) and sent in Part B; mp_sent counts ACKed
       body bytes. The handle + scratch are freed in take_done. */
    void *mp; u64 mp_total;
    u8 *mp_scratch; u32 mp_scratch_len;
    u32 mp_chunk_seq; u32 mp_chunk_len; u64 mp_chunk_dl;
    bool mp_chunk_out; bool mp_chunk_resent;
    int mp_send_stage; u64 mp_sent;
    char headers[512];
    http_sink_fn sink; void *sink_ctx;
    /* o183: cache (GET with no extra headers only) */
    char cond[256];
    char vary_hdrs[768];   /* o216: canonical request headers as sent (Vary key source) */
    bool cache_ok; bool reval; bool cache_304;
    u8 *cap_buf;
    char cur[2048];
    char host[96];
    char req_path[2048];
    u32 dst_ip; u16 dst_port;
    bool resolved;
    int slot;
    int pool_slot;   /* o207: Part A pool hint (1 = candidate exists, -1 = none) */
    /* o214: https over anet. is_tls set by parse; tls_idx = TLS pool
       slot (-1 none); stage_slot = extra TCP slot whose rxbuf holds
       decrypted plaintext for http_drain (-1 none). cred_omit =
       jsdom-resolved cookie policy (0 send, 1 omit). stream = SSE:
       stall/deadline caps off in DRAIN. tls_eof = TLS close seen. */
    bool is_tls; int tls_idx; int stage_slot; bool tls_eof;
    u32 tls_sent; u32 mp_tls_sent; bool cred_omit; bool stream;
    int phase;
    int attempt; u64 attempt_dl;
    u64 req_seq; u32 req_len; bool req_sent; u64 send_dl; bool resend_done;
    u64 qseq; /* o189: submission order (FIFO activation) */
    http_drain_t d;
    int status; bool headers_done;
    char location[256];
    u64 delivered;
    u64 deadline; u64 last_data_tick; u64 last_len;
    int done;            /* 0 no, 1 ok, -1 fail, -2 aborted */
    long result;
    bool aborted;
    u32 iss;
} anet_rec_t;
static anet_rec_t anet_q[NET_ASYNC_MAX];
static int anet_active = -1;
static u64 anet_qseq; /* o189: monotonic submission counter */
static u32 anet_magic;
#define ANET_MAGIC 0x414E4554u   /* "ANET" */
static void anet_ensure(void){
    if (anet_magic != ANET_MAGIC) {
        kmemset(anet_q, 0, sizeof(anet_q));
        anet_active = -1;
        anet_qseq = 0;
        anet_magic = ANET_MAGIC;
    }
}
static void anet_copy(char *d, const char *s, u32 cap){
    u32 i = 0; while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; } d[i] = 0;
}
static void anet_hex32(u32 v){
    const char *hx = "0123456789ABCDEF";
    char b[9]; b[8] = 0;
    for (int i = 7; i >= 0; i--) { b[i] = hx[v & 15]; v >>= 4; }
    serial_text(b);
}
/* Parse "http://host[:port]/path" into the record (same shape as
   net_http_req_cb). Returns false on a malformed URL. */
static bool anet_parse_url(anet_rec_t *r){
    const char *url = r->cur;
    /* o214: https:// accepted (is_tls, default port 443). */
    bool https = (url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]=='s'&&url[5]==':'&&url[6]=='/'&&url[7]=='/');
    bool http = (url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]==':'&&url[5]=='/'&&url[6]=='/');
    if (!http && !https) return false;
    const char *p = url + (https ? 8 : 7);
    u32 hn = 0;
    while (*p && *p != '/' && *p != ':' && hn < 95) r->host[hn++] = *p++;
    r->host[hn] = 0;
    u32 port = https ? 443 : 80;
    if (*p == ':') { p++; port = 0; while (*p >= '0' && *p <= '9') { port = port * 10 + (u32)(*p - '0'); p++; } }
    if (!*p) p = "/";
    r->dst_port = (u16)port;
    r->is_tls = https;
    anet_copy(r->req_path, p, sizeof(r->req_path));
    if (!hn) return false;
    return true;
}
/* Build the request bytes for the current hop (same format as the
   synchronous path: method, path, Host, Cookie, extra headers, UA,
   Accept, Content-Type/Length + body for POST). Returns length. */
static u32 anet_build_req(anet_rec_t *r, char *req, u32 cap){
    u32 rn = 0;
    char ck_snap[NET_REQ_COOKIE_CAP]; ck_snap[0] = 0;   /* o216: Cookie as sent */
    req_app_lim(req, &rn, cap, r->method, 8);
    req_app(req, &rn, cap, " ");
    req_app_lim(req, &rn, cap, r->req_path, NET_REQ_PATH_CAP);
    req_app(req, &rn, cap, " HTTP/1.1\r\nHost: ");
    req_app(req, &rn, cap, r->host);
    /* o214: cred_omit (credentials: omit) suppresses the Cookie header. */
    if (!r->cred_omit) { char ck[NET_REQ_COOKIE_CAP]; char sh[96]; ck_site_host(sh, sizeof(sh));
      u32 cl = net_cookie_header(r->host, r->req_path, r->is_tls, sh, r->method, false, ck, sizeof(ck));
      if (cl) { ck_copy(ck_snap, ck, sizeof(ck_snap)); req_app_res(req, &rn, cap, 512, "\r\n"); req_app_n_res(req, &rn, cap, 512, ck, cl); } }
    if (r->headers[0]) { req_app_res(req, &rn, cap, 256, "\r\n"); req_app_n_res(req, &rn, cap, 256, r->headers, hdr_block_len(r->headers)); }
    if (r->cond[0]) { req_app_res(req, &rn, cap, 256, "\r\n"); req_app_n_res(req, &rn, cap, 256, r->cond, hdr_block_len(r->cond)); }
    req_app_res(req, &rn, cap, 128, "\r\nUser-Agent: AlexOS/" LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\nConnection: keep-alive\r\n");
    /* o209: advertise gzip/deflate (separate append, see sync path). */
    req_app_res(req, &rn, cap, 96, "Accept-Encoding: gzip, deflate\r\n");
    /* o216: snapshot the canonical Vary header block (same recipe as the
       RESOLVE lookup below: Cookie as sent + extra headers + defaults). */
    cache_canon_hdrs(ck_snap, r->headers, "", r->vary_hdrs, sizeof(r->vary_hdrs));
    if (r->mp) {
        /* o186: multipart headers only; the body streams in the
           SEND phase, never staged in req[]. */
        char ctb[128]; net_mp_content_type(r->mp, ctb, sizeof(ctb));
        req_app_res(req, &rn, cap, 64, "Content-Type: ");
        req_app_res(req, &rn, cap, 64, ctb);
        req_app_res(req, &rn, cap, 64, "\r\nContent-Length: ");
        char lb[24]; int ll = mp_dec(lb, r->mp_total); lb[ll] = 0;
        req_app_res(req, &rn, cap, 64, lb);
        req_app(req, &rn, cap, "\r\n\r\n");
    } else if (r->body_len) {
        req_app_res(req, &rn, cap, 64, "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: ");
        char lb[12]; int li = 0; u32 v = r->body_len; if (!v) lb[li++] = '0';
        char rb[12]; int ri = 0; while (v) { rb[ri++] = (char)('0' + v % 10); v /= 10; }
        while (ri) lb[li++] = rb[--ri]; lb[li] = 0;
        req_app_res(req, &rn, cap, 64, lb);
        req_app(req, &rn, cap, "\r\n\r\n");
        for (u32 i = 0; i < r->body_len && rn + 1 < cap; i++) req[rn++] = r->body[i];
    } else {
        req_app(req, &rn, cap, "\r\n");
    }
    req[rn] = 0;
    return rn;
}
/* Tear the active connection down (FIN best-effort, no wait) and free
   the slot. Caller holds net_rx_lock. */
static void anet_teardown_locked(anet_rec_t *r){
    /* o214: TLS session + plaintext stage slot die with the record.
       Close first (close_notify best-effort, no sleep), then free
       the pool entry and zero the stage slot. Runs before the
       slot<0 early return so cancel_all also cleans TLS up. */
    if (r->tls_idx >= 0) { tls_sess_close(r->tls_idx); tls_sess_free(r->tls_idx); r->tls_idx = -1; }
    if (r->stage_slot > 0) { kmemset(&tc_slots[r->stage_slot], 0, sizeof(tconn_t)); r->stage_slot = -1; }
    if (r->slot < 0) return;
    pool_forget(r->slot);   /* o207-fix: slot dies here; never leave a dangling pool entry pointing at it */
    int sv = tc_cur; tc_cur = r->slot;
    if (tc.active && tc.state == 2 && !tc.rst_got) tcp_send(TF_FIN | TF_ACK, 0, 0);
    tc_cur = sv;
    kmemset(&tc_slots[r->slot], 0, sizeof(tconn_t));
    r->slot = -1;
}
/* Mark done (caller holds net_rx_lock) and print the [NET] line in the
   synchronous format. Teardown runs here so take_done never sees a
   live slot. */
static void anet_finish_locked(anet_rec_t *r, int done, long result){
    serial_text("[NET] http "); serial_text(r->d.code); serial_text(" bytes=");
    { char nb[12]; int nn = 0; u64 v = r->d.delivered; if (!v) nb[nn++] = '0'; char t[12]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
    serial_text("\r\n");
    /* o207: a successful keep-alive-eligible transfer returns its
       slot to the pool (no FIN); failures, aborts and close-marked
       responses tear down as before. */
    bool keep = false;
    if (done == 1 && !r->is_tls && r->slot > 0 && http_drain_complete(&r->d) && !r->d.rec_conn_close && !r->d.bad) {
        int sv = tc_cur; tc_cur = r->slot;
        /* o218-drain: never pool with bytes still buffered past the body. */
        keep = tc.active && tc.state == 2 && !tc.rst_got && !tc.fin_got && tcp_rxlen == 0;
        tc_cur = sv;
    }
    if (keep) {
        pool_keep(r->slot, r->host, r->dst_ip, r->dst_port);
        r->slot = -1;
    } else {
        anet_teardown_locked(r);
    }
    r->done = done; r->result = result; r->phase = ANET_PHASE_DONE;
    if (anet_active >= 0 && &anet_q[anet_active] == r) anet_active = -1;
}
static void anet_fail_locked(anet_rec_t *r){
    serial_text("[ANET] fail tag="); anet_hex32((u32)r->tag);
    serial_text(" phase="); anet_hex32((u32)r->phase); serial_text("\r\n");
    anet_finish_locked(r, -1, -1);
}
/* o214: extended submit — cred_omit (credentials: omit) and stream
   (SSE: no stall/deadline caps in DRAIN). Plain net_async_submit
   below is the old-signature wrapper. */
int net_async_submit_ex(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag, bool cred_omit, bool stream){
    if (!present || !url || !method || !sink) return -1;
    if (body_len >= sizeof(((anet_rec_t *)0)->body)) return -1;
    /* o183: capture buffer allocated before the lock (no heap work
       under net_rx_lock); freed in take_done. */
    bool cache_ok = (method[0] == 'G' && method[1] == 'E' && method[2] == 'T' && !method[3]) && (!extra_headers || !*extra_headers);
    u8 *cap_buf = 0;
    if (cache_ok) cap_buf = (u8 *)kmalloc(CACHE_ENTRY_CAP);
    anet_ensure();
    net_rx_lock();
    for (int i = 0; i < NET_ASYNC_MAX; i++)
        if (anet_q[i].used && anet_q[i].tag == tag) { net_rx_unlock(); if (cap_buf) kfree(cap_buf); return -2; }
    int free_i = -1, used_n = 0;
    for (int i = 0; i < NET_ASYNC_MAX; i++) {
        if (anet_q[i].used) used_n++;
        else if (free_i < 0) free_i = i;
    }
    if (used_n >= NET_ASYNC_MAX || free_i < 0) { net_rx_unlock(); if (cap_buf) kfree(cap_buf); return -1; }
    anet_rec_t *r = &anet_q[free_i];
    kmemset(r, 0, sizeof(*r));
    r->used = true; r->tag = tag; r->qseq = ++anet_qseq;
    anet_copy(r->url, url, sizeof(r->url));
    anet_copy(r->cur, url, sizeof(r->cur));
    anet_copy(r->method, method, sizeof(r->method));
    if (body && body_len) { for (u32 i = 0; i < body_len; i++) r->body[i] = body[i]; r->body_len = body_len; }
    if (extra_headers) anet_copy(r->headers, extra_headers, sizeof(r->headers));
    r->sink = sink; r->sink_ctx = sink_ctx;
    r->cache_ok = cache_ok; r->reval = false; r->cache_304 = false; r->cond[0] = 0;
    r->cap_buf = cap_buf;
    r->slot = -1; r->pool_slot = -1; r->phase = ANET_PHASE_QUEUED;
    r->tls_idx = -1; r->stage_slot = -1; r->tls_eof = false; r->tls_sent = 0; r->mp_tls_sent = 0;
    r->cred_omit = cred_omit; r->stream = stream;
    r->d.rec_mode = true;
    r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
    net_rx_unlock();
    serial_text("[ANET] submit tag="); anet_hex32((u32)tag);
    serial_text(" "); serial_text(url); serial_text("\r\n");
    return 0;
}
int net_async_submit(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag){
    return net_async_submit_ex(url, method, body, body_len, extra_headers, sink, sink_ctx, tag, false, false);
}
/* o186: submit a streamed multipart transfer. Takes ownership of
   the handle on success (freed in take_done); on failure the
   caller keeps (and must free) it. The scratch buffer is allocated
   before the lock (no heap work under net_rx_lock, o183 rule). */
int net_async_submit_mp_ex(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag, bool cred_omit){
    if (!present || !url || !method || !mp || !sink) return -1;
    u8 *scratch = (u8 *)kmalloc(MP_CHUNK);
    if (!scratch) return -1;
    anet_ensure();
    net_rx_lock();
    for (int i = 0; i < NET_ASYNC_MAX; i++)
        if (anet_q[i].used && anet_q[i].tag == tag) { net_rx_unlock(); kfree(scratch); return -2; }
    int free_i = -1, used_n = 0;
    for (int i = 0; i < NET_ASYNC_MAX; i++) {
        if (anet_q[i].used) used_n++;
        else if (free_i < 0) free_i = i;
    }
    if (used_n >= NET_ASYNC_MAX || free_i < 0) { net_rx_unlock(); kfree(scratch); return -1; }
    anet_rec_t *r = &anet_q[free_i];
    kmemset(r, 0, sizeof(*r));
    r->used = true; r->tag = tag; r->qseq = ++anet_qseq;
    anet_copy(r->url, url, sizeof(r->url));
    anet_copy(r->cur, url, sizeof(r->cur));
    anet_copy(r->method, method, sizeof(r->method));
    if (extra_headers) anet_copy(r->headers, extra_headers, sizeof(r->headers));
    r->sink = sink; r->sink_ctx = sink_ctx;
    r->mp = mp; r->mp_total = net_mp_total(mp);
    r->mp_scratch = scratch;
    r->tls_idx = -1; r->stage_slot = -1; r->tls_eof = false; r->tls_sent = 0; r->mp_tls_sent = 0;
    r->cred_omit = cred_omit; r->stream = false;
    r->cache_ok = false; r->reval = false; r->cache_304 = false; r->cond[0] = 0;
    r->cap_buf = 0;
    r->slot = -1; r->pool_slot = -1; r->phase = ANET_PHASE_QUEUED;
    r->d.rec_mode = true;
    r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
    net_rx_unlock();
    serial_text("[ANET] submit-mp tag="); anet_hex32((u32)tag);
    serial_text(" "); serial_text(url); serial_text("\r\n");
    return 0;
}
int net_async_submit_mp(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag){
    return net_async_submit_mp_ex(url, method, mp, extra_headers, sink, sink_ctx, tag, false);
}
bool net_async_pending(void){
    anet_ensure();
    net_rx_lock();
    bool p = false;
    for (int i = 0; i < NET_ASYNC_MAX; i++) if (anet_q[i].used) { p = true; break; }
    net_rx_unlock();
    return p;
}
bool net_async_take_done(int *tag_out, int *status_out, long *delivered_out, int *fail_out, char *location_out, int location_cap, char *headers_out, int headers_cap){
    anet_ensure();
    net_rx_lock();
    for (int i = 0; i < NET_ASYNC_MAX; i++) {
        anet_rec_t *r = &anet_q[i];
        if (!r->used || !r->done) continue;
        *tag_out = r->tag;
        *status_out = r->status;
        *delivered_out = r->result;
        *fail_out = (r->done == 1) ? 0 : (r->done == -2 ? 2 : 1);
        if (location_out && location_cap > 0) {
            u32 li = 0;
            while (r->location[li] && li + 1 < (u32)location_cap) { location_out[li] = r->location[li]; li++; }
            location_out[li] = 0;
        }
        if (headers_out && headers_cap > 0) {
            u32 hi = 0;
            while (r->d.hdr_out[hi] && hi + 1 < (u32)headers_cap) { headers_out[hi] = r->d.hdr_out[hi]; hi++; }
            headers_out[hi] = 0;
        }
        serial_text("[ANET] take tag="); anet_hex32((u32)r->tag);
        serial_text(" status="); anet_hex32((u32)r->status);
        serial_text(" fail="); anet_hex32((u32)*fail_out); serial_text("\r\n");
        u8 *cap = r->cap_buf;   /* o183: freed after unlock (no heap work under the lock) */
        void *mp = r->mp; u8 *msc = r->mp_scratch;   /* o186: same rule */
        u8 *gz = r->d.gz_buf;   /* o209: same rule */
        kmemset(r, 0, sizeof(*r));
        net_rx_unlock();
        if (cap) kfree(cap);
        if (msc) kfree(msc);
        if (mp) net_mp_free(mp);
        if (gz) kfree(gz);
        return true;
    }
    net_rx_unlock();
    return false;
}
bool net_async_query(int tag, bool *headers_done, int *status_out, u64 *delivered_out){
    anet_ensure();
    net_rx_lock();
    for (int i = 0; i < NET_ASYNC_MAX; i++) {
        anet_rec_t *r = &anet_q[i];
        if (!r->used || r->tag != tag) continue;
        *headers_done = r->headers_done;
        *status_out = r->status;
        *delivered_out = r->delivered;
        net_rx_unlock();
        return true;
    }
    net_rx_unlock();
    return false;
}
/* o215: non-consuming header-block read for fetch early-resolve. Once
   headers_done, copy the raw header block (hdr_out) without taking
   the record out of the queue (take_done consumes it). */
bool net_async_query_headers(int tag, char *out, int cap){
    anet_ensure();
    net_rx_lock();
    for (int i = 0; i < NET_ASYNC_MAX; i++) {
        anet_rec_t *r = &anet_q[i];
        if (!r->used || r->tag != tag) continue;
        if (!r->headers_done) { net_rx_unlock(); return false; }
        u32 hi = 0;
        if (out && cap > 0) {
            while (r->d.hdr_out[hi] && hi + 1 < (u32)cap) { out[hi] = r->d.hdr_out[hi]; hi++; }
            out[hi] = 0;
        }
        net_rx_unlock();
        return true;
    }
    net_rx_unlock();
    return false;
}
/* o214: true when the engine record for tag exists and is finished
   (done != 0), or when no record exists at all (nothing outstanding:
   the ajob deadline check treats that as done so a response that
   already landed is never reported as a timeout). */
bool net_async_is_done(int tag){
    anet_ensure();
    net_rx_lock();
    for (int i = 0; i < NET_ASYNC_MAX; i++) {
        anet_rec_t *r = &anet_q[i];
        if (!r->used || r->tag != tag) continue;
        bool d = r->done != 0;
        net_rx_unlock();
        return d;
    }
    net_rx_unlock();
    return true;
}
void net_async_abort_tag(int tag){
    anet_ensure();
    net_rx_lock();
    for (int i = 0; i < NET_ASYNC_MAX; i++) {
        anet_rec_t *r = &anet_q[i];
        if (!r->used || r->tag != tag || r->done) continue;
        r->aborted = true;
        if (r->phase == ANET_PHASE_QUEUED) {
            /* never started: no slot to tear down */
            r->done = -2; r->result = -1; r->phase = ANET_PHASE_DONE;
            if (anet_active == i) anet_active = -1;
        }
        serial_text("[ANET] abort tag="); anet_hex32((u32)tag); serial_text("\r\n");
        break;
    }
    net_rx_unlock();
}
void net_async_cancel_all(void){
    anet_ensure();
    net_rx_lock();
    for (int i = 0; i < NET_ASYNC_MAX; i++) {
        anet_rec_t *r = &anet_q[i];
        if (!r->used || r->done) continue;
        anet_teardown_locked(r);
        r->done = -2; r->result = -1; r->phase = ANET_PHASE_DONE;
    }
    anet_active = -1;
    net_rx_unlock();
    serial_text("[ANET] cancel-all\r\n");
}
/* o214: headers-arrived hook shared by the plain and TLS drain loops
   (304-on-revalidation serves the stored body, reports 200). */
static void anet_on_headers_locked(anet_rec_t *r){
    if (r->d.rec_status == 304 && r->reval) {
        /* o216: 304 refreshes the entry this request's headers key to. */
        char vk304[256]; bool vs304 = false;
        cache_vary_key(r->vary_hdrs, r->d.rec_vary, vk304, sizeof(vk304), &vs304);
        int ci = cache_find_key(r->url, r->d.rec_vary, vk304);
        if (ci >= 0) {
            cache_ent_t *e = &cache_tab[ci];
            bool ok = r->sink(r->sink_ctx, e->body, e->len);
            if (ok) {
                cache_touch(ci);
                if (r->d.rec_has_maxage) e->expires_tick = sched_ticks_count() + (u64)r->d.rec_maxage * 100u;
                if (r->d.rec_etag[0]) cache_copy(e->etag, r->d.rec_etag, sizeof(e->etag));
                if (r->d.rec_lastmod[0]) cache_copy(e->lastmod, r->d.rec_lastmod, sizeof(e->lastmod));
                cache_copy(e->vary, r->d.rec_vary, sizeof(e->vary));
                cache_copy(e->vary_key, vk304, sizeof(e->vary_key));
                e->vary_star = vs304;
                e->no_cache = r->d.rec_no_cache;
                cache_hits++;
                r->d.code[0] = '2'; r->d.code[1] = '0'; r->d.code[2] = '0';
                r->d.delivered = e->len; r->delivered = e->len;
                r->status = 200; r->cache_304 = true;
                serial_text("[CACHE] 304 url="); cache_print_url(r->url); serial_text("\r\n");
            }
        }
    }
}
void net_async_pump(void){
    if (!present) return;
    anet_ensure();
    u64 now = sched_ticks_count();
    /* Part A (lock-free): DNS resolution sleeps in udp_exchange; it
       must never run under net_rx_lock or net_busy. */
    net_dbg_where = 0xA1;
    net_rx_lock();
    int ai = anet_active;
    if (ai < 0) {
        /* o189: FIFO -- oldest QUEUED record first. Lowest-index
           scan starves high slots: submit reuses the lowest free
           slot, so newer jobs perpetually re-occupy slots 0/1
           while queued jobs in slots 2/3 never activate (run6). */
        u64 best = ~(u64)0; int bi = -1;
        for (int i = 0; i < NET_ASYNC_MAX; i++) {
            anet_rec_t *q = &anet_q[i];
            if (q->used && q->phase == ANET_PHASE_QUEUED && !q->done && q->qseq < best) { best = q->qseq; bi = i; }
        }
        if (bi >= 0) { ai = bi; anet_active = bi; anet_q[bi].phase = ANET_PHASE_RESOLVE; }
    }
    anet_rec_t *r = (ai >= 0) ? &anet_q[ai] : 0;
    bool need_dns = r && r->phase == ANET_PHASE_RESOLVE && !r->resolved;
    net_rx_unlock();
    if (!r) return;
    if (need_dns) {
        if (!anet_parse_url(r)) {
            net_rx_lock();
            if (r->used && !r->done) anet_fail_locked(r);
            net_rx_unlock();
            return;
        }
        /* o207: pool hint first -- a pooled entry already knows the
           IP, so skip DNS; Part B re-validates under net_busy. */
        { u32 pip = 0;
          if (pool_peek(r->host, r->dst_port, &pip)) { r->dst_ip = pip; r->pool_slot = 1; }
          else if (!host_is_ip(r->host, &r->dst_ip)) {
            if (!dns_resolve_locked(r->host, &r->dst_ip)) {
                net_rx_lock();
                if (r->used && !r->done) anet_fail_locked(r);
                net_rx_unlock();
                return;
            }
          }
        }
        net_rx_lock();
        if (r->used && !r->done) r->resolved = true;
        net_rx_unlock();
    }
    /* o207 Part A: pool hint (lock-free read; only skips DNS here --
       the authoritative lookup runs under net_busy in Part B). */
    if (r && r->used && !r->done && r->phase == ANET_PHASE_RESOLVE && r->resolved) {
        u32 pip = 0;
        if (pool_peek(r->host, r->dst_port, &pip)) r->pool_slot = 1;
    }
    /* o186: prefill the next upload chunk outside both locks.
       mp_fill reads file content through fs_read_range (sleeps on
       fs_lock), so it must never run under net_rx_lock. The filled
       chunk sits in the record scratch until its ACK lands; a
       retransmit re-sends the scratch without re-filling. */
    if (r && r->used && !r->done && r->phase == ANET_PHASE_SEND && r->mp && r->mp_send_stage == 1 && !r->mp_chunk_out && r->mp_scratch_len == 0 && r->mp_sent < r->mp_total) {
        int fl = mp_fill(r->mp, r->mp_scratch, MP_CHUNK);
        if (fl < 0) {
            net_rx_lock();
            if (r->used && !r->done) anet_fail_locked(r);
            net_rx_unlock();
            return;
        }
        r->mp_scratch_len = (u32)fl;
    }
    /* Part B: the line. Try-take net_busy; a busy line means skip
       this beat (a sync transfer or an LX op owns it), never wait. */
    if (__sync_lock_test_and_set(&net_busy, 1)) return;
    net_rx_lock();
    /* re-read under the lock: cancel_all may have settled it meanwhile */
    if (!r->used || r->done) { net_rx_unlock(); __sync_lock_release(&net_busy); return; }
    if (r->aborted) { anet_finish_locked(r, -2, -1); net_rx_unlock(); __sync_lock_release(&net_busy); return; }
    net_poll();
    now = sched_ticks_count();
    if (r->phase == ANET_PHASE_RESOLVE) {
        if (!r->resolved) { net_rx_unlock(); __sync_lock_release(&net_busy); return; }
        /* o183: fresh cache hit serves without a connection; a stale
           entry stages conditional headers. (Lookup runs after DNS:
           a host that no longer resolves cannot serve a stale entry.) */
        if (r->cache_ok) {   /* o216: https caches too (same Vary rules) */
            cache_ensure();
            /* o216: Vary lookup over the canonical header block. */
            char ck_early[NET_REQ_COOKIE_CAP]; char sh0[96]; ck_site_host(sh0, sizeof(sh0));
            if (!r->cred_omit) (void)net_cookie_header(r->host, r->req_path, r->is_tls, sh0, r->method, false, ck_early, sizeof(ck_early));
            else ck_early[0] = 0;
            char vh[768];
            cache_canon_hdrs(ck_early, r->headers, "", vh, sizeof(vh));
            int ci = cache_find_vary(r->url, vh);
            if (ci >= 0) {
                cache_ent_t *e = &cache_tab[ci];
                u64 now = sched_ticks_count();
                if (!e->no_cache && e->expires_tick && now < e->expires_tick) {
                    u32 slen = e->len;
                    cache_touch(ci);
                    cache_hits++;
                    bool ok = r->sink(r->sink_ctx, e->body, slen);
                    serial_text("[CACHE] hit len="); serial_hex32(slen);
                    serial_text(" url="); cache_print_url(r->url); serial_text("\r\n");
                    r->d.code[0] = '2'; r->d.code[1] = '0'; r->d.code[2] = '0';
                    r->d.delivered = slen; r->delivered = slen;
                    r->status = 200; r->headers_done = true;
                    anet_finish_locked(r, ok ? 1 : -1, ok ? (long)slen : -1);
                    net_rx_unlock(); __sync_lock_release(&net_busy); return;
                }
                r->cond[0] = 0;
                if (e->etag[0]) cache_cond_add(r->cond, sizeof(r->cond), "If-None-Match", e->etag);
                if (e->lastmod[0]) cache_cond_add(r->cond, sizeof(r->cond), "If-Modified-Since", e->lastmod);
                r->reval = true;
                cache_miss_n++;
                serial_text("[CACHE] reval url="); cache_print_url(r->url); serial_text("\r\n");
            } else {
                cache_miss_n++;
                serial_text("[CACHE] miss url="); cache_print_url(r->url); serial_text("\r\n");
            }
        }
        /* o207 Part B: authoritative pool lookup (under net_busy).
           A hit skips the connect entirely: the slot is already
           ESTABLISHED and validated by pool_lookup. */
        int pslot = -1;
        if (r->pool_slot >= 0) {
            u32 pip = 0;
            int ps = pool_lookup(r->host, r->dst_port, &pip);
            if (ps >= 0 && pip == r->dst_ip) pslot = ps;
        }
        if (pslot >= 0 && !r->is_tls) {
            r->slot = pslot; r->attempt = 0; r->attempt_dl = 0;
            r->deadline = now + 12000; r->last_data_tick = now; r->last_len = 0;
            r->phase = ANET_PHASE_SEND; r->req_sent = false; r->resend_done = false;
            serial_text("[POOL] anet reuse host="); serial_text(r->host); serial_text("\r\n");
        } else {
        int slot = net_tcp_slot_alloc();
        if (slot < 0) { anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return; }
        int sv = tc_cur; tc_cur = slot;
        tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = r->dst_ip; tc.dst_port = r->dst_port;
        tc.src_port = tcp_sport_counter++; if (tcp_sport_counter > 60000) tcp_sport_counter = 50000;
        u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
        r->iss = iss; tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
        tcp_rxlen = 0; tc.fin_got = false; tc.rst_got = false;
        tcp_send(TF_SYN, 0, 0);
        tc_cur = sv;
        r->slot = slot; r->attempt = 0; r->attempt_dl = now + 250;
        r->deadline = now + 12000; r->last_data_tick = now; r->last_len = 0;
        r->phase = ANET_PHASE_CONNECT;
        }
    } else if (r->phase == ANET_PHASE_CONNECT) {
        int sv = tc_cur; tc_cur = r->slot;
        if (tc.state == 2) {
            if (r->is_tls) {
                /* o214: TLS handshake — alloc a TLS pool session +
                   a plaintext stage slot, then hs_step each beat
                   until open (deadline still applies, checked in
                   the TLS_HS branch). ALPN is http/1.1 only;
                   fetch/XHR never negotiates h2 here. */
                int ti = tls_sess_alloc();
                int stg = (ti >= 0) ? net_tcp_slot_alloc() : -1;
                if (ti < 0 || stg < 0) {
                    if (ti >= 0) tls_sess_free(ti);
                    tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return;
                }
                r->tls_idx = ti; r->stage_slot = stg;
                tls_sess_begin(ti, r->host, r->slot);
                tls_sess_no_h2(ti);
                r->phase = ANET_PHASE_TLS_HS; r->tls_sent = 0;
                serial_text("[ANET] tls begin host="); serial_text(r->host); serial_text("\r\n");
            } else {
                r->phase = ANET_PHASE_SEND; r->req_sent = false; r->resend_done = false;
            }
        } else if (tc.rst_got) {
            tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return;
        } else if (now >= r->attempt_dl) {
            if (++r->attempt >= 3) { tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return; }
            tc.snd_nxt = r->iss; tcp_send(TF_SYN, 0, 0); r->attempt_dl = now + 250;
        }
        tc_cur = sv;
    } else if (r->phase == ANET_PHASE_TLS_HS) {
        /* o214: drive the handshake one step per beat. net_poll()
           already ran at the top of Part B, so handshake flights
           are in the slot rxbuf. */
        int hs = tls_sess_hs_step(r->tls_idx);
        if (hs == 0) {
            r->phase = ANET_PHASE_SEND; r->req_sent = false; r->resend_done = false; r->tls_sent = 0;
            serial_text("[ANET] tls open host="); serial_text(r->host); serial_text("\r\n");
        } else if (hs < 0 || now >= r->deadline) {
            anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return;
        }
    } else if (r->phase == ANET_PHASE_SEND) {
        int sv = tc_cur; tc_cur = r->slot;
        if (r->is_tls) {
            /* o214: TLS send — no TCP ACK tracking (record overhead
               makes req_len meaningless on the wire). A write that
               accepts all bytes is done; partial writes resume
               next beat (request rebuilt deterministically). */
            if (r->mp) {
                if (r->mp_send_stage == 0) {
                    if (!r->req_sent) {
                        char req[8192];
                        u32 rn = anet_build_req(r, req, sizeof(req));
                        r->req_len = rn; r->tls_sent = 0; r->req_sent = true;
                    }
                    if (r->tls_sent < r->req_len) {
                        char req[8192];
                        u32 rn = anet_build_req(r, req, sizeof(req));
                        int w = tls_sess_write(r->tls_idx, (const u8 *)req + r->tls_sent, rn - r->tls_sent);
                        if (w < 0) { tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return; }
                        r->tls_sent += (u32)w;
                        if (r->tls_sent >= r->req_len) { r->mp_send_stage = 1; r->mp_sent = 0; r->mp_tls_sent = 0; r->mp_chunk_out = false; r->mp_scratch_len = 0; }
                    }
                } else if (r->mp_send_stage == 1) {
                    net_poll();
                    if (r->mp_sent >= r->mp_total) {
                        kmemset(&r->d, 0, sizeof(r->d));
                        r->d.rec_mode = true;
                        r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
                        r->d.sink = r->sink; r->d.ctx = r->sink_ctx; r->d.req_host = r->host; r->d.req_path = r->req_path;
                        r->d.cap_buf = r->cap_buf; r->d.cap_cap = r->cap_buf ? CACHE_ENTRY_CAP : 0; r->d.cap_len = 0; r->d.cap_over = false;
                        http_consumed = 0;
                        r->phase = ANET_PHASE_DRAIN;
                        r->mp_send_stage = 2;
                    } else if (r->mp_scratch_len > 0) {
                        int w = tls_sess_write(r->tls_idx, r->mp_scratch + r->mp_tls_sent, r->mp_scratch_len - r->mp_tls_sent);
                        if (w < 0) { tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return; }
                        r->mp_tls_sent += (u32)w;
                        if (r->mp_tls_sent >= r->mp_scratch_len) { r->mp_sent += r->mp_scratch_len; r->mp_scratch_len = 0; r->mp_tls_sent = 0; }
                    }
                    /* scratch empty: Part A refills next beat. */
                }
            } else {
                if (!r->req_sent) {
                    char req[8192];
                    u32 rn = anet_build_req(r, req, sizeof(req));
                    r->req_len = rn; r->tls_sent = 0; r->req_sent = true;
                }
                if (r->tls_sent < r->req_len) {
                    char req[8192];
                    u32 rn = anet_build_req(r, req, sizeof(req));
                    int w = tls_sess_write(r->tls_idx, (const u8 *)req + r->tls_sent, rn - r->tls_sent);
                    if (w < 0) { tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return; }
                    r->tls_sent += (u32)w;
                    if (r->tls_sent >= r->req_len) {
                        kmemset(&r->d, 0, sizeof(r->d));
                        r->d.rec_mode = true;
                        r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
                        r->d.sink = r->sink; r->d.ctx = r->sink_ctx; r->d.req_host = r->host; r->d.req_path = r->req_path;
                        r->d.cap_buf = r->cap_buf; r->d.cap_cap = r->cap_buf ? CACHE_ENTRY_CAP : 0; r->d.cap_len = 0; r->d.cap_over = false;
                        http_consumed = 0;
                        r->phase = ANET_PHASE_DRAIN;
                    }
                }
            }
        } else if (r->mp) {
            /* o186: streamed multipart body. Headers go out once
               (stage 0); the body streams in <=1400-byte chunks
               (stage 1), each ACK-awaited with one retransmit.
               Chunks are pre-filled in Part A; this step only sends
               what is already staged. */
            if (r->mp_send_stage == 0) {
                if (!r->req_sent) {
                    char req[8192];
                    u32 rn = anet_build_req(r, req, sizeof(req));
                    r->req_len = rn; r->req_seq = tc.snd_nxt;
                    tcp_send(TF_PSH | TF_ACK, (const u8 *)req, rn);
                    r->req_sent = true;
                    r->mp_send_stage = 1; r->mp_sent = 0;
                    r->mp_chunk_out = false; r->mp_scratch_len = 0;
                }
            } else if (r->mp_send_stage == 1) {
                for (int it = 0; it < 16; it++) {
                    net_poll();
                    if (r->mp_chunk_out) {
                        if (!seq_before(tc.snd_una, r->mp_chunk_seq + r->mp_chunk_len) || tc.fin_got) {
                            r->mp_sent += r->mp_chunk_len;
                            r->mp_chunk_out = false; r->mp_scratch_len = 0; r->mp_chunk_resent = false;
                            continue;
                        }
                        if (tc.rst_got) { tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return; }
                        if (sched_ticks_count() >= r->mp_chunk_dl) {
                            if (!r->mp_chunk_resent) {
                                tc.snd_nxt = r->mp_chunk_seq;
                                tcp_send(TF_PSH | TF_ACK, r->mp_scratch, r->mp_chunk_len);
                                r->mp_chunk_resent = true;
                                r->mp_chunk_dl = sched_ticks_count() + 200;
                                continue;
                            }
                            tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return;
                        }
                        break;
                    }
                    if (r->mp_sent >= r->mp_total) {
                        kmemset(&r->d, 0, sizeof(r->d));
                        r->d.rec_mode = true;
                        r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
                        r->d.sink = r->sink; r->d.ctx = r->sink_ctx; r->d.req_host = r->host; r->d.req_path = r->req_path;
                        r->d.cap_buf = r->cap_buf; r->d.cap_cap = r->cap_buf ? CACHE_ENTRY_CAP : 0; r->d.cap_len = 0; r->d.cap_over = false;
                        http_consumed = 0;
                        r->phase = ANET_PHASE_DRAIN;
                        r->mp_send_stage = 2;
                        break;
                    }
                    if (r->mp_scratch_len == 0) break;  /* Part A fills next beat */
                    r->mp_chunk_seq = tc.snd_nxt;
                    tcp_send(TF_PSH | TF_ACK, r->mp_scratch, r->mp_scratch_len);
                    r->mp_chunk_len = r->mp_scratch_len;
                    r->mp_chunk_dl = sched_ticks_count() + 200;
                    r->mp_chunk_out = true; r->mp_chunk_resent = false;
                }
            }
        } else if (!r->req_sent) {
            char req[8192];
            u32 rn = anet_build_req(r, req, sizeof(req));
            r->req_len = rn; r->req_seq = tc.snd_nxt;
            tcp_send(TF_PSH | TF_ACK, (const u8 *)req, rn);
            r->req_sent = true; r->send_dl = now + 200;
        } else if (!seq_before(tc.snd_una, r->req_seq + r->req_len) || tc.fin_got) {
            kmemset(&r->d, 0, sizeof(r->d));
            r->d.rec_mode = true;
            r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
            r->d.sink = r->sink; r->d.ctx = r->sink_ctx; r->d.req_host = r->host; r->d.req_path = r->req_path;
            r->d.cap_buf = r->cap_buf; r->d.cap_cap = r->cap_buf ? CACHE_ENTRY_CAP : 0; r->d.cap_len = 0; r->d.cap_over = false;
            http_consumed = 0;
            r->phase = ANET_PHASE_DRAIN;
        } else if (now >= r->send_dl && !r->resend_done) {
            char req[8192];
            u32 rn = anet_build_req(r, req, sizeof(req));
            /* resend the freshly built request (the Cookie header may
               have grown since the first send); update the tracked
               length so the ACK check matches what is on the wire. */
            r->req_len = rn;
            tc.snd_nxt = r->req_seq; tcp_send(TF_PSH | TF_ACK, (const u8 *)req, rn);
            r->resend_done = true;
            kmemset(&r->d, 0, sizeof(r->d));
            r->d.rec_mode = true;
            r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
            r->d.sink = r->sink; r->d.ctx = r->sink_ctx; r->d.req_host = r->host; r->d.req_path = r->req_path;
            r->d.cap_buf = r->cap_buf; r->d.cap_cap = r->cap_buf ? CACHE_ENTRY_CAP : 0; r->d.cap_len = 0; r->d.cap_over = false;
            http_consumed = 0;
            r->phase = ANET_PHASE_DRAIN;
        }
        tc_cur = sv;
    } else if (r->phase == ANET_PHASE_DRAIN) {
        int sv = tc_cur; tc_cur = r->slot;
        if (r->is_tls) {
            /* o214: TLS drain — decrypt into the stage slot, drain
               plaintext from it; window ACKs go on the real slot.
               The stage slot is never fed to net_poll (no ports),
               so only this loop touches its rxbuf. */
            tconn_t *stg = &tc_slots[r->stage_slot];
            for (int it = 0; it < 8; it++) {
                net_poll();
                if (stg->rxlen < sizeof(stg->rxbuf)) {
                    u8 tmp[4096];
                    int dn = tls_sess_read(r->tls_idx, tmp, sizeof(tmp));
                    if (dn < 0) r->tls_eof = true;
                    else if (dn > 0) {
                        u32 room = (u32)sizeof(stg->rxbuf) - stg->rxlen;
                        u32 put = (u32)dn < room ? (u32)dn : room;
                        for (u32 i = 0; i < put; i++) stg->rxbuf[stg->rxlen + i] = tmp[i];
                        stg->rxlen += put;
                        r->last_data_tick = now;
                    }
                }
                int sv2 = tc_cur; tc_cur = r->stage_slot;
                u64 cb = http_consumed;
                http_drain(&r->d);
                u64 ca = http_consumed;
                tc_cur = sv2;
                if (ca != cb) { int sv3 = tc_cur; tc_cur = r->slot; tcp_send(TF_ACK, 0, 0); tc_cur = sv3; }
                if (r->d.headers_done && !r->headers_done) {
                    r->headers_done = true; r->status = r->d.rec_status;
                    anet_copy(r->location, r->d.rec_location, sizeof(r->location));
                    anet_on_headers_locked(r);
                }
                r->delivered = r->d.delivered;
                if (ca == cb && stg->rxlen == 0) break;
            }
        } else for (int it = 0; it < 8; it++) {
            net_poll();
            u64 cb = http_consumed;
            http_drain(&r->d);
            u64 ca = http_consumed;
            if (ca != cb) tcp_send(TF_ACK, 0, 0);
            if (r->d.headers_done && !r->headers_done) {
                r->headers_done = true; r->status = r->d.rec_status;
                anet_copy(r->location, r->d.rec_location, sizeof(r->location));
                /* o183: 304 on a revalidation — serve the stored body, report 200 */
                anet_on_headers_locked(r);
            }
            r->delivered = r->d.delivered;
            if (ca == cb) break;
        }
        /* o214: TLS progress is measured in plaintext (stage slot
           backlog), not encrypted bytes; stream (SSE) disables
           the stall/deadline caps — the server holds the stream. */
        u64 cur = r->is_tls ? (r->delivered + tc_slots[r->stage_slot].rxlen) : (r->delivered + tcp_rxlen);
        if (cur != r->last_len) { r->last_len = cur; r->last_data_tick = now;
            /* big-response: mirror the o187 sync-path rule -- while the
               body keeps arriving, push the 120 s overall deadline out;
               the 600-tick stall rule below stays the liveness detector.
               Without this, any async body whose transfer exceeds 120 s
               of guest time (16 MiB at TCG drain rates) died mid-body at
               the fixed deadline despite healthy progress. */
            r->deadline = now + 12000; }
        bool fin = tc.fin_got || tc.rst_got || r->tls_eof;
        bool stall = !r->stream && (cur > 0 && now - r->last_data_tick > 600);
        bool timeout = !r->stream && (now >= r->deadline);
        bool complete = http_drain_complete(&r->d);   /* o207: response done, no FIN wait */
        tc_cur = sv;
        if (r->d.bad) {
            anet_fail_locked(r);
        } else if (complete || fin || stall || timeout) {
            /* o209: close-delimited bodies end here; decode now so the
               result/cache predicates see decoded bytes. A failed
               inflate sets d->bad, so ok below goes false. */
            gz_maybe_finish(&r->d, true);
            /* final flush already drained above; sync result predicate */
            bool ok = r->d.headers_done && (!r->d.has_content_len || r->d.chunked || r->d.delivered == r->d.content_len);
            if (r->cache_304) ok = true;   /* o183: body came from the cache */
            if (ok && r->cache_ok && !r->cache_304 && r->d.rec_status == 200 && !r->d.rec_no_store && !r->d.rec_set_cookie && !r->d.cap_over && r->cap_buf && r->d.cap_len == ((r->d.gz_enc && !r->d.gz_bad) ? r->d.gz_decoded : (u32)r->d.delivered) && r->d.cap_len <= CACHE_ENTRY_CAP) {
                char vk[256]; bool vs = false;
                cache_vary_key(r->vary_hdrs, r->d.rec_vary, vk, sizeof(vk), &vs);
                cache_store(r->url, r->cap_buf, r->d.cap_len, r->d.rec_etag, r->d.rec_lastmod, r->d.rec_charset, r->d.rec_maxage, r->d.rec_has_maxage, r->d.rec_no_cache, r->d.rec_vary, vk);
            }
            if (ok) anet_finish_locked(r, 1, (long)((r->d.gz_enc && !r->d.gz_bad) ? r->d.gz_decoded : (u32)r->d.delivered));
            else anet_fail_locked(r);
        }
    }
    net_rx_unlock();
    __sync_lock_release(&net_busy);
    /* o181: flush cookies stored by this beat's drain (disk I/O:
       outside both locks, dirty-only). */
    cookie_flush_if_dirty();
    hsts_flush_if_dirty();   /* o213: same flush point as the cookie jar */
}

/* ---------------- o184: WebSocket ws:// engine ----------------
 * Long-lived frame streams on raw TCP slots (never slot 0, never the
 * page-load path). Pump runs from browser_tick (beat thread) after
 * net_async_pump; events are queued here and settled by jsdom_pump.
 *
 * Lock discipline (o179 option B): the pump's locked section (Part B)
 * never sleeps and never does heap work (freed buffers go to the
 * trash list, drained after unlock). Frame parsing (Part C) runs
 * after unlock on private per-record buffers. The pump holds js_lock
 * during Parts B+C, so close_all/abort/finalizer (all js_lock-held)
 * cannot race it; Part A (DNS) stays outside js_lock and only writes
 * resolved/dns_fail under net_rx_lock with a re-check. evq is
 * beat-thread-only: pushed by Part C, drained by jsdom_pump.
 * wss:// is o188's range; this engine is ws:// (cleartext) only.
 * (sha1.h / b64.h / wsframe.h includes and the js_lock externs live
 * with net.c's other includes at the top of the file.)
 */

#define WS_OUT_INIT 4096u
#define WS_OUT_CAP 262144u  /* o217: 200 KiB binary send fits (was 128 KiB) */
#define WS_RXB_CAP 4096u
#define WS_HS_CAP 2048u
#define WS_EVQ_N 8

#define WS_ST_RESOLVE 1
#define WS_ST_CONNECT 2
#define WS_ST_HS_SEND 3
#define WS_ST_HS_READ 4
#define WS_ST_OPEN 5
#define WS_ST_CLOSING 6
#define WS_ST_TLS_HS 7  /* o188: TLS handshake (wss:// only) */

typedef struct {
    int type;      /* WS_EV_* */
    int opcode;    /* message opcode (1 text / 2 binary) */
    u8 *data; u32 len;
    int code;      /* close code */
    char reason[64];
} ws_ev_t;

typedef struct {
    bool used;
    int tag;
    char url[512];
    char host[96];
    char path[512];
    u16 port;
    u32 dst_ip;
    bool resolved;
    bool dns_fail;
    int slot;
    bool is_tls;   /* o188: wss:// (TLS over the slot) */
    int tls_idx;   /* o188: tls_sess pool index, -1 when cleartext */
    int phase;
    int attempt; u64 attempt_dl;
    u64 deadline; u64 last_data_tick;
    u32 iss;
    /* o217: subprotocol + permessage-deflate negotiation state. */
    char proto[128];   /* offered subprotocols (comma-joined, as sent) */
    char sel_proto[64]; /* selected by the server ("" = none selected) */
    bool deflate;      /* server selected permessage-deflate */
    bool deflate_noctx; /* server_no_context_takeover in the 101 */
    bool msg_rsv1;     /* RSV1 on the first frame of the message in flight */
    bool msg_deflated; /* current message is deflate-compressed */
    u8 def_win[32768]; /* permessage-deflate sliding window (context takeover) */
    u32 def_win_len;   /* valid bytes in def_win (<= 32768) */
    char key[32];      /* base64 of 16 random bytes */
    char accept[32];   /* expected Sec-WebSocket-Accept */
    char hs_buf[WS_HS_CAP]; u32 hs_len;
    u8 rxb[WS_RXB_CAP]; u32 rxb_len;
    bool frag; u8 frag_op;
    u8 *msg_buf; u32 msg_len; u32 msg_cap;
    ws_hdr_t hdr; bool hdr_have; u32 pay_got;
    u8 *out_buf; u32 out_len; u32 out_sent; u32 out_cap;
    bool peer_close; bool want_close; bool close_sent;
    u64 close_dl;
    int close_code;
    ws_ev_t evq[WS_EVQ_N]; int ev_head, ev_tail;
} ws_rec_t;

static ws_rec_t ws_tab[WS_MAX];
static u32 ws_magic;
#define WS_MAGIC 0x57534F43u  /* "WSOC" */
static u32 ws_rand_state;
static void *ws_trash[32];
static int ws_trash_n;

static void ws_ensure(void) {
    if (ws_magic == WS_MAGIC) return;
    kmemset(ws_tab, 0, sizeof(ws_tab));
    for (int i = 0; i < WS_MAX; i++) { ws_tab[i].slot = -1; ws_tab[i].tls_idx = -1; }
    ws_trash_n = 0;
    if (!ws_rand_state) ws_rand_state = (u32)sched_ticks_count() ^ 0x9E3779B9u;
    ws_magic = WS_MAGIC;
}

static u32 ws_rand32(void) {
    u32 x = ws_rand_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    ws_rand_state = x ? x : 0x9E3779B9u;
    return ws_rand_state;
}

static void ws_copy(char *dst, const char *src, u32 cap) {
    u32 i = 0;
    if (!src) { if (cap) dst[0] = 0; return; }
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static u32 ws_put(char *dst, u32 cap, const char *src) {
    u32 i = 0;
    if (!src) return 0;
    while (src[i] && i < cap) { dst[i] = src[i]; i++; }
    return i;
}

static void ws_trash_add(void *p) {
    if (p && ws_trash_n < 32) ws_trash[ws_trash_n++] = p;
}

static void ws_trash_drain(void) {
    for (int i = 0; i < ws_trash_n; i++) if (ws_trash[i]) kfree(ws_trash[i]);
    ws_trash_n = 0;
}

/* Push an event; data ownership moves into the queue (caller must not
   free it). When the queue is full the event is dropped (a message
   payload is trash-listed, not leaked). Beat-thread-only. */
static void ws_ev_push(ws_rec_t *r, int type, int opcode, u8 *data, u32 len, int code, const char *reason) {
    int nxt = (r->ev_tail + 1) % WS_EVQ_N;
    if (nxt == r->ev_head) {
        if (data) ws_trash_add(data);
        return;
    }
    ws_ev_t *e = &r->evq[r->ev_tail];
    e->type = type; e->opcode = opcode; e->data = data; e->len = len; e->code = code;
    if (reason) ws_copy(e->reason, reason, sizeof(e->reason)); else e->reason[0] = 0;
    r->ev_tail = nxt;
}

/* Caller holds net_rx_lock. FIN best-effort, then the slot is zeroed.
 * o188: for a wss:// record the TLS close_notify goes first (the
 * session is released here too), then the TCP FIN. */
static void ws_teardown_locked(ws_rec_t *r) {
    if (r->tls_idx >= 0) {
        tls_sess_close(r->tls_idx);
        tls_sess_free(r->tls_idx);
        r->tls_idx = -1;
    }
    if (r->slot < 0) return;
    int sv = tc_cur; tc_cur = r->slot;
    if (tc.active && tc.state == 2 && !tc.rst_got) tcp_send(TF_FIN | TF_ACK, 0, 0);
    tc_cur = sv;
    kmemset(&tc_slots[r->slot], 0, sizeof(tconn_t));
    r->slot = -1;
}

/* Caller holds net_rx_lock. Failure path: error + close events, slot
   teardown, heap buffers to the trash list (freed after unlock). */
static void ws_fail_locked(ws_rec_t *r, int code, const char *reason) {
    ws_ev_push(r, WS_EV_ERR, 0, 0, 0, 0, reason);
    ws_ev_push(r, WS_EV_CLOSE, 0, 0, 0, code, 0);
    serial_text("[WS] fail tag="); serial_hex32((u32)r->tag);
    serial_text(" code="); serial_hex32((u32)code);
    serial_text(" "); serial_text(reason ? reason : "?"); serial_text("\r\n");
    ws_teardown_locked(r);
    if (r->msg_buf) { ws_trash_add(r->msg_buf); r->msg_buf = 0; }
    if (r->out_buf) { ws_trash_add(r->out_buf); r->out_buf = 0; }
    r->msg_len = 0; r->msg_cap = 0; r->out_len = 0; r->out_sent = 0; r->out_cap = 0;
    r->rxb_len = 0; r->hs_len = 0; r->frag = false; r->hdr_have = false; r->pay_got = 0;
    r->used = false;
}

/* Consume n bytes from a slot's rxbuf (front memmove). Unlike
   rx_consume it does NOT touch http_consumed (anet's window
   accounting belongs to the HTTP engine, not to WS). Caller holds
   net_rx_lock. */
static void ws_consume_slot(int slot, u32 n) {
    tconn_t *c = &tc_slots[slot];
    if (n > c->rxlen) n = c->rxlen;
    for (u32 i = n; i < c->rxlen; i++) c->rxbuf[i - n] = c->rxbuf[i];
    c->rxlen -= n;
}

static void ws_rxb_consume(ws_rec_t *r, u32 n) {
    if (n > r->rxb_len) n = r->rxb_len;
    for (u32 i = n; i < r->rxb_len; i++) r->rxb[i - n] = r->rxb[i];
    r->rxb_len -= n;
}

static void ws_make_key(char out[32]) {
    u8 raw[16];
    for (int i = 0; i < 16; i += 4) {
        u32 v = ws_rand32();
        raw[i] = (u8)(v >> 24); raw[i + 1] = (u8)(v >> 16);
        raw[i + 2] = (u8)(v >> 8); raw[i + 3] = (u8)v;
    }
    (void)b64_encode(raw, 16, out, 32);
}

static void ws_expected_accept(const char *key, char out[32]) {
    char tmp[64];
    u32 n = 0;
    while (key[n] && n < 28) { tmp[n] = key[n]; n++; }
    const char *g = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    u32 gi = 0;
    while (g[gi] && n < sizeof(tmp) - 1) tmp[n++] = g[gi++];
    tmp[n] = 0;
    sha1_ctx c; u8 dig[20];
    sha1_init(&c); sha1_update(&c, tmp, n); sha1_final(&c, dig);
    (void)b64_encode(dig, 20, out, 32);
}

static int ws_parse_url(const char *url, char *host, u32 host_cap, char *path, u32 path_cap, u16 *port_out, bool *is_tls_out) {
    if (!url || url[0] != 'w' || url[1] != 's') return -1;
    bool tls = false;
    const char *p;
    if (url[2] == 's' && url[3] == ':' && url[4] == '/' && url[5] == '/') { tls = true; p = url + 6; }
    else if (url[2] == ':' && url[3] == '/' && url[4] == '/') { p = url + 5; }
    else return -1;
    u32 hi = 0;
    while (*p && *p != ':' && *p != '/' && hi + 1 < host_cap) host[hi++] = *p++;
    host[hi] = 0;
    if (!hi) return -1;
    u16 port = tls ? 443 : 80;
    if (*p == ':') {
        p++;
        u32 v = 0; bool any = false;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (u32)(*p - '0'); any = true; p++; if (v > 65535) return -1; }
        if (!any) return -1;
        port = (u16)v;
    }
    if (*p == '/') ws_copy(path, p, path_cap);
    else if (*p == 0) ws_copy(path, "/", path_cap);
    else return -1;
    *port_out = port;
    if (is_tls_out) *is_tls_out = tls;
    return 0;
}

/* Build the handshake request. Same shape as anet_build_req (GET,
   Host, Cookie from the jar, User-Agent) plus the WS upgrade pair. */
static u32 ws_build_hs(ws_rec_t *r, char *req, u32 cap) {
    u32 n = 0;
    n += ws_put(req + n, cap - n, "GET ");
    n += ws_put(req + n, cap - n, r->path);
    n += ws_put(req + n, cap - n, " HTTP/1.1\r\nHost: ");
    n += ws_put(req + n, cap - n, r->host);
    if (r->port != (r->is_tls ? 443 : 80)) {
        char pb[8]; int pi = 0;
        pb[pi++] = ':';
        char t[8]; int tn = 0; u32 v = r->port;
        if (!v) t[tn++] = '0';
        while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
        while (tn) pb[pi++] = t[--tn];
        pb[pi] = 0;
        n += ws_put(req + n, cap - n, pb);
    }
    /* o189: Origin: the page origin (scheme://host[:port] of the
       current page), per RFC 6455. No page loaded -> no Origin. */
    { const char *cu = browser_cur_url_host();
      const char *sep = 0;
      for (u32 i = 0; cu[i] && cu[i + 1] && cu[i + 2]; i++)
          if (cu[i] == ':' && cu[i + 1] == '/' && cu[i + 2] == '/') { sep = cu + i; break; }
      if (sep) {
          char org[256]; u32 hi = (u32)(sep - cu) + 3;
          while (cu[hi] && cu[hi] != '/' && cu[hi] != '?' && cu[hi] != '#') hi++;
          u32 len = hi;
          if (len >= sizeof(org)) len = sizeof(org) - 1;
          for (u32 i = 0; i < len; i++) org[i] = cu[i];
          org[len] = 0;
          n += ws_put(req + n, cap - n, "\r\nOrigin: ");
          n += ws_put(req + n, cap - n, org);
      }
    }
    n += ws_put(req + n, cap - n, "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ");
    n += ws_put(req + n, cap - n, r->key);
    n += ws_put(req + n, cap - n, "\r\nSec-WebSocket-Version: 13\r\n");
    /* o217: subprotocol offer (only when the page asked for one) and
       permessage-deflate offer (always; the server selects it or not).
       Context-takeover policy: both no_context_takeover flags are
       offered; we never compress outbound frames, so the client-side
       flag is moot, and inbound decompression honors the server-side
       flag (window kept across messages unless the server agrees to
       server_no_context_takeover). */
    /* o217-fix: the Version put above already ends with \r\n, so
       these lines must NOT start with \r\n -- that produced a blank
       line, the server stopped parsing headers there, and the rest of
       the request was read back as frames ("Se" -> op=3/len=101). */
    if (r->proto[0]) {
        n += ws_put(req + n, cap - n, "Sec-WebSocket-Protocol: ");
        n += ws_put(req + n, cap - n, r->proto);
        n += ws_put(req + n, cap - n, "\r\n");
    }
    n += ws_put(req + n, cap - n, "Sec-WebSocket-Extensions: permessage-deflate; client_no_context_takeover; server_no_context_takeover\r\n");
    { char ck[NET_REQ_COOKIE_CAP]; char sh[96]; ck_site_host(sh, sizeof(sh));
      u32 cl = net_cookie_header(r->host, r->path, r->is_tls, sh, "GET", false, ck, sizeof(ck));
      /* o189: ck already starts with "Cookie: " (net_cookie_header);
         the extra prefix here used to double it. */
      if (cl) { n += ws_put(req + n, cap - n, ck); n += ws_put(req + n, cap - n, "\r\n"); } }
    n += ws_put(req + n, cap - n, "User-Agent: AlexOS/6.9\r\n\r\n");
    if (n < cap) req[n] = 0; else req[cap - 1] = 0;
    return n;
}

static int ws_find_hdr_end(const u8 *b, u32 n) {
    for (u32 i = 0; i + 3 < n; i++)
        if (b[i] == '\r' && b[i + 1] == '\n' && b[i + 2] == '\r' && b[i + 3] == '\n') return (int)i;
    return -1;
}

/* Find a response header by name (case-insensitive) in r->hs_buf.
   Returns the trimmed value span [vs, ve), or false when absent.
   Length-bounded: hs_buf is not NUL-terminated. */
static bool ws_hs_hdr(const ws_rec_t *r, const char *name, u32 *vs, u32 *ve) {
    u32 n = r->hs_len; const char *b = r->hs_buf;
    u32 nl = 0; while (name[nl]) nl++;
    for (u32 i = 0; i + nl + 1 <= n; i++) {
        if (i != 0 && b[i - 1] != '\n') continue;  /* must start a line */
        bool m = true;
        for (u32 j = 0; j < nl; j++) {
            char c1 = b[i + j], c2 = name[j];
            if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
            if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
            if (c1 != c2) { m = false; break; }
        }
        if (!m) continue;
        if (b[i + nl] != ':') continue;
        u32 v = i + nl + 1;
        while (v < n && (b[v] == ' ' || b[v] == '\t')) v++;
        u32 e = v;
        while (e < n && b[e] != '\r' && b[e] != '\n') e++;
        while (e > v && (b[e - 1] == ' ' || b[e - 1] == '\t')) e--;
        *vs = v; *ve = e;
        return true;
    }
    return false;
}

/* Case-insensitive token compare over a length-bounded span. */
static bool ws_tok_eq(const char *b, u32 blen, const char *t) {
    u32 tl = 0; while (t[tl]) tl++;
    if (blen != tl) return false;
    for (u32 i = 0; i < blen; i++) {
        char c1 = b[i], c2 = t[i];
        if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
        if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
        if (c1 != c2) return false;
    }
    return true;
}

/* Validate the handshake response in r->hs_buf: status 101 plus a
   Sec-WebSocket-Accept that matches the expected value exactly. */
static bool ws_check_hs(ws_rec_t *r) {
    const char *b = r->hs_buf; u32 n = r->hs_len;
    if (n < 12) return false;
    if (b[0] != 'H' || b[1] != 'T' || b[2] != 'T' || b[3] != 'P' || b[4] != '/') return false;
    if (b[8] != ' ' || b[9] != '1' || b[10] != '0' || b[11] != '1') return false;
    const char *want = "Sec-WebSocket-Accept:";
    u32 wlen = 21;
    for (u32 i = 0; i + wlen <= n; i++) {
        bool match = true;
        for (u32 j = 0; j < wlen; j++) {
            char c1 = b[i + j], c2 = want[j];
            if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
            if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
            if (c1 != c2) { match = false; break; }
        }
        if (!match) continue;
        u32 v = i + wlen;
        while (v < n && (b[v] == ' ' || b[v] == '\t')) v++;
        u32 alen = 0; while (r->accept[alen]) alen++;
        if (v + alen > n) return false;
        for (u32 j = 0; j < alen; j++) if (b[v + j] != r->accept[j]) return false;
        char e = b[v + alen];
        if (e != '\r' && e != '\n' && e != ' ' && e != '\t') return false;
        /* o217: subprotocol + extension negotiation (RFC 6455 §4.1,
           RFC 7692 §9). The server must only select what the client
           offered; anything else fails the connection. */
        {
            u32 vs, ve;
            /* Sec-WebSocket-Protocol: at most one token, must be in the offer. */
            if (ws_hs_hdr(r, "Sec-WebSocket-Protocol", &vs, &ve)) {
                if (!r->proto[0]) return false;  /* selected but nothing offered */
                u32 vl = ve - vs;
                for (u32 i = 0; i < vl; i++) if (b[vs + i] == ',') return false;
                bool found = false;
                const char *pp = r->proto;
                while (*pp) {
                    while (*pp == ' ' || *pp == ',') pp++;
                    if (!*pp) break;
                    const char *st = pp;
                    while (*pp && *pp != ',') pp++;
                    u32 tl = (u32)(pp - st);
                    while (tl && st[tl - 1] == ' ') tl--;
                    if (tl == vl) {
                        bool eq = true;
                        for (u32 i = 0; i < tl; i++) if (st[i] != b[vs + i]) { eq = false; break; }
                        if (eq) { found = true; break; }
                    }
                }
                if (!found) return false;
                u32 cl = vl < sizeof(r->sel_proto) - 1 ? vl : sizeof(r->sel_proto) - 1;
                for (u32 i = 0; i < cl; i++) r->sel_proto[i] = b[vs + i];
                r->sel_proto[cl] = 0;
            } else {
                r->sel_proto[0] = 0;  /* server selected none: legal */
            }
            /* Sec-WebSocket-Extensions: only permessage-deflate as offered. */
            r->deflate = false; r->deflate_noctx = false;
            if (ws_hs_hdr(r, "Sec-WebSocket-Extensions", &vs, &ve)) {
                u32 pos = vs;
                while (pos < ve) {
                    while (pos < ve && (b[pos] == ' ' || b[pos] == '\t')) pos++;
                    if (pos >= ve) break;
                    u32 es = pos;
                    while (pos < ve && b[pos] != ',') pos++;
                    u32 ee = pos;
                    while (ee > es && (b[ee - 1] == ' ' || b[ee - 1] == '\t')) ee--;
                    u32 ns = es, ne = es;
                    while (ne < ee && b[ne] != ';') ne++;
                    u32 nl = ne - ns;
                    while (nl && b[ns + nl - 1] == ' ') nl--;
                    if (!ws_tok_eq(b + ns, nl, "permessage-deflate")) return false;
                    bool s_noctx = false;
                    u32 q = ne;
                    while (q < ee) {
                        while (q < ee && (b[q] == ';' || b[q] == ' ' || b[q] == '\t')) q++;
                        if (q >= ee) break;
                        u32 ps = q;
                        while (q < ee && b[q] != ';') q++;
                        u32 pe = q;
                        while (pe > ps && (b[pe - 1] == ' ' || b[pe - 1] == '\t')) pe--;
                        bool has_eq = false;
                        for (u32 i = ps; i < pe; i++) if (b[i] == '=') has_eq = true;
                        if (has_eq) return false;  /* no parameter with '=' was offered */
                        if (ws_tok_eq(b + ps, pe - ps, "server_no_context_takeover")) s_noctx = true;
                        else if (ws_tok_eq(b + ps, pe - ps, "client_no_context_takeover")) { /* moot: we never compress outbound */ }
                        else return false;  /* un-offered parameter */
                    }
                    r->deflate = true; r->deflate_noctx = s_noctx;
                    if (pos < ve && b[pos] == ',') pos++;
                }
            }
        }
        return true;
    }
    return false;
}

static bool ws_msg_grow(ws_rec_t *r, u32 need) {
    if (need <= r->msg_cap) return true;
    u32 nc = r->msg_cap ? r->msg_cap : 4096;
    while (nc < need) nc *= 2;
    if (nc > WS_MSG_CAP) nc = WS_MSG_CAP;
    if (nc < need) return false;
    u8 *nb = (u8 *)kmalloc(nc);
    if (!nb) return false;
    if (r->msg_buf && r->msg_len) kmemcpy(nb, r->msg_buf, r->msg_len);
    if (r->msg_buf) kfree(r->msg_buf);
    r->msg_buf = nb; r->msg_cap = nc;
    return true;
}

/* Append bytes to the record's out queue. Growth kmalloc happens
   outside the lock; the pointer swap and length update happen under
   net_rx_lock (re-validated: a racing append may have grown the
   buffer meanwhile, in which case we retry). Called from JS send
   (js_lock held) and from Part C (beat thread). */
static bool ws_out_append(ws_rec_t *r, const u8 *data, u32 len) {
    if (!data || len == 0) return true;
    for (int attempt = 0; attempt < 4; attempt++) {
        u8 *nb = 0; u32 ncap = 0;
        u32 olen = r->out_len, ocap = r->out_cap;  /* racy snapshot */
        if (olen + len > ocap) {
            ncap = ocap ? ocap : WS_OUT_INIT;
            while (ncap < olen + len) ncap *= 2;
            if (ncap > WS_OUT_CAP) return false;
            nb = (u8 *)kmalloc(ncap);
            if (!nb) return false;
        }
        net_rx_lock();
        if (!r->used || !r->out_buf) { net_rx_unlock(); if (nb) kfree(nb); return false; }
        if (nb) {
            if (r->out_len + len > ncap) { net_rx_unlock(); kfree(nb); continue; }
            kmemcpy(nb, r->out_buf, r->out_len);
            u8 *old = r->out_buf;
            r->out_buf = nb; r->out_cap = ncap;
            kmemcpy(r->out_buf + r->out_len, data, len);
            r->out_len += len;
            net_rx_unlock();
            kfree(old);
            return true;
        }
        kmemcpy(r->out_buf + r->out_len, data, len);
        r->out_len += len;
        net_rx_unlock();
        return true;
    }
    return false;
}

/* Build one masked client frame and queue it. The mask key is fresh
   random bytes per frame (RFC 6455 §5.3). */
static bool ws_send_frame(ws_rec_t *r, int opcode, bool fin, const u8 *payload, u32 len) {
    u32 mk = ws_rand32();
    u8 kb[4];
    kb[0] = (u8)(mk >> 24); kb[1] = (u8)(mk >> 16); kb[2] = (u8)(mk >> 8); kb[3] = (u8)mk;
    u8 hdr[14];
    u32 hlen = ws_build_hdr(hdr, sizeof(hdr), fin, (u8)opcode, len, kb);
    if (!hlen) return false;
    u8 *tmp = (u8 *)kmalloc(hlen + len);
    if (!tmp) return false;
    kmemcpy(tmp, hdr, hlen);
    if (len) { kmemcpy(tmp + hlen, payload, len); ws_apply_mask(tmp + hlen, len, kb); }
    bool ok = ws_out_append(r, tmp, hlen + len);
    kfree(tmp);
    return ok;
}

/* Part C: parse frames out of r->rxb (private buffer, no net locks
   held; js_lock is held by the pump). Data-frame payloads stream
   into msg_buf as they arrive; control frames are only handled
   whole. On protocol error the record is failed (1002/1009). */
static void ws_parse_frames(ws_rec_t *r) {
    for (;;) {
        if (!r->hdr_have) {
            if (r->rxb_len < 2) return;
            ws_hdr_t h;
            int hl = ws_parse_hdr(r->rxb, r->rxb_len, &h);
            if (hl == 0) return;
            if (hl < 0) { net_rx_lock(); ws_fail_locked(r, 1002, "frame"); net_rx_unlock(); return; }
            if (h.masked) { net_rx_lock(); ws_fail_locked(r, 1002, "masked"); net_rx_unlock(); return; }
            if (h.op == 0x1 || h.op == 0x2) {
                if (h.len > WS_MSG_CAP) { net_rx_lock(); ws_fail_locked(r, 1009, "big"); net_rx_unlock(); return; }
                if (r->frag) { net_rx_lock(); ws_fail_locked(r, 1002, "frag"); net_rx_unlock(); return; }
                /* o217: RSV1 marks a compressed first frame (RFC 7692).
                   Legal only when permessage-deflate was negotiated. */
                if (h.rsv1 && !r->deflate) { net_rx_lock(); ws_fail_locked(r, 1002, "rsv1"); net_rx_unlock(); return; }
                if (!h.fin) { r->frag = true; r->frag_op = h.op; }
                r->msg_rsv1 = h.rsv1; r->msg_deflated = h.rsv1;
            } else if (h.op == 0x0) {
                if (!r->frag) { net_rx_lock(); ws_fail_locked(r, 1002, "cont"); net_rx_unlock(); return; }
                if (h.rsv1) { net_rx_lock(); ws_fail_locked(r, 1002, "rsv1cont"); net_rx_unlock(); return; }
            } else if (h.op == 0x8 || h.op == 0x9 || h.op == 0xA) {
                if (h.rsv1) { net_rx_lock(); ws_fail_locked(r, 1002, "rsv1ctl"); net_rx_unlock(); return; }
                if (h.len > 125) { net_rx_lock(); ws_fail_locked(r, 1002, "ctrl"); net_rx_unlock(); return; }
                if ((u32)hl + (u32)h.len > r->rxb_len) return;  /* wait for the whole control frame */
            } else {
                net_rx_lock(); ws_fail_locked(r, 1002, "opcode"); net_rx_unlock(); return;
            }
            r->hdr = h; r->hdr_have = true; r->pay_got = 0;
            ws_rxb_consume(r, (u32)hl);
        }
        ws_hdr_t *h = &r->hdr;
        if (h->op == 0x1 || h->op == 0x2 || h->op == 0x0) {
            u32 want = (u32)(h->len - r->pay_got);
            u32 n = r->rxb_len < want ? r->rxb_len : want;
            if (n) {
                if (r->msg_len + n > WS_MSG_CAP) { net_rx_lock(); ws_fail_locked(r, 1009, "big"); net_rx_unlock(); return; }
                if (!ws_msg_grow(r, r->msg_len + n)) { net_rx_lock(); ws_fail_locked(r, 1006, "oom"); net_rx_unlock(); return; }
                kmemcpy(r->msg_buf + r->msg_len, r->rxb, n);
                r->msg_len += n; r->pay_got += n;
                ws_rxb_consume(r, n);
            }
            if (r->pay_got < h->len) return;  /* wait for the rest */
            r->hdr_have = false;
            if (h->fin) {
                int op = r->frag ? r->frag_op : h->op;
                r->frag = false;
                u8 *payload = r->msg_buf; u32 plen = r->msg_len;
                r->msg_buf = 0; r->msg_len = 0; r->msg_cap = 0;
                /* o217: permessage-deflate -- the reassembled payload is
                   one raw DEFLATE stream with the 00 00 FF FF tail
                   stripped by the sender (RFC 7692 §6.1). Re-append the
                   tail and inflate whole-buffer (o209). With context
                   takeover the previous 32 KiB of output seeds the
                   window via img_raw_inflate_seed. */
                if (r->msg_deflated) {
                    u32 seed = r->deflate_noctx ? 0 : r->def_win_len;
                    u8 *cbuf = (u8 *)kmalloc(plen + 9);
                    u8 *obuf = (u8 *)kmalloc(WS_MSG_CAP + 32768u);
                    bool ok = false; u32 outn = 0;
                    if (cbuf && obuf) {
                        if (plen) kmemcpy(cbuf, payload, plen);
                        /* o217-fix: re-append the RFC 7692 sync tail
                           (00 00 FF FF) AND a final empty stored block
                           (01 00 00 FF FF). A sync-flushed stream ends
                           with a NON-final empty stored block, and
                           inflate_blocks only returns true on BFINAL;
                           without the final block it failed at
                           end-of-input (1002 "deflate"). Extra empty
                           stored blocks inflate to nothing, so this is
                           harmless if the sender did not strip the tail
                           or already sent a final block. */
                        cbuf[plen] = 0; cbuf[plen + 1] = 0; cbuf[plen + 2] = 0xFF; cbuf[plen + 3] = 0xFF;
                        cbuf[plen + 4] = 0x01; cbuf[plen + 5] = 0; cbuf[plen + 6] = 0; cbuf[plen + 7] = 0xFF; cbuf[plen + 8] = 0xFF;
                        if (seed) kmemcpy(obuf, r->def_win, seed);
                        ok = img_raw_inflate_seed(cbuf, plen + 9, obuf, WS_MSG_CAP + 32768u, &outn, seed);
                        if (ok && (outn < seed || outn - seed > WS_MSG_CAP)) ok = false;
                    }
                    if (cbuf) kfree(cbuf);
                    if (!ok) {
                        if (obuf) kfree(obuf);
                        if (payload) kfree(payload);
                        r->msg_deflated = false;
                        net_rx_lock(); ws_fail_locked(r, 1002, "deflate"); net_rx_unlock(); return;
                    }
                    u32 nwl = outn < 32768u ? outn : 32768u;
                    if (nwl) kmemcpy(r->def_win, obuf + outn - nwl, nwl);
                    r->def_win_len = nwl;
                    if (payload) kfree(payload);
                    payload = obuf; plen = outn - seed;
                    r->msg_deflated = false;
                }
                ws_ev_push(r, WS_EV_MSG, op, payload, plen, 0, 0);
                serial_text("[WS] msg tag="); serial_hex32((u32)r->tag);
                serial_text(" op="); serial_hex32((u32)op);
                serial_text(" len="); serial_hex32(plen); serial_text("\r\n");
            }
        } else {
            const u8 *pl = r->rxb;
            u32 clen = (u32)h->len;
            if (h->op == 0x9) {  /* ping -> pong with the same payload */
                ws_send_frame(r, WS_OP_PONG, true, pl, clen);
                serial_text("[WS] pong tag="); serial_hex32((u32)r->tag); serial_text("\r\n");
            } else if (h->op == 0x8) {  /* close: echo it back, then CLOSING */
                int code = 1005;
                if (clen >= 2) code = (pl[0] << 8) | pl[1];
                if (!r->close_sent) {
                    u8 cb[2];
                    if (clen >= 2) { cb[0] = pl[0]; cb[1] = pl[1]; ws_send_frame(r, WS_OP_CLOSE, true, cb, 2); }
                    else ws_send_frame(r, WS_OP_CLOSE, true, 0, 0);
                    r->close_sent = true;
                }
                r->peer_close = true;
                r->close_code = (code >= 1000 && code < 5000) ? code : 1000;
                if (r->phase == WS_ST_OPEN) { r->phase = WS_ST_CLOSING; r->close_dl = sched_ticks_count() + 200; }
                ws_rxb_consume(r, clen);
                r->hdr_have = false;
                return;  /* phase changed; the next beat finishes the handshake */
            }
            /* pong: ignore */
            ws_rxb_consume(r, clen);
            r->hdr_have = false;
        }
    }
}

int net_ws_submit(const char *url, int tag, const char *protocols) {
    if (!present || !url || tag < 0 || tag >= WS_MAX) return -1;
    ws_ensure();
    char host[96], path[512]; u16 port = 80; bool is_tls = false;
    if (ws_parse_url(url, host, sizeof(host), path, sizeof(path), &port, &is_tls) != 0) return -2;
    u8 *ob = (u8 *)kmalloc(WS_OUT_INIT);
    if (!ob) return -1;
    net_rx_lock();
    ws_rec_t *r = &ws_tab[tag];
    if (r->used || r->ev_head != r->ev_tail) { net_rx_unlock(); kfree(ob); return -3; }
    int used_n = 0;
    for (int i = 0; i < WS_MAX; i++) if (ws_tab[i].used) used_n++;
    if (used_n >= WS_MAX) { net_rx_unlock(); kfree(ob); return -4; }
    kmemset(r, 0, sizeof(*r));
    r->used = true; r->tag = tag;
    ws_copy(r->url, url, sizeof(r->url));
    ws_copy(r->host, host, sizeof(r->host));
    ws_copy(r->path, path, sizeof(r->path));
    r->port = port;
    /* o217: offered subprotocols (comma-joined, as sent in the handshake). */
    if (protocols && protocols[0]) ws_copy(r->proto, protocols, sizeof(r->proto));
    r->is_tls = is_tls; r->tls_idx = -1;
    r->slot = -1; r->phase = WS_ST_RESOLVE;
    r->out_buf = ob; r->out_cap = WS_OUT_INIT;
    ws_make_key(r->key);
    ws_expected_accept(r->key, r->accept);
    net_rx_unlock();
    serial_text("[WS] submit tag="); serial_hex32((u32)tag); serial_text(" "); serial_text(url); serial_text("\r\n");
    return 0;
}

bool net_ws_pending(void) {
    ws_ensure();
    net_rx_lock();
    bool p = false;
    for (int i = 0; i < WS_MAX; i++) if (ws_tab[i].used) { p = true; break; }
    net_rx_unlock();
    return p;
}

int net_ws_send(int tag, const u8 *data, u32 len, int opcode) {
    if (tag < 0 || tag >= WS_MAX || !data) return -1;
    if (len > WS_MSG_CAP) return -4;
    ws_ensure();
    net_rx_lock();
    ws_rec_t *r = &ws_tab[tag];
    if (!r->used || r->phase != WS_ST_OPEN) { net_rx_unlock(); return -2; }
    net_rx_unlock();
    return ws_send_frame(r, opcode, true, data, len) ? 0 : -5;
}

int net_ws_close(int tag, u16 code, const char *reason) {
    if (tag < 0 || tag >= WS_MAX) return -1;
    ws_ensure();
    net_rx_lock();
    ws_rec_t *r = &ws_tab[tag];
    if (!r->used) { net_rx_unlock(); return -2; }
    int ph = r->phase;
    net_rx_unlock();
    if (ph == WS_ST_OPEN) {
        u8 payload[128]; u32 plen = 2;
        payload[0] = (u8)(code >> 8); payload[1] = (u8)code;
        if (reason) {
            u32 ri = 0;
            while (reason[ri] && plen < 125) payload[plen++] = (u8)reason[ri++];
        }
        ws_send_frame(r, WS_OP_CLOSE, true, payload, plen);
        net_rx_lock();
        if (r->used && r->phase == WS_ST_OPEN) {
            r->phase = WS_ST_CLOSING; r->close_dl = sched_ticks_count() + 200;
            r->close_code = code; r->want_close = true;
        }
        net_rx_unlock();
        return 0;
    }
    if (ph == WS_ST_CLOSING) return 0;  /* already closing */
    /* CONNECTING: no frame to send; the pump fails the record. */
    net_rx_lock();
    if (r->used && r->phase != WS_ST_CLOSING) r->want_close = true;
    net_rx_unlock();
    return 0;
}

int net_ws_get_protocol(int tag, char *out, u32 cap) {
    if (tag < 0 || tag >= WS_MAX || !out || !cap) return -1;
    ws_ensure();
    net_rx_lock();
    ws_rec_t *r = &ws_tab[tag];
    u32 n = 0;
    if (r->used) { while (r->sel_proto[n] && n + 1 < cap) { out[n] = r->sel_proto[n]; n++; } }
    out[n] = 0;
    net_rx_unlock();
    return 0;
}

u32 net_ws_buffered(int tag) {
    if (tag < 0 || tag >= WS_MAX) return 0;
    ws_ensure();
    net_rx_lock();
    ws_rec_t *r = &ws_tab[tag];
    u32 n = r->used ? (r->out_len - r->out_sent) : 0;
    net_rx_unlock();
    return n;
}

/* Drain one queued event (oldest, lowest tag first). Beat-thread-only:
   pushed by net_ws_pump Part C, drained by jsdom_pump, both on the
   beat thread in browser_tick order. The caller owns the returned
   data pointer and must free it. */
bool net_ws_take_event(int *tag_out, int *type_out, int *opcode_out, u8 **data_out, u32 *len_out, int *code_out, char *reason_out, u32 reason_cap) {
    ws_ensure();
    for (int i = 0; i < WS_MAX; i++) {
        ws_rec_t *r = &ws_tab[i];
        if (r->ev_head == r->ev_tail) continue;
        ws_ev_t *e = &r->evq[r->ev_head];
        r->ev_head = (r->ev_head + 1) % WS_EVQ_N;
        *tag_out = r->tag; *type_out = e->type; *opcode_out = e->opcode;
        *data_out = e->data; *len_out = e->len; *code_out = e->code;
        if (reason_out && reason_cap) ws_copy(reason_out, e->reason, reason_cap);
        e->data = 0; e->len = 0;
        return true;
    }
    return false;
}

/* Free one record's heap (slots already torn down by the caller).
   Caller holds js_lock, so the pump cannot be inside Parts B+C. */
static void ws_free_heap_locked(ws_rec_t *r) {
    if (r->msg_buf) { kfree(r->msg_buf); r->msg_buf = 0; }
    if (r->out_buf) { kfree(r->out_buf); r->out_buf = 0; }
    while (r->ev_head != r->ev_tail) {
        ws_ev_t *e = &r->evq[r->ev_head];
        if (e->data) kfree(e->data);
        e->data = 0;
        r->ev_head = (r->ev_head + 1) % WS_EVQ_N;
    }
}

void net_ws_abort_tag(int tag) {
    if (tag < 0 || tag >= WS_MAX) return;
    ws_ensure();
    js_lock();
    ws_rec_t *r = &ws_tab[tag];
    if (!r->used) { js_unlock(); return; }
    net_rx_lock();
    ws_teardown_locked(r);
    net_rx_unlock();
    ws_free_heap_locked(r);
    kmemset(r, 0, sizeof(*r));
    js_unlock();
}

void net_ws_close_all(void) {
    ws_ensure();
    js_lock();
    for (int i = 0; i < WS_MAX; i++) {
        ws_rec_t *r = &ws_tab[i];
        if (!r->used) continue;
        net_rx_lock();
        ws_teardown_locked(r);
        net_rx_unlock();
        ws_free_heap_locked(r);
        kmemset(r, 0, sizeof(*r));
    }
    js_unlock();
}

void net_ws_pump(void) {
    if (!present) return;
    ws_ensure();
    u64 now = sched_ticks_count();
    /* Part A: DNS, lock-free (dns_resolve_locked may sleep inside
       udp_exchange). Only writes back under net_rx_lock with a
       re-check, like anet. */
    for (int i = 0; i < WS_MAX; i++) {
        ws_rec_t *r = &ws_tab[i];
        if (!r->used || r->phase != WS_ST_RESOLVE || r->resolved) continue;
        u32 ip = 0; bool ok = false;
        if (host_is_ip(r->host, &ip)) ok = true;
        else ok = dns_resolve_locked(r->host, &ip);
        net_rx_lock();
        if (r->used && r->phase == WS_ST_RESOLVE && !r->resolved) {
            if (ok) { r->dst_ip = ip; r->resolved = true; r->dns_fail = false; }
            else r->dns_fail = true;
        }
        net_rx_unlock();
    }
    /* o188: load the CA store (VFS read) in the lock-free part, so
       the TLS handshake in Part B never does VFS I/O under net_rx_lock. */
    for (int i = 0; i < WS_MAX; i++) {
        ws_rec_t *r = &ws_tab[i];
        if (!r->used || !r->is_tls) continue;
        if (r->phase == WS_ST_RESOLVE || r->phase == WS_ST_CONNECT || r->phase == WS_ST_TLS_HS)
            tls_store_ensure();
    }
    /* Parts B+C hold js_lock (serializes with close_all/abort/
       finalizer, which all require js_lock). */
    js_lock();
    if (__sync_lock_test_and_set(&net_busy, 1)) { js_unlock(); return; }
    net_dbg_where = 0xA2;
    net_rx_lock();
    net_poll();
    now = sched_ticks_count();
    for (int i = 0; i < WS_MAX; i++) {
        ws_rec_t *r = &ws_tab[i];
        if (!r->used) continue;
        if (r->want_close && r->phase != WS_ST_OPEN && r->phase != WS_ST_CLOSING) {
            ws_fail_locked(r, 1006, "closed");
            continue;
        }
        if (r->dns_fail && r->phase == WS_ST_RESOLVE) { ws_fail_locked(r, 1006, "dns"); continue; }
        if (r->phase == WS_ST_RESOLVE) {
            if (!r->resolved) continue;
            int slot = net_tcp_slot_alloc();
            if (slot < 0) { ws_fail_locked(r, 1006, "no slot"); continue; }
            int sv = tc_cur; tc_cur = slot;
            tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = r->dst_ip; tc.dst_port = r->port;
            tc.src_port = tcp_sport_counter++; if (tcp_sport_counter > 60000) tcp_sport_counter = 50000;
            u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
            r->iss = iss; tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
            tcp_rxlen = 0; tc.fin_got = false; tc.rst_got = false;
            tcp_send(TF_SYN, 0, 0);
            tc_cur = sv;
            r->slot = slot; r->attempt = 0; r->attempt_dl = now + 250;
            r->deadline = now + 12000; r->last_data_tick = now;
            r->phase = WS_ST_CONNECT;
            if (r->is_tls) {
                int ti = tls_sess_alloc();
                if (ti < 0) { ws_fail_locked(r, 1006, "no tls"); continue; }
                r->tls_idx = ti;
                tls_sess_begin(ti, r->host, slot);
                /* o212-fix6b: WS negotiates http/1.1 only (no h2:
                 * the HTTP/1.1 Upgrade cannot run over an h2
                 * connection). */
                tls_sess_no_h2(ti);
            }
        } else if (r->phase == WS_ST_CONNECT) {
            int sv = tc_cur; tc_cur = r->slot;
            if (tc.state == 2) {
                r->phase = r->is_tls ? WS_ST_TLS_HS : WS_ST_HS_SEND;
            } else if (tc.rst_got) {
                tc_cur = sv; ws_fail_locked(r, 1006, "rst"); continue;
            } else if (now >= r->attempt_dl) {
                if (++r->attempt >= 3) { tc_cur = sv; ws_fail_locked(r, 1006, "connect"); continue; }
                tc.snd_nxt = r->iss; tcp_send(TF_SYN, 0, 0); r->attempt_dl = now + 250;
            }
            tc_cur = sv;
            if (r->used && now > r->deadline) { ws_fail_locked(r, 1006, "timeout"); continue; }
        } else if (r->phase == WS_ST_TLS_HS) {
            /* o188: one incremental TLS handshake step per beat; the
               session driver never sleeps (nb slot I/O only). */
            int sv = tc_cur; tc_cur = r->slot;
            bool dead = tc.rst_got;
            tc_cur = sv;
            if (dead) { ws_fail_locked(r, 1006, "tls rst"); continue; }
            int hs = tls_sess_hs_step(r->tls_idx);
            if (hs == 0) {
                r->phase = WS_ST_HS_SEND; r->last_data_tick = now;
            } else if (hs < 0) {
                serial_text("[WS] tls hs fail tag="); serial_hex32((u32)r->tag);
                serial_text(" "); serial_text(tls_sess_err(r->tls_idx)); serial_text("\r\n");
                ws_fail_locked(r, 1006, "tls");
                continue;
            }
            if (r->used && now > r->deadline) { ws_fail_locked(r, 1006, "timeout"); continue; }
        } else if (r->phase == WS_ST_HS_SEND) {
            char req[4096];
            u32 rn = ws_build_hs(r, req, sizeof(req));
            if (rn >= sizeof(req) - 1) { ws_fail_locked(r, 1006, "hs long"); continue; }
            int sv = tc_cur; tc_cur = r->slot;
            if (tc.rst_got || tc.fin_got) { tc_cur = sv; ws_fail_locked(r, 1006, "hs rst"); continue; }
            bool sent = true;
            if (r->tls_idx >= 0) {
                sent = (tls_sess_write(r->tls_idx, (const u8 *)req, rn) == (int)rn);
            } else {
                tcp_send(TF_PSH | TF_ACK, (const u8 *)req, rn);
            }
            tc_cur = sv;
            if (!sent) { ws_fail_locked(r, 1006, "hs send"); continue; }
            r->hs_len = 0; r->phase = WS_ST_HS_READ; r->last_data_tick = now;
        } else if (r->phase == WS_ST_HS_READ) {
            int sv = tc_cur; tc_cur = r->slot;
            bool dead = tc.rst_got;
            bool fin = tc.fin_got;
            if (r->tls_idx >= 0) {
                u32 room = WS_HS_CAP - r->hs_len;
                int n = tls_sess_read(r->tls_idx, (u8 *)r->hs_buf + r->hs_len, room);
                if (n < 0) { tc_cur = sv; ws_fail_locked(r, 1006, "tls"); continue; }
                if (n == 0 && !tls_sess_open(r->tls_idx)) { tc_cur = sv; ws_fail_locked(r, 1006, "tls eof"); continue; }
                if (n > 0) { r->hs_len += (u32)n; r->last_data_tick = now; }
            } else {
                u32 avail = tcp_rxlen;
                if (avail) {
                    u32 room = WS_HS_CAP - r->hs_len;
                    u32 n = avail < room ? avail : room;
                    if (n < avail) { tc_cur = sv; ws_fail_locked(r, 1006, "hs big"); continue; }
                    kmemcpy(r->hs_buf + r->hs_len, tcp_rxbuf, n);
                    r->hs_len += n; r->last_data_tick = now;
                    ws_consume_slot(r->slot, n);
                    tcp_send(TF_ACK, 0, 0);   /* o205: window update after consume */
                }
            }
            tc_cur = sv;
            if (dead) { ws_fail_locked(r, 1006, "hs eof"); continue; }
            if (fin && r->hs_len == 0) { ws_fail_locked(r, 1006, "hs eof"); continue; }
            int hdr_end = ws_find_hdr_end(r->hs_buf, r->hs_len);
            if (hdr_end >= 0) {
                if (!ws_check_hs(r)) { ws_fail_locked(r, 1006, "hs reject"); continue; }
                u32 tail = r->hs_len - (u32)(hdr_end + 4);
                if (tail) {
                    u32 n = tail < WS_RXB_CAP ? tail : WS_RXB_CAP;
                    kmemcpy(r->rxb, r->hs_buf + hdr_end + 4, n);
                    r->rxb_len = n;
                }
                r->hs_len = 0;
                r->phase = WS_ST_OPEN; r->last_data_tick = now;
                ws_ev_push(r, WS_EV_OPEN, 0, 0, 0, 0, 0);
                serial_text("[WS] open tag="); serial_hex32((u32)r->tag); serial_text("\r\n");
            } else if (now > r->deadline) {
                ws_fail_locked(r, 1006, "hs timeout"); continue;
            }
        }
        if (r->used && (r->phase == WS_ST_OPEN || r->phase == WS_ST_CLOSING)) {
            int sv = tc_cur; tc_cur = r->slot;
            if (tc.rst_got) { tc_cur = sv; ws_fail_locked(r, 1006, "rst"); continue; }
            if (r->tls_idx >= 0) {
                if (r->rxb_len < WS_RXB_CAP) {
                    u32 room = WS_RXB_CAP - r->rxb_len;
                    int n = tls_sess_read(r->tls_idx, r->rxb + r->rxb_len, room);
                    if (n < 0) { tc_cur = sv; ws_fail_locked(r, 1006, "tls"); continue; }
                    if (n > 0) { r->rxb_len += (u32)n; r->last_data_tick = now; }
                }
                while (r->out_sent < r->out_len) {
                    u32 chunk = r->out_len - r->out_sent; if (chunk > tcp_seg_cap()) chunk = tcp_seg_cap();
                    /* o206: in-flight cap (+64 B for the TLS record
                     * overhead): stop here and retry next beat rather
                     * than overfilling the retention ring. */
                    if (tcp_tx_room_idx(r->slot) < chunk + 64) break;
                    int w = tls_sess_write(r->tls_idx, r->out_buf + r->out_sent, chunk);
                    if (w < 0) break;
                    r->out_sent += (u32)w;
                    if (tc.rst_got) break;
                }
            } else {
                u32 avail = tcp_rxlen;
                if (avail && r->rxb_len < WS_RXB_CAP) {
                    u32 room = WS_RXB_CAP - r->rxb_len;
                    u32 n = avail < room ? avail : room;
                    kmemcpy(r->rxb + r->rxb_len, tcp_rxbuf, n);
                    r->rxb_len += n; r->last_data_tick = now;
                    ws_consume_slot(r->slot, n);
                    tcp_send(TF_ACK, 0, 0);   /* o205: window update after consume */
                }
                while (r->out_sent < r->out_len) {
                    u32 chunk = r->out_len - r->out_sent; if (chunk > tcp_seg_cap()) chunk = tcp_seg_cap();
                    /* o206: tcp_send refuses at the in-flight cap;
                     * stop here (out_sent not advanced) and retry
                     * next beat. */
                    if (!tcp_send(TF_PSH | TF_ACK, r->out_buf + r->out_sent, chunk)) break;
                    r->out_sent += chunk;
                    if (tc.rst_got) break;
                }
            }
            if (r->out_sent >= r->out_len) { r->out_len = 0; r->out_sent = 0; }
            bool fin = tc.fin_got;
            bool rst = tc.rst_got;
            tc_cur = sv;
            if (rst) { ws_fail_locked(r, 1006, "rst"); continue; }
            if (fin && r->rxb_len < 2) { ws_fail_locked(r, 1006, "fin"); continue; }
            if (r->phase == WS_ST_CLOSING && r->out_len == 0 && (r->peer_close || now >= r->close_dl)) {
                int code = r->close_code ? r->close_code : 1000;
                ws_ev_push(r, WS_EV_CLOSE, 0, 0, 0, code, 0);
                ws_teardown_locked(r);
                if (r->msg_buf) { ws_trash_add(r->msg_buf); r->msg_buf = 0; }
                if (r->out_buf) { ws_trash_add(r->out_buf); r->out_buf = 0; }
                r->msg_len = 0; r->msg_cap = 0; r->out_len = 0; r->out_sent = 0; r->out_cap = 0;
                r->rxb_len = 0; r->hs_len = 0; r->frag = false; r->hdr_have = false; r->pay_got = 0;
                r->used = false;
                continue;
            }
        }
    }
    net_rx_unlock();
    __sync_lock_release(&net_busy);
    /* Part C: frame parsing (no net locks; js_lock still held). */
    for (int i = 0; i < WS_MAX; i++) {
        ws_rec_t *r = &ws_tab[i];
        if (!r->used || r->phase != WS_ST_OPEN) continue;
        ws_parse_frames(r);
    }
    js_unlock();
    ws_trash_drain();
}

/* ================= o192: MJPEG stream engine =================
 * A dedicated-slot stream reader for multipart/x-mixed-replace video.
 * Mirrors the WS engine (o184/o188): media_tab records, one per
 * <video> element (MED_MAX concurrent streams); an independent
 * net_media_pump() runs from browser_tick, never the synchronous
 * fetch_binary path and never the async engine's single active slot,
 * so an infinite stream cannot starve fetch/XHR. Lock discipline is
 * option B (o179): no lock is ever held across a wait -- DNS resolves
 * in Part A (lock-free), Part B moves bytes under js_lock + net_busy +
 * net_rx_lock, Part C parses boundaries after net_rx_unlock with
 * js_lock still held. Decoding never happens here (browser.c does it
 * in browser_tick, one frame per beat); the pump only hands complete
 * frames to the browser via frame_peek/frame_done. Backpressure: at
 * most one frame is pending per record; while a frame is pending the
 * parser stops and the TCP window does the throttling. A frame larger
 * than MED_FRAME_CAP is dropped with a [VID] dropped count, never a
 * crash. A finite stream ends on FIN: [VID] ended once the last
 * pending frame has been taken by the browser. */
#define MED_MAX 2
/* o193: media event types queued for the JS settle path (jsdom_pump).
   The queue is a small ring (oldest overwritten when full); every
   push/take/pending op takes js_lock itself (recursive-safe: callers
   may or may not already hold it). */
#define MED_EV_PLAY 1
#define MED_EV_PAUSE 2
#define MED_EV_ENDED 3
#define MED_EV_ERROR 4
#define MED_EVQ_N 8
#define MED_SBUF_CAP (256u * 1024u)    /* stream accumulation */
#define MED_FRAME_CAP (256u * 1024u)   /* one frame, oversize drops */
#define MED_HS_CAP 2048u
#define MED_MAGIC 0x4D454449u          /* "MEDI" */
enum {
    MED_ST_RESOLVE = 1, MED_ST_CONNECT = 2, MED_ST_REQ = 3,
    MED_ST_HDR = 4, MED_ST_STREAM = 5, MED_ST_DONE_HOLD = 6
};
typedef struct {
    bool used;
    int tag;
    int phase;
    bool paused;
    bool resolved;
    bool dns_fail;
    bool close_me;      /* Part B asked Part C to free the record */
    bool fin_seen;      /* server FIN observed; finalize after parsing */
    char url[512];
    char host[96];
    char path[512];
    u16 port;
    u32 dst_ip;
    u32 iss;
    int slot;
    int attempt;
    u64 attempt_dl;
    u64 deadline;
    u64 last_data;
    u8 *sbuf; u32 sbuf_len;
    u8 *fbuf; u32 fbuf_len; bool frame_ready;
    char boundary[80]; int bnd_len;
    u8 hs[MED_HS_CAP]; u32 hs_len;
    u32 frames;         /* frames delivered to the browser */
    u32 dropped;        /* oversize frames dropped */
    u32 over_n;         /* resync / tail-drop count */
    u32 skip_left;      /* o192-fix1: bytes of an oversize frame still to drop */
    u32 skip_len;       /* o192-fix1: total length of the frame being skipped */
    u64 bytes;
    /* o215: seek. seek_off is the Range start for the (re-)opened
       stream (0 = from the start); total_bytes is the finite file
       size from Content-Range total / Content-Length (0 = unknown). */
    u64 seek_off; u64 total_bytes;
} med_rec_t;
static med_rec_t med_tab[MED_MAX];
static u32 med_magic;
typedef struct { int tag; int type; } med_ev_t;
static med_ev_t med_evq[MED_EVQ_N];
static int med_ev_head, med_ev_tail;
static void med_ev_push(int tag, int type) {
    /* js_lock is recursive: Part C callers hold it, Part A / frame_done
       callers do not. Taking it here keeps push atomic either way. */
    js_lock();
    med_evq[med_ev_tail].tag = tag; med_evq[med_ev_tail].type = type;
    med_ev_tail = (med_ev_tail + 1) % MED_EVQ_N;
    if (med_ev_tail == med_ev_head) med_ev_head = (med_ev_head + 1) % MED_EVQ_N;
    js_unlock();
}

static void med_ensure(void) {
    if (med_magic == MED_MAGIC) return;
    kmemset(med_tab, 0, sizeof(med_tab));
    for (int i = 0; i < MED_MAX; i++) med_tab[i].slot = -1;
    med_magic = MED_MAGIC;
}

static int med_memmem(const u8 *h, u32 hn, const char *n, u32 nn) {
    if (!nn || hn < nn) return -1;
    for (u32 i = 0; i + nn <= hn; i++) {
        u32 k = 0; while (k < nn && h[i + k] == (u8)n[k]) k++;
        if (k == nn) return (int)i;
    }
    return -1;
}
static int med_memmem_ci(const u8 *h, u32 hn, const char *n, u32 nn) {
    if (!nn || hn < nn) return -1;
    for (u32 i = 0; i + nn <= hn; i++) {
        u32 k = 0;
        while (k < nn) {
            u8 a = h[i + k], b = (u8)n[k];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
            k++;
        }
        if (k == nn) return (int)i;
    }
    return -1;
}
static int med_find_hdr_end(const u8 *b, u32 n) {
    for (u32 i = 0; i + 3 < n; i++)
        if (b[i] == '\r' && b[i + 1] == '\n' && b[i + 2] == '\r' && b[i + 3] == '\n') return (int)i;
    return -1;
}
static void med_sbuf_consume(med_rec_t *r, u32 n) {
    if (n == 0) return;
    if (n >= r->sbuf_len) { r->sbuf_len = 0; return; }
    for (u32 i = 0; i + n < r->sbuf_len; i++) r->sbuf[i] = r->sbuf[i + n];
    r->sbuf_len -= n;
}

/* http://host[:port]/path -- http only in o192 (https deferred). */
static bool med_parse_url(const char *url, char *host, u16 *port, char *path) {
    if (!url || url[0] != 'h' || url[1] != 't' || url[2] != 't' || url[3] != 'p' ||
        url[4] != ':' || url[5] != '/' || url[6] != '/') return false;
    const char *p = url + 7;
    u32 hn = 0;
    while (*p && *p != '/' && *p != ':' && hn < 95) host[hn++] = *p++;
    host[hn] = 0;
    if (!hn) return false;
    u32 prt = 80;
    if (*p == ':') {
        p++; prt = 0;
        while (*p >= '0' && *p <= '9') { prt = prt * 10 + (u32)(*p - '0'); p++; }
        if (!prt || prt > 65535) return false;
    }
    *port = (u16)prt;
    if (!*p) p = "/";
    u32 pl = 0; while (*p && pl < 511) path[pl++] = *p++;
    path[pl] = 0;
    return true;
}

/* Caller holds net_rx_lock. Mirrors ws_teardown_locked (no TLS). */
static void med_teardown_locked(med_rec_t *r) {
    if (r->slot < 0) return;
    int sv = tc_cur; tc_cur = r->slot;
    if (tc.active && tc.state == 2 && !tc.rst_got) tcp_send(TF_FIN | TF_ACK, 0, 0);
    tc_cur = sv;
    kmemset(&tc_slots[r->slot], 0, sizeof(tconn_t));
    r->slot = -1;
}
/* Called WITHOUT net_rx_lock held (Part C / close_all / frame_done). */
static void med_free_heap(med_rec_t *r) {
    if (r->sbuf) { kfree(r->sbuf); r->sbuf = 0; }
    if (r->fbuf) { kfree(r->fbuf); r->fbuf = 0; }
}
/* Caller holds net_rx_lock (Part B). Prints, tears the slot down,
   and asks Part C to free the heap and clear the record. */
static void med_fail_locked(med_rec_t *r, const char *reason) {
    med_ev_push(r->tag, MED_EV_ERROR);
    serial_text("[VID] error tag="); serial_hex32((u32)r->tag);
    serial_text(" "); serial_text(reason); serial_text("\r\n");
    med_teardown_locked(r);
    r->close_me = true;
}
/* Part C context (js_lock held, net_rx_lock free): clean end of a
   finite stream. Prints [VID] ended exactly once, then frees. */
static void med_end_from_c(med_rec_t *r, bool tail) {
    med_ev_push(r->tag, MED_EV_ENDED);
    serial_text("[VID] ended tag="); serial_hex32((u32)r->tag);
    serial_text(" frames="); serial_hex32(r->frames);
    if (tail) serial_text(" tail-drop");
    serial_text("\r\n");
    net_rx_lock();
    med_teardown_locked(r);
    net_rx_unlock();
    med_free_heap(r);
    kmemset(r, 0, sizeof(*r));
}
/* Part C context: bad status / no boundary. */
static void med_abort_from_c(med_rec_t *r, const char *reason) {
    med_ev_push(r->tag, MED_EV_ERROR);
    serial_text("[VID] error tag="); serial_hex32((u32)r->tag);
    serial_text(" "); serial_text(reason); serial_text("\r\n");
    net_rx_lock();
    med_teardown_locked(r);
    net_rx_unlock();
    med_free_heap(r);
    kmemset(r, 0, sizeof(*r));
}

/* Validate the response headers in r->hs (header end at he): status
   200 plus a multipart boundary. On success moves any body bytes
   already arrived (the tail past the header end) into sbuf and enters
   STREAM. Returns false on bad status / missing boundary. */
static bool med_parse_hdr(med_rec_t *r, u32 he) {
    if (r->hs_len < 12) return false;
    if (r->hs[0] != 'H' || r->hs[1] != 'T' || r->hs[2] != 'T' || r->hs[3] != 'P' || r->hs[4] != '/') return false;
    /* o215: a seek re-opens with Range and expects 206; a fresh open
       expects 200. Anything else fails the stream as before. */
    bool is200 = (r->hs[8] == ' ' && r->hs[9] == '2' && r->hs[10] == '0' && r->hs[11] == '0');
    bool is206 = (r->hs[8] == ' ' && r->hs[9] == '2' && r->hs[10] == '0' && r->hs[11] == '6');
    if (!is200 && !(is206 && r->seek_off > 0)) return false;
    int bi = med_memmem_ci(r->hs, he, "boundary=", 9);
    if (bi < 0) return false;
    const u8 *v = r->hs + bi + 9; u32 vn = he - (u32)(bi + 9);
    if (vn > 0 && v[0] == '"') { v++; vn--; }
    u32 vl = 0;
    while (vl < vn && vl < 70) {
        u8 c = v[vl];
        if (c == '"' || c == ';' || c == '\r' || c == '\n' || c == ' ' || c == '\t') break;
        vl++;
    }
    if (vl == 0) return false;
    r->boundary[0] = '-'; r->boundary[1] = '-';
    for (u32 i = 0; i < vl; i++) r->boundary[2 + i] = (char)v[i];
    r->boundary[2 + vl] = 0;
    r->bnd_len = (int)(2 + vl);
    /* o215: total size for seeks: Content-Range total wins, else the
       response Content-Length (a finite file). */
    {
        u64 tot = 0;
        int ci = med_memmem_ci(r->hs, he, "content-range:", 14);
        if (ci >= 0) {
            u32 j = (u32)ci + 14;
            while (j < (u32)he && (r->hs[j] == ' ' || r->hs[j] == '\t')) j++;
            while (j < (u32)he && r->hs[j] != '/') j++;
            if (j < (u32)he && r->hs[j] == '/') {
                j++;
                if (j < (u32)he && r->hs[j] != '*') {
                    while (j < (u32)he && r->hs[j] >= '0' && r->hs[j] <= '9') { tot = tot * 10 + (u64)(r->hs[j] - '0'); j++; }
                }
            }
        }
        if (!tot) {
            int li = med_memmem_ci(r->hs, he, "content-length:", 15);
            if (li >= 0) {
                u32 j = (u32)li + 15;
                while (j < (u32)he && (r->hs[j] == ' ' || r->hs[j] == '\t')) j++;
                while (j < (u32)he && r->hs[j] >= '0' && r->hs[j] <= '9') { tot = tot * 10 + (u64)(r->hs[j] - '0'); j++; }
            }
        }
        if (tot) r->total_bytes = tot;
    }
    u32 tail = r->hs_len - (he + 4);
    if (tail) {
        if (tail > MED_SBUF_CAP) tail = MED_SBUF_CAP;   /* cannot happen: hs is 2 KiB */
        kmemcpy(r->sbuf, r->hs + he + 4, tail);
        r->sbuf_len = tail;
    }
    r->hs_len = 0;
    r->phase = MED_ST_STREAM;
    r->last_data = sched_ticks_count();
    serial_text("[VID] open tag="); serial_hex32((u32)r->tag);
    serial_text(" boundary="); serial_text(r->boundary + 2);
    if (r->total_bytes) {
        serial_text(" total="); { char nb[24]; int nn = 0; u64 v = r->total_bytes; if (!v) nb[nn++] = '0'; char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
    }
    serial_text("\r\n");
    return true;
}

/* Content-Length of one part (headers h[0..n)); -1 if absent. */
static int med_part_content_length(const u8 *h, u32 n) {
    int i = med_memmem_ci(h, n, "content-length:", 15);
    if (i < 0) return -1;
    u32 p = (u32)i + 15;
    while (p < n && (h[p] == ' ' || h[p] == '\t')) p++;
    if (p >= n || h[p] < '0' || h[p] > '9') return -1;
    int v = 0;
    while (p < n && h[p] >= '0' && h[p] <= '9') {
        v = v * 10 + (h[p] - '0');
        if (v > 100000000) return -1;
        p++;
    }
    return v;
}

/* Part C: extract complete frames from sbuf into fbuf (one pending
   frame max -- backpressure). Boundaries may straddle TCP segments:
   nothing is parsed until the bytes are in sbuf. Oversize frames are
   skipped and counted, never decoded, never a crash. */
static void med_parse_stream(med_rec_t *r) {
    for (;;) {
        if (r->frame_ready) return;
        if (r->sbuf_len == 0) return;
        /* o192-fix1: incremental skip of an oversize frame. The frame
           is larger than sbuf, so its bytes are dropped as they arrive
           instead of waiting for the whole frame (which can never fit). */
        if (r->skip_left > 0) {
            u32 dn = r->sbuf_len < r->skip_left ? r->sbuf_len : r->skip_left;
            med_sbuf_consume(r, dn);
            r->skip_left -= dn;
            if (r->skip_left > 0) return;   /* wait for the rest */
            r->dropped++;
            serial_text("[VID] dropped tag="); serial_hex32((u32)r->tag);
            serial_text(" len="); serial_hex32(r->skip_len); serial_text("\r\n");
            if (r->sbuf_len == 0) return;
            /* skip complete: fall through to boundary search below */
        }
        int bi = med_memmem(r->sbuf, r->sbuf_len, r->boundary, (u32)r->bnd_len);
        if (bi < 0) {
            if (r->sbuf_len >= MED_SBUF_CAP) {
                r->over_n++; r->sbuf_len = 0;
                serial_text("[VID] resync tag="); serial_hex32((u32)r->tag); serial_text("\r\n");
            }
            return;   /* wait for more bytes */
        }
        u32 pstart = (u32)bi + (u32)r->bnd_len;
        if (pstart + 1 < r->sbuf_len && r->sbuf[pstart] == '\r' && r->sbuf[pstart + 1] == '\n') pstart += 2;
        else if (pstart < r->sbuf_len && r->sbuf[pstart] == '\n') pstart += 1;
        else if (pstart >= r->sbuf_len) return;   /* need more data */
        int he = med_find_hdr_end(r->sbuf + pstart, r->sbuf_len - pstart);
        if (he < 0) {
            if (r->sbuf_len >= MED_SBUF_CAP) { r->over_n++; r->sbuf_len = 0; }
            return;   /* part headers incomplete; wait */
        }
        u32 dstart = pstart + (u32)he + 4;
        int clen = med_part_content_length(r->sbuf + pstart, (u32)he);
        if (clen >= 0) {
            if (clen > (int)MED_FRAME_CAP) {
                u32 avail = r->sbuf_len - dstart;
                if (avail >= (u32)clen) {
                    r->dropped++;
                    serial_text("[VID] dropped tag="); serial_hex32((u32)r->tag);
                    serial_text(" len="); serial_hex32((u32)clen); serial_text("\r\n");
                    med_sbuf_consume(r, dstart + (u32)clen);
                    continue;
                }
                /* o192-fix1: the frame does not fit sbuf -- drop what
                   has arrived and skip the rest incrementally. */
                r->skip_len = (u32)clen;
                r->skip_left = (u32)clen - avail;
                med_sbuf_consume(r, r->sbuf_len);
                return;
            }
            if (r->sbuf_len - dstart < (u32)clen) return;   /* wait for the full frame */
            kmemcpy(r->fbuf, r->sbuf + dstart, (u32)clen);
            r->fbuf_len = (u32)clen; r->frame_ready = true; r->frames++;
            med_sbuf_consume(r, dstart + (u32)clen);
            return;   /* one pending frame max */
        }
        /* No Content-Length: the frame ends at the next boundary. */
        int nb = med_memmem(r->sbuf + dstart, r->sbuf_len - dstart, r->boundary, (u32)r->bnd_len);
        if (nb < 0) return;   /* wait */
        u32 fend = dstart + (u32)nb;
        if (fend >= 2 && r->sbuf[fend - 2] == '\r' && r->sbuf[fend - 1] == '\n') fend -= 2;
        else if (fend >= 1 && r->sbuf[fend - 1] == '\n') fend -= 1;
        u32 flen = fend - dstart;
        if (flen > MED_FRAME_CAP) {
            r->dropped++;
            serial_text("[VID] dropped tag="); serial_hex32((u32)r->tag);
            serial_text(" len="); serial_hex32(flen); serial_text("\r\n");
            med_sbuf_consume(r, dstart + (u32)nb);
            continue;
        }
        kmemcpy(r->fbuf, r->sbuf + dstart, flen);
        r->fbuf_len = flen; r->frame_ready = true; r->frames++;
        med_sbuf_consume(r, dstart + (u32)nb);
        return;   /* one pending frame max */
    }
}

/* Submit a stream: records the request only (non-blocking). Returns
   the media tag, or -1 (bad URL / not http), -2 (table full), -3
   (no heap for the stream/frame buffers). */
int net_media_submit(const char *url) {
    if (!url) return -1;
    med_ensure();
    js_lock();
    int tag = -1;
    for (int i = 0; i < MED_MAX; i++) if (!med_tab[i].used) { tag = i; break; }
    if (tag < 0) { js_unlock(); return -2; }
    med_rec_t *r = &med_tab[tag];
    kmemset(r, 0, sizeof(*r));
    r->used = true; r->tag = tag; r->slot = -1; r->phase = MED_ST_RESOLVE;
    ck_copy(r->url, url, 512);
    if (!med_parse_url(url, r->host, &r->port, r->path)) {
        kmemset(r, 0, sizeof(*r)); js_unlock(); return -1;
    }
    r->sbuf = kmalloc(MED_SBUF_CAP);
    r->fbuf = kmalloc(MED_FRAME_CAP);
    if (!r->sbuf || !r->fbuf) {
        med_free_heap(r);
        kmemset(r, 0, sizeof(*r)); js_unlock(); return -3;
    }
    r->deadline = sched_ticks_count() + 12000;   /* 120 s for DNS+connect+headers */
    r->last_data = sched_ticks_count();
    serial_text("[VID] submit tag="); serial_hex32((u32)tag);
    serial_text(" "); serial_text(url); serial_text("\r\n");
    js_unlock();
    return tag;
}

bool net_media_pending(void) {
    med_ensure();
    net_rx_lock();
    bool p = false;
    for (int i = 0; i < MED_MAX; i++) if (med_tab[i].used) { p = true; break; }
    net_rx_unlock();
    return p;
}

void net_media_pause(int tag, bool pause) {
    if (tag < 0 || tag >= MED_MAX) return;
    med_ensure();
    js_lock();
    med_rec_t *r = &med_tab[tag];
    if (r->used && r->paused != pause) {
        r->paused = pause;
        r->last_data = sched_ticks_count();   /* no stall trip right after resume */
        /* o193-fix4: no sbuf clear on resume. Paused bytes are buffered
           in sbuf now (not discarded), so the buffer is intact and the
           parser resumes in order; clearing it would throw away the
           frames that arrived during the pause. */
        /* o193: fire the JS play/pause event on transition only; a
           duplicate pause() on an already-paused stream is a no-op. */
        js_unlock();
        med_ev_push(tag, pause ? MED_EV_PAUSE : MED_EV_PLAY);
        return;
    }
    js_unlock();
}

/* Peek at the pending frame (browser decodes it, then frame_done).
   The pointer stays valid until frame_done (same beat thread). */
bool net_media_frame_peek(int tag, const u8 **data, u32 *len) {
    if (tag < 0 || tag >= MED_MAX || !data || !len) return false;
    med_ensure();
    js_lock();
    med_rec_t *r = &med_tab[tag];
    bool ok = r->used && r->frame_ready;
    if (ok) { *data = r->fbuf; *len = r->fbuf_len; }
    js_unlock();
    return ok;
}

void net_media_frame_done(int tag) {
    if (tag < 0 || tag >= MED_MAX) return;
    med_ensure();
    js_lock();
    med_rec_t *r = &med_tab[tag];
    if (!r->used || !r->frame_ready) { js_unlock(); return; }
    r->frame_ready = false; r->fbuf_len = 0;
    if (r->phase == MED_ST_DONE_HOLD) {
        /* o193-fix3: the FIN already arrived, but sbuf may still hold
           complete frames the slow decoder hasn't reached (a pause lets
           the client fall behind the server's fixed pace). Drain them
           first: only end when nothing remains to parse. A partial tail
           is ended by Part C's existing tail-drop path on the next beat. */
        if (r->sbuf_len > 0) {
            r->phase = MED_ST_STREAM;
            js_unlock();
            return;
        }
        js_unlock();
        med_end_from_c(r, false);
        return;
    }
    js_unlock();
}

void net_media_close_all(void) {
    med_ensure();
    js_lock();
    med_ev_head = med_ev_tail = 0;
    for (int i = 0; i < MED_MAX; i++) {
        med_rec_t *r = &med_tab[i];
        if (!r->used) continue;
        net_rx_lock();
        med_teardown_locked(r);
        net_rx_unlock();
        med_free_heap(r);
        kmemset(r, 0, sizeof(*r));
    }
    js_unlock();
}

/* o193: tear down one stream (replay / src change). Same teardown as
   close_all for a single tag; a freed/unknown tag is a no-op. */
void net_media_close_tag(int tag) {
    if (tag < 0 || tag >= MED_MAX) return;
    med_ensure();
    js_lock();
    med_rec_t *r = &med_tab[tag];
    if (r->used) {
        net_rx_lock();
        med_teardown_locked(r);
        net_rx_unlock();
        med_free_heap(r);
        kmemset(r, 0, sizeof(*r));
    }
    js_unlock();
}

/* o215: seek a live video stream by byte offset. Tears the current
   connection down and re-opens the same URL with Range: bytes=<off>-.
   The tag (and the element's binding to it) survives the seek.
   Returns false for an unknown tag or a zero offset. */
bool net_media_seek(int tag, u64 byte_off) {
    if (tag < 0 || tag >= MED_MAX || !byte_off) return false;
    med_ensure();
    js_lock();
    med_rec_t *r = &med_tab[tag];
    if (!r->used) { js_unlock(); return false; }
    net_rx_lock();
    med_teardown_locked(r);
    net_rx_unlock();
    /* Keep the heap buffers; only reset the stream state. frames/bytes
       keep counting (cumulative -- the element's nominal-clock average
       stays meaningful across the seek). */
    r->sbuf_len = 0; r->fbuf_len = 0; r->frame_ready = false;
    r->hs_len = 0; r->fin_seen = false; r->close_me = false;
    r->skip_left = 0; r->skip_len = 0; r->over_n = 0;
    r->boundary[0] = 0; r->bnd_len = 0;
    r->seek_off = byte_off;
    r->phase = MED_ST_RESOLVE; r->resolved = false; r->dns_fail = false;
    r->slot = -1; r->attempt = 0;
    r->deadline = sched_ticks_count() + 12000; r->last_data = sched_ticks_count();
    serial_text("[VID] seek tag="); serial_hex32((u32)tag);
    serial_text(" off="); { char nb[24]; int nn = 0; u64 v = byte_off; if (!v) nb[nn++] = '0'; char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
    serial_text("\r\n");
    js_unlock();
    return true;
}
/* o215: submit a stream that starts at a byte offset (used when the
   previous record is already gone, e.g. a finished stream being
   re-opened at a position). Same return codes as net_media_submit. */
int net_media_submit_range(const char *url, u64 byte_off) {
    int tag = net_media_submit(url);
    if (tag < 0 || !byte_off) return tag;
    med_ensure();
    js_lock();
    med_rec_t *r = &med_tab[tag];
    if (r->used) r->seek_off = byte_off;
    js_unlock();
    return tag;
}
/* o215: cumulative stream counters for the browser's nominal-clock
   seek math. Returns false for an unknown/finished tag. */
bool net_media_stats(int tag, u64 *bytes_out, u32 *frames_out, u64 *total_out) {
    if (tag < 0 || tag >= MED_MAX) return false;
    med_ensure();
    js_lock();
    med_rec_t *r = &med_tab[tag];
    if (!r->used) { js_unlock(); return false; }
    if (bytes_out) *bytes_out = r->bytes;
    if (frames_out) *frames_out = r->frames;
    if (total_out) *total_out = r->total_bytes;
    js_unlock();
    return true;
}
/* o193: drain one queued media event (oldest first). Beat-thread-only
   in practice: pushed by the pump / pause path, drained by jsdom_pump
   under js_lock. */
bool net_media_take_event(int *tag_out, int *type_out) {
    if (!tag_out || !type_out) return false;
    med_ensure();
    js_lock();
    if (med_ev_head == med_ev_tail) { js_unlock(); return false; }
    *tag_out = med_evq[med_ev_head].tag;
    *type_out = med_evq[med_ev_head].type;
    med_ev_head = (med_ev_head + 1) % MED_EVQ_N;
    js_unlock();
    return true;
}

/* o193: any undrained media event keeps the beat alive (browser_tick
   early-return guard): after a stream ends its record is gone, so
   net_media_pending() alone would strand the ENDED event. */
bool net_media_events_pending(void) {
    med_ensure();
    return med_ev_head != med_ev_tail;
}

void net_media_pump(void) {
    if (!present) return;
    med_ensure();
    u64 now = sched_ticks_count();
    /* Part A: DNS, lock-free (dns_resolve_locked may sleep inside
       udp_exchange). Only writes back under net_rx_lock with a
       re-check, like the WS pump. */
    for (int i = 0; i < MED_MAX; i++) {
        med_rec_t *r = &med_tab[i];
        if (!r->used || r->phase != MED_ST_RESOLVE || r->resolved) continue;
        u32 ip = 0; bool ok = false;
        if (host_is_ip(r->host, &ip)) ok = true;
        else ok = dns_resolve_locked(r->host, &ip);
        net_rx_lock();
        if (r->used && r->phase == MED_ST_RESOLVE && !r->resolved) {
            if (ok) { r->dst_ip = ip; r->resolved = true; r->dns_fail = false; }
            else r->dns_fail = true;
        }
        net_rx_unlock();
    }
    /* Parts B+C hold js_lock (serializes with close_all / submit /
       frame_done, which all require js_lock). */
    js_lock();
    if (__sync_lock_test_and_set(&net_busy, 1)) {
        js_unlock(); return;
    }
    net_rx_lock();
    net_poll();
    now = sched_ticks_count();
    for (int i = 0; i < MED_MAX; i++) {
        med_rec_t *r = &med_tab[i];
        if (!r->used || r->close_me) continue;
        if (r->paused) {
            /* o193-fix4: keep BUFFERING while paused (replaces fix2r's
               discard). Pausing stops decoding, but a live stream keeps
               arriving: discarding the socket bytes lost the frames sent
               during the pause (run4: stream 1 ended after 4 of 5
               frames, frame10 gone). Copy into sbuf exactly like the
               live STREAM path (bounded by MED_SBUF_CAP; when full,
               backpressure holds the bytes in rxbuf and the peer stops
               sending). Part C already skips paused records, so nothing
               is decoded until resume; on resume the buffered frames are
               parsed in order and the stream ends only after they drain
               (fix3). No sbuf clear on resume any more. */
            if (r->phase == MED_ST_STREAM && r->slot >= 0) {
                int sv = tc_cur; tc_cur = r->slot;
                u32 avail = tcp_rxlen;
                if (avail && r->sbuf_len < MED_SBUF_CAP) {
                    u32 room = MED_SBUF_CAP - r->sbuf_len;
                    u32 n = avail < room ? avail : room;
                    kmemcpy(r->sbuf + r->sbuf_len, tcp_rxbuf, n);
                    r->sbuf_len += n; r->bytes += n; r->last_data = now;
                    ws_consume_slot(r->slot, n);
                    tcp_send(TF_ACK, 0, 0);
                }
                tc_cur = sv;
            }
            continue;
        }
        if (r->dns_fail && r->phase == MED_ST_RESOLVE) { med_fail_locked(r, "dns"); continue; }
        if (r->phase == MED_ST_RESOLVE) {
            if (!r->resolved) continue;
            int slot = net_tcp_slot_alloc();
            if (slot < 0) { med_fail_locked(r, "no-slot"); continue; }
            int sv = tc_cur; tc_cur = slot;
            tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = r->dst_ip; tc.dst_port = r->port;
            tc.src_port = tcp_sport_counter++; if (tcp_sport_counter > 60000) tcp_sport_counter = 50000;
            u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
            r->iss = iss; tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
            tcp_rxlen = 0; tc.fin_got = false; tc.rst_got = false;
            tcp_send(TF_SYN, 0, 0);
            tc_cur = sv;
            r->slot = slot; r->attempt = 0; r->attempt_dl = now + 250;
            r->deadline = now + 12000; r->last_data = now;
            r->phase = MED_ST_CONNECT;
        } else if (r->phase == MED_ST_CONNECT) {
            int sv = tc_cur; tc_cur = r->slot;
            if (tc.state == 2) {
                r->phase = MED_ST_REQ;
            } else if (tc.rst_got) {
                tc_cur = sv; med_fail_locked(r, "rst"); continue;
            } else if (now >= r->attempt_dl) {
                if (++r->attempt >= 3) { tc_cur = sv; med_fail_locked(r, "connect"); continue; }
                tc.snd_nxt = r->iss; tcp_send(TF_SYN, 0, 0); r->attempt_dl = now + 250;
            }
            tc_cur = sv;
            if (r->used && now > r->deadline) { med_fail_locked(r, "timeout"); continue; }
        } else if (r->phase == MED_ST_REQ) {
            char req[2048]; u32 rn = 0;
            req_app(req, &rn, sizeof(req), "GET "); req_app(req, &rn, sizeof(req), r->path);
            req_app(req, &rn, sizeof(req), " HTTP/1.1\r\nHost: "); req_app(req, &rn, sizeof(req), r->host);
            if (r->port != 80) {
                char pb[8]; int pl = 0; u16 pp = r->port; char rev[6]; int rl = 0;
                if (pp == 0) rev[rl++] = '0';
                while (pp > 0 && rl < 5) { rev[rl++] = (char)('0' + pp % 10); pp /= 10; }
                pb[pl++] = ':';
                while (rl > 0) pb[pl++] = rev[--rl];
                pb[pl] = 0;
                req_app(req, &rn, sizeof(req), pb);
            }
            req_app(req, &rn, sizeof(req), "\r\nAccept: multipart/x-mixed-replace\r\n");
            char ck[1024]; char sh[96]; ck_site_host(sh, sizeof(sh));
            u32 ckn = net_cookie_header(r->host, r->path, false, sh, "GET", false, ck, sizeof(ck));
            if (ckn) {
                /* o216-fix: ck already starts with "Cookie: " (the old code
                   prepended a second one). */
                req_app_n_res(req, &rn, sizeof(req), 0, ck, ckn);
                req_app(req, &rn, sizeof(req), "\r\n");
            }
            /* o215: seek -- ask for the byte range from the offset. The
               first partial frame after the offset is dropped by the
               boundary resync in Part C; playback continues from the
               next whole frame. */
            if (r->seek_off > 0) {
                req_app(req, &rn, sizeof(req), "Range: bytes=");
                char nb[24]; int nn = 0; u64 v = r->seek_off;
                if (!v) nb[nn++] = '0';
                char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
                while (tn) nb[nn++] = t[--tn];
                nb[nn] = 0;
                req_app(req, &rn, sizeof(req), nb);
                req_app(req, &rn, sizeof(req), "-\r\n");
            }
            req_app(req, &rn, sizeof(req), "User-Agent: AlexOS/6.9\r\nConnection: keep-alive\r\n\r\n");
            int sv = tc_cur; tc_cur = r->slot;
            if (tc.rst_got || tc.fin_got) { tc_cur = sv; med_fail_locked(r, "req rst"); continue; }
            tcp_send(TF_PSH | TF_ACK, (const u8 *)req, rn);
            tc_cur = sv;
            r->hs_len = 0; r->phase = MED_ST_HDR; r->last_data = now;
        } else if (r->phase == MED_ST_HDR) {
            int sv = tc_cur; tc_cur = r->slot;
            bool dead = tc.rst_got; bool fin = tc.fin_got;
            u32 avail = tcp_rxlen;
            if (avail) {
                u32 room = MED_HS_CAP - r->hs_len;
                u32 n = avail < room ? avail : room;
                kmemcpy(r->hs + r->hs_len, tcp_rxbuf, n);
                r->hs_len += n; r->last_data = now;
                ws_consume_slot(r->slot, n);
                tcp_send(TF_ACK, 0, 0);   /* o205: window update after consume */
            }
            tc_cur = sv;
            if (dead) { med_fail_locked(r, "hs eof"); continue; }
            if (fin && med_find_hdr_end(r->hs, r->hs_len) < 0) { med_fail_locked(r, "hs eof"); continue; }
            if (r->hs_len >= MED_HS_CAP && med_find_hdr_end(r->hs, r->hs_len) < 0) { med_fail_locked(r, "hs big"); continue; }
            if (now > r->deadline) { med_fail_locked(r, "hs timeout"); continue; }
        } else if (r->phase == MED_ST_STREAM || r->phase == MED_ST_DONE_HOLD) {
            if (r->phase == MED_ST_DONE_HOLD) continue;   /* wait for the browser to take the frame */
            int sv = tc_cur; tc_cur = r->slot;
            bool dead = tc.rst_got; bool fin = tc.fin_got;
            if (dead) { tc_cur = sv; med_fail_locked(r, "rst"); continue; }
            u32 avail = tcp_rxlen;
            if (avail && r->sbuf_len < MED_SBUF_CAP) {
                u32 room = MED_SBUF_CAP - r->sbuf_len;
                u32 n = avail < room ? avail : room;
                kmemcpy(r->sbuf + r->sbuf_len, tcp_rxbuf, n);
                r->sbuf_len += n; r->bytes += n; r->last_data = now;
                ws_consume_slot(r->slot, n);
                /* o193-fix2: window update. Consuming rxbuf reopens
                   the advertised window; without an ACK here the peer
                   never learns the window opened, and a paused then
                   resumed stream stalls forever (QEMU slirp sends no
                   persist probes). Mirrors the async drain's
                   consume-then-ACK and the sync path's acked rule.
                   tc_cur is this slot here; net_rx_lock is recursive. */
                tcp_send(TF_ACK, 0, 0);
            }
            tc_cur = sv;
            if (fin) r->fin_seen = true;
            if (!r->fin_seen && now - r->last_data > 600) { med_fail_locked(r, "stalled"); continue; }
        }
    }
    net_rx_unlock();
    __sync_lock_release(&net_busy);
    /* Part C: header parse + boundary parse (no net locks; js_lock
       still held). A record Part B marked close_me is freed here. */
    for (int i = 0; i < MED_MAX; i++) {
        med_rec_t *r = &med_tab[i];
        if (!r->used) continue;
        if (r->close_me) {
            med_free_heap(r);
            kmemset(r, 0, sizeof(*r));
            continue;
        }
        if (r->paused) continue;
        if (r->phase == MED_ST_HDR) {
            int he = med_find_hdr_end(r->hs, r->hs_len);
            if (he >= 0) {
                if (!med_parse_hdr(r, (u32)he)) { med_abort_from_c(r, "bad-status"); continue; }
            }
        }
        if (r->phase == MED_ST_STREAM) {
            med_parse_stream(r);
            if (r->fin_seen) {
                if (r->frame_ready) r->phase = MED_ST_DONE_HOLD;
                else if (r->sbuf_len > 0) { r->over_n++; med_end_from_c(r, true); }
                else med_end_from_c(r, false);
            }
        }
    }
    js_unlock();
}

/* ---------------- o200: async download pump (net_dl_pump) --------
 * Downloads run as independent pump records (DLP_MAX 4, parallel),
 * driven from browser_tick after net_media_pump. The transfer reuses
 * the o187 machinery verbatim -- http_drain() + dl_activate() +
 * dl_sink_cb() + dl_finish() -- so there is exactly one download
 * path; only the driver differs (the pump steps it instead of the
 * blocking net_http_req_cb loop).
 *
 * A record is either a page navigation (is_nav) or an explicit
 * <a download> (force). Both carry a drain record whose sink is the
 * caller's (page sink for nav, discard for explicit) AND
 * dl_out=&r->dl: http_drain decides at header time -- attachment or
 * forced => the body streams to /DOWNLOADS via dl_sink_cb; otherwise
 * the body flows to the page sink. The browser settles finished
 * records in browser_dl_settle() (same beat, after this pump).
 *
 * Lock discipline (o179 option B, same as net_async_pump): Part A
 * (DNS) runs lock-free; Part B try-takes net_busy and holds
 * net_rx_lock across the tc_cur-sensitive work and never sleeps;
 * Part C (dl_finish / cancel cleanup / cookie flush) runs after both
 * locks are released. The pump never takes js_lock (like
 * net_async_pump); the browser settle takes js_lock, so the order is
 * js_lock -> net_rx_lock everywhere. Slot exhaustion does NOT fail a
 * record: CONNECT retries the alloc on later beats (downloads are
 * long-lived; a slot frees when another transfer ends).
 * Progress beacons: [DL] progress every 256 KiB of file bytes, so the
 * harness can watch two downloads rise in parallel from the serial.
 * Cancel: net_dl_cancel_tag sets r->cancel; the pump tears the record
 * down on the next beat (Part C unlinks the partial file and prints
 * [DOWNLOAD] cancelled). */
#define DLP_PHASE_QUEUED  0
#define DLP_PHASE_RESOLVE 1
#define DLP_PHASE_CONNECT 2
#define DLP_PHASE_SEND    3
#define DLP_PHASE_DRAIN   4
#define DLP_PHASE_DONE    5
#define DLP_PROG_STEP (256u * 1024u)
typedef struct {
    bool used;
    int tag;  /* o200 pump-race: per-boot monotonic sequence tag (the
               download identity); NOT the slot index -- slots recycle. */
    char url[2048];
    char host[96];
    char req_path[2048];
    char force_name[128];
    bool force;
    bool is_nav;
    http_sink_fn sink; void *sink_ctx;
    u32 dst_ip; u16 dst_port;
    bool resolved; bool dns_fail;
    int slot;
    int pool_slot;   /* o207: Part A pool hint (1 = candidate exists, -1 = none) */
    int phase;
    int attempt; u64 attempt_dl;
    u32 iss;
    u64 req_seq; u32 req_len; bool req_sent; u64 send_dl; bool resend_done;
    u64 deadline; u64 last_data_tick; u64 last_len;
    http_drain_t d;
    dl_result_t dl;
    int done;            /* 0 in-flight, 1 ok, -1 fail, -2 cancelled */
    bool cancel;
    bool finish_done;    /* Part C (dl_finish) already ran */
    u64 prog_mark;       /* next dl_off threshold for a [DL] progress line */
    u64 qseq;
} dlp_rec_t;
static dlp_rec_t dlp_tab[DLP_MAX];
static u64 dlp_qseq;
static u32 dlp_magic;
#define DLP_MAGIC 0x444C5031u   /* "DLP1" */
static void dlp_ensure(void){
    if (dlp_magic != DLP_MAGIC) {
        kmemset(dlp_tab, 0, sizeof(dlp_tab));
        kmemset(dlp_bb, 0, sizeof(dlp_bb));
        kmemset(dlp_bb_cap, 0, sizeof(dlp_bb_cap));
        dlp_qseq = 0;
        dlp_magic = DLP_MAGIC;
    }
}
static void dlp_hex32(u32 v){
    const char *hx = "0123456789ABCDEF";
    char b[9]; b[8] = 0;
    for (int i = 7; i >= 0; i--) { b[i] = hx[v & 15]; v >>= 4; }
    serial_text(b);
}
static void dlp_copy(char *d, const char *s, u32 cap){
    u32 i = 0; while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; } d[i] = 0;
}
static bool dl_null_sink(void *v, const u8 *data, u32 n){
    (void)v; (void)data; (void)n;
    return true;
}
static bool dlp_parse_url(dlp_rec_t *r){
    const char *url = r->url;
    if (!(url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]==':'&&url[5]=='/'&&url[6]=='/')) return false;
    const char *p = url + 7;
    u32 hn = 0;
    while (*p && *p != '/' && *p != ':' && hn < 95) r->host[hn++] = *p++;
    r->host[hn] = 0;
    u32 port = 80;
    if (*p == ':') { p++; port = 0; while (*p >= '0' && *p <= '9') { port = port * 10 + (u32)(*p - '0'); p++; } }
    if (!*p) p = "/";
    r->dst_port = (u16)port;
    dlp_copy(r->req_path, p, sizeof(r->req_path));
    if (!hn) return false;
    return true;
}
static u32 dlp_build_req(dlp_rec_t *r, char *req, u32 cap){
    u32 rn = 0;
    req_app_lim(req, &rn, cap, "GET", 8);
    req_app(req, &rn, cap, " ");
    req_app_lim(req, &rn, cap, r->req_path, NET_REQ_PATH_CAP);
    req_app(req, &rn, cap, " HTTP/1.1\r\nHost: ");
    req_app(req, &rn, cap, r->host);
    { char ck[NET_REQ_COOKIE_CAP]; char sh[96]; ck_site_host(sh, sizeof(sh));
      u32 cl = net_cookie_header(r->host, r->req_path, false, sh, "GET", true, ck, sizeof(ck));
      if (cl) { req_app_res(req, &rn, cap, 512, "\r\n"); req_app_n_res(req, &rn, cap, 512, ck, cl); } }
    /* o215: resume -- Range for the kept offset. A resumed request asks
       for identity encoding: the Range addresses wire bytes, so a
       gzipped range could not be spliced onto the kept raw prefix. */
    if (r->d.dl_resumed && r->d.dl_resume_from > 0) {
        req_app(req, &rn, cap, "\r\nRange: bytes=");
        char nb[24]; int nn = 0; u64 v = r->d.dl_resume_from;
        if (!v) nb[nn++] = '0';
        char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
        while (tn) nb[nn++] = t[--tn];
        nb[nn] = 0;
        req_app(req, &rn, cap, nb);
        req_app(req, &rn, cap, "-");
        req_app_res(req, &rn, cap, 128, "\r\nUser-Agent: AlexOS/" LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\nConnection: keep-alive\r\nAccept-Encoding: identity\r\n\r\n");
    } else {
        req_app_res(req, &rn, cap, 128, "\r\nUser-Agent: AlexOS/" LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\nConnection: keep-alive\r\nAccept-Encoding: gzip, deflate\r\n\r\n");
    }
    req[rn] = 0;
    return rn;
}
/* Prepare the drain record before the first byte arrives. Mirrors the
   o187 sync setup (drain struct zeroed, code "000", dl_out hooked up,
   force name passed through) so dl_activate sees identical state. */
static void dlp_enter_drain(dlp_rec_t *r){
    /* o200 B15: the kmemset below must NOT wipe the B11 bounce state
       armed at submit (dl_bounce/dl_btag/dl_bbuf/dl_bcap/dl_boff) --
       it did, silently reverting every pump download to the pre-B11
       direct disk-write path (run9 wedge) and zeroing dl_btag
       (run14's tag=0 started line). Save/restore across it. */
    u8 *bb = r->d.dl_bbuf; u32 bc = r->d.dl_bcap; u64 bo = r->d.dl_boff;
    u32 bl = r->d.dl_blen; bool bn = r->d.dl_bounce; int bt = r->d.dl_btag;
    /* o215 F2: the kmemset also wipes the resume state armed at submit
       (dl_path = kept partial, dl_resumed, dl_resume_from). Without
       it dl_activate treats a 206 as a fresh download and dl_finish
       renames to big-1.bin instead of appending (run3 B3). Save and
       restore the resume state the same way. */
    char rpath[176]; u32 rk = 0;
    while (r->d.dl_path[rk] && rk + 1 < sizeof(rpath)) { rpath[rk] = r->d.dl_path[rk]; rk++; }
    rpath[rk] = 0;
    bool rres = r->d.dl_resumed; u64 rfrom = r->d.dl_resume_from;
    kmemset(&r->d, 0, sizeof(r->d));
    r->d.dl_bbuf = bb; r->d.dl_bcap = bc; r->d.dl_boff = bo;
    r->d.dl_blen = bl; r->d.dl_bounce = bn; r->d.dl_btag = bt;
    r->d.dl_seq = r->tag; /* o200 pump-race: identity survives the drain kmemset */
    { u32 k = 0; while (rpath[k] && k + 1 < sizeof(r->d.dl_path)) { r->d.dl_path[k] = rpath[k]; k++; } r->d.dl_path[k] = 0; }
    r->d.dl_resumed = rres; r->d.dl_resume_from = rfrom;
    r->d.rec_mode = true;
    r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
    r->d.sink = r->sink; r->d.ctx = r->sink_ctx;
    r->d.req_host = r->host; r->d.req_path = r->req_path;
    r->d.cap_buf = 0; r->d.cap_cap = 0; r->d.cap_len = 0; r->d.cap_over = false;
    r->d.dl_out = &r->dl;
    r->d.dl_force_name = r->force ? r->force_name : (const char *)0;
    r->d.dl_active = false; r->d.dl_forced = false;
    r->d.dl_fname[0] = 0;
    /* o215 F2: do NOT clear dl_path for a resumed transfer -- it is the
       kept partial, and dl_activate/dl_finish need it to append instead
       of renaming. Fresh downloads keep an empty path (dl_finish picks
       a name via dl_pick_path). */
    if (!r->d.dl_resumed) r->d.dl_path[0] = 0;
    r->d.dl_off = 0; r->d.dl_open = false; r->d.dl_failed = false;
    http_consumed = 0;
}
/* Tear the active connection down (FIN best-effort, no wait) and free
   the slot. Caller holds net_rx_lock. Mirrors anet_teardown_locked. */
static void dlp_teardown_locked(dlp_rec_t *r){
    if (r->slot < 0) return;
    pool_forget(r->slot);   /* o207-fix: slot dies here; never leave a dangling pool entry pointing at it */
    int sv = tc_cur; tc_cur = r->slot;
    if (tc.active && tc.state == 2 && !tc.rst_got) tcp_send(TF_FIN | TF_ACK, 0, 0);
    tc_cur = sv;
    kmemset(&tc_slots[r->slot], 0, sizeof(tconn_t));
    r->slot = -1;
}
static void dlp_finish_locked(dlp_rec_t *r, int done){
    serial_text("[NET] http "); serial_text(r->d.code); serial_text(" bytes=");
    { char nb[24]; int nn = 0; u64 v = r->d.delivered;
      if (!v) nb[nn++] = '0';
      char t[24]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
      while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
    serial_text("\r\n");
    /* o207: a successful keep-alive-eligible transfer returns its
       slot to the pool (no FIN); failures and cancels tear down. */
    bool keep = false;
    if (done == 1 && r->slot > 0 && http_drain_complete(&r->d) && !r->d.rec_conn_close && !r->d.bad) {
        int sv = tc_cur; tc_cur = r->slot;
        /* o218-drain: never pool with bytes still buffered past the body. */
        keep = tc.active && tc.state == 2 && !tc.rst_got && !tc.fin_got && tcp_rxlen == 0;
        tc_cur = sv;
    }
    if (keep) {
        pool_keep(r->slot, r->host, r->dst_ip, r->dst_port);
        r->slot = -1;
    } else {
        dlp_teardown_locked(r);
    }
    r->done = done; r->phase = DLP_PHASE_DONE;
}
static void dlp_fail_locked(dlp_rec_t *r){
    serial_text("[DLP] fail tag="); dlp_hex32((u32)r->tag);
    serial_text(" phase="); dlp_hex32((u32)r->phase); serial_text("\r\n");
    dlp_finish_locked(r, -1);
}
static void dlp_cancel_locked(dlp_rec_t *r){
    serial_text("[DLP] cancel tag="); dlp_hex32((u32)r->tag); serial_text("\r\n");
    dlp_finish_locked(r, -2);
}
/* Cancel finalization: remove the partial file and mark the result
   failed (the browser record shows status "cancelled" via done=-2).
   Runs in Part C, outside the locks (fs ops). Mirrors dl_finish. */
static void dl_cancel_finish(http_drain_t *d){
    if (!d->dl_out) return;
    /* o215: KEEP the partial file for resume (no unlink). The on-disk
       prefix is dl_boff bytes -- the bounce holds unflushed bytes
       that Part C drops on cancel, so dl_off overstates it. Report
       the true on-disk size; register the kept entry only when a
       real partial exists. Resumable only when the bytes on disk are
       the raw file bytes (no Content-Encoding in play). */
    u64 ondisk = 0; bool isdir = false;
    bool have_partial = d->dl_path[0] && fs_path_info64(d->dl_path, &isdir, &ondisk) && !isdir && ondisk > 0;
    if (have_partial) dlp_kept_set(d->dl_path, d->gz_enc == 0);
    d->dl_out->bytes = have_partial ? ondisk : d->dl_off;
    d->dl_out->status = d->rec_status;
    d->dl_out->total = d->gz_decoded ? d->gz_decoded
        : (d->has_content_len ? d->content_len + (d->dl_resumed ? d->dl_resume_from : 0) : 0);
    d->dl_out->has_total = d->has_content_len || d->gz_decoded != 0;
    d->dl_out->failed = true;
    serial_text("[DOWNLOAD] cancelled name="); serial_text(dl_basename(d->dl_path));
    serial_text(" bytes="); dl_put_u64(d->dl_out->bytes);
    serial_text(have_partial ? " partial kept\r\n" : "\r\n");
}
int net_dl_submit(const char *url, const char *force_name, bool is_nav, http_sink_fn sink, void *sink_ctx){
    if (!present || !url) return -1;
    if (!(url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]==':'&&url[5]=='/'&&url[6]=='/')) return -1;
    dlp_ensure();
    /* o215: resume lookup -- lock-free here (fs_path_info64 sleeps,
       so it must run before net_rx_lock). Candidate name: the forced
       name when given, else the URL tail (same rule dl_activate
       uses). A kept partial resumes only when the table says its
       bytes are raw; a kept but non-resumable (decoded-gzip) partial
       is unlinked so the fresh download reuses the clean name. */
    char resume_path[176]; u64 resume_from = 0; bool do_resume = false;
    {
        char cname[128]; cname[0] = 0;
        if (force_name && force_name[0]) dl_sanitize(force_name, cname, sizeof(cname));
        else dl_url_name(url, cname, sizeof(cname));
        if (cname[0]) {
            u32 o = 0; const char *pre = "/DOWNLOADS/";
            while (*pre && o + 1 < sizeof(resume_path)) resume_path[o++] = *pre++;
            u32 k = 0; while (cname[k] && o + 1 < sizeof(resume_path)) resume_path[o++] = cname[k++];
            resume_path[o] = 0;
            bool resumable = false;
            if (dlp_kept_get(resume_path, &resumable)) {
                if (resumable) {
                    bool isdir = false; u64 sz = 0;
                    if (fs_path_info64(resume_path, &isdir, &sz) && !isdir && sz > 0) {
                        resume_from = sz; do_resume = true;
                    }
                } else {
                    fs_unlink(resume_path);
                    dlp_kept_drop(resume_path);
                }
            }
        } else resume_path[0] = 0;
    }
    net_rx_lock();
    int freei = -1;
    for (int i = 0; i < DLP_MAX; i++) if (!dlp_tab[i].used) { freei = i; break; }
    if (freei < 0) { net_rx_unlock(); return -1; }
    dlp_rec_t *r = &dlp_tab[freei];
    kmemset(r, 0, sizeof(*r));
    r->used = true;
    /* o200 B11: bounce working copy (the heap buffer itself lives
       in the static dlp_bb owner arrays and is reused across
       downloads in this slot). */
    r->d.dl_bounce = true; r->d.dl_btag = freei;
    r->d.dl_bbuf = dlp_bb[freei]; r->d.dl_bcap = dlp_bb_cap[freei];
    r->d.dl_blen = 0; r->d.dl_boff = 0;
    dlp_copy(r->url, url, sizeof(r->url));
    r->force = (force_name != 0);
    if (force_name) dlp_copy(r->force_name, force_name, sizeof(r->force_name));
    r->is_nav = is_nav;
    r->sink = sink ? sink : dl_null_sink; r->sink_ctx = sink_ctx;
    r->slot = -1; r->pool_slot = -1;
    r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
    r->qseq = dlp_qseq++;
    /* o200 pump-race: the observable tag is the per-boot monotonic
       sequence, not the slot index. Slots recycle within a boot, so
       a slot-index tag makes two downloads share one identity
       (o200 run1/2/3: D1 and D2 both printed tag=0). */
    r->tag = (int)r->qseq;
    if (do_resume) {
        r->d.dl_resumed = true; r->d.dl_resume_from = resume_from;
        u32 k = 0; while (resume_path[k] && k + 1 < sizeof(r->d.dl_path)) { r->d.dl_path[k] = resume_path[k]; k++; }
        r->d.dl_path[k] = 0;
    }
    r->prog_mark = DLP_PROG_STEP;
    /* phase is set LAST: Part A reads records without net_rx_lock and
       only acts on phase==RESOLVE, so a half-submitted record (phase
       still QUEUED=0) is always skipped. */
    r->phase = DLP_PHASE_RESOLVE;
    net_rx_unlock();
    serial_text("[DLP] submit tag="); dlp_hex32((u32)r->tag);
    serial_text(is_nav ? " nav " : " file ");
    serial_text(url);
    if (do_resume) { serial_text(" resume="); dl_put_u64(resume_from); }
    serial_text("\r\n");
    return r->tag;
}
void net_dl_cancel_tag(int tag){
    /* o200 pump-race: tag is a per-boot sequence, not a slot index --
       resolve by scan (anet pattern), so a stale tag can never hit a
       later download that recycled the slot. */
    if (tag < 0) return;
    dlp_ensure();
    net_rx_lock();
    for (int i = 0; i < DLP_MAX; i++) {
        dlp_rec_t *r = &dlp_tab[i];
        if (r->used && r->tag == tag && !r->done) r->cancel = true;
    }
    net_rx_unlock();
}
bool net_dl_query(int tag, u64 *bytes_out, u64 *total_out, bool *has_total_out, char *path_out, int path_cap){
    /* o200 pump-race: tag is a per-boot sequence, not a slot index --
       resolve by scan (anet pattern). */
    if (tag < 0) return false;
    dlp_ensure();
    net_rx_lock();
    dlp_rec_t *r = 0;
    for (int i = 0; i < DLP_MAX; i++)
        if (dlp_tab[i].used && dlp_tab[i].tag == tag) { r = &dlp_tab[i]; break; }
    if (!r) { net_rx_unlock(); return false; }
    if (bytes_out) *bytes_out = r->d.dl_active ? r->d.dl_off : 0;
    if (total_out) *total_out = r->d.has_content_len ? r->d.content_len : 0;
    if (has_total_out) *has_total_out = r->d.has_content_len;
    if (path_out && path_cap > 0) {
        if (r->d.dl_active) dlp_copy(path_out, r->d.dl_path, (u32)path_cap);
        else path_out[0] = 0;
    }
    net_rx_unlock();
    return true;
}
bool net_dl_take_done(int *tag_out, int *done_out, dl_result_t *dl_out, bool *is_nav_out,
                      char *url_out, int url_cap, int *status_out, char *location_out, int location_cap){
    dlp_ensure();
    net_rx_lock();
    u64 best = ~(u64)0; int bi = -1;
    for (int i = 0; i < DLP_MAX; i++) {
        dlp_rec_t *r = &dlp_tab[i];
        if (r->used && r->done && r->finish_done && r->qseq < best) { best = r->qseq; bi = i; }
    }
    if (bi < 0) { net_rx_unlock(); return false; }
    dlp_rec_t *r = &dlp_tab[bi];
    if (tag_out) *tag_out = r->tag;
    if (done_out) *done_out = r->done;
    if (dl_out) *dl_out = r->dl;
    if (is_nav_out) *is_nav_out = r->is_nav;
    if (url_out && url_cap > 0) dlp_copy(url_out, r->url, (u32)url_cap);
    if (status_out) *status_out = r->d.rec_status;
    if (location_out && location_cap > 0) dlp_copy(location_out, r->d.rec_location, (u32)location_cap);
    u8 *gz = r->d.gz_buf;   /* o209: freed after unlock (no heap work under the lock) */
    kmemset(r, 0, sizeof(*r));
    net_rx_unlock();
    if (gz) kfree(gz);
    return true;
}
bool net_dl_pending(void){
    dlp_ensure();
    net_rx_lock();
    bool p = false;
    for (int i = 0; i < DLP_MAX; i++) if (dlp_tab[i].used) { p = true; break; }
    net_rx_unlock();
    return p;
}
void net_dl_pump(void){
    if (!present) return;
    dlp_ensure();
    u64 now = sched_ticks_count();
    /* Part A: DNS, lock-free (dns_resolve_locked may sleep inside
       udp_exchange). Write-back happens under net_rx_lock with a
       re-check, like the WS/media pumps. */
    for (int i = 0; i < DLP_MAX; i++) {
        dlp_rec_t *r = &dlp_tab[i];
        if (!r->used || r->phase != DLP_PHASE_RESOLVE || r->resolved) continue;
        if (!dlp_parse_url(r)) {
            net_rx_lock();
            if (r->used && r->phase == DLP_PHASE_RESOLVE && !r->resolved) r->dns_fail = true;
            net_rx_unlock();
            continue;
        }
        u32 ip = 0; bool ok = false;
        /* o207: pool hint first -- skip DNS when an entry exists. */
        if (pool_peek(r->host, r->dst_port, &ip)) { ok = true; r->pool_slot = 1; }
        else if (host_is_ip(r->host, &ip)) ok = true;
        else ok = dns_resolve_locked(r->host, &ip);
        net_rx_lock();
        if (r->used && r->phase == DLP_PHASE_RESOLVE && !r->resolved) {
            if (ok) { r->dst_ip = ip; r->resolved = true; r->dns_fail = false; }
            else r->dns_fail = true;
        }
        net_rx_unlock();
    }
    /* o207 Part A: pool hint (lock-free read; authoritative lookup
       runs under net_busy in Part B). */
    for (int i = 0; i < DLP_MAX; i++) {
        dlp_rec_t *r = &dlp_tab[i];
        if (!r->used || r->phase != DLP_PHASE_RESOLVE || !r->resolved) continue;
        u32 pip = 0;
        if (pool_peek(r->host, r->dst_port, &pip)) r->pool_slot = 1;
    }
    /* Part B: the line. Try-take net_busy; a busy line means skip this
       beat (a sync transfer or an LX op owns it), never wait. */
    if (__sync_lock_test_and_set(&net_busy, 1)) return;
    net_rx_lock();
    net_dbg_where = 0xB0;
    net_poll();
    now = sched_ticks_count();
    /* Cancel sweep first: a record cancelled while queued / resolving /
       connecting / draining is torn down before any other record
       advances in this beat. */
    for (int i = 0; i < DLP_MAX; i++) {
        dlp_rec_t *r = &dlp_tab[i];
        if (!r->used || r->done || !r->cancel) continue;
        net_dbg_where = 0xB1;
        dlp_cancel_locked(r);
    }
    for (int i = 0; i < DLP_MAX; i++) {
        dlp_rec_t *r = &dlp_tab[i];
        if (!r->used || r->done) continue;
        if (r->phase == DLP_PHASE_RESOLVE) {
            if (r->dns_fail) { dlp_fail_locked(r); continue; }
            if (!r->resolved) continue;
            /* o207 Part B: authoritative pool lookup (under net_busy).
               A hit skips the connect entirely: the slot is already
               ESTABLISHED and validated by pool_lookup. */
            int pslot = -1;
            if (r->pool_slot >= 0) {
                u32 pip = 0;
                int ps = pool_lookup(r->host, r->dst_port, &pip);
                if (ps >= 0 && pip == r->dst_ip) pslot = ps;
            }
            if (pslot >= 0) {
                r->slot = pslot; r->attempt = 0; r->attempt_dl = 0;
                r->deadline = now + 12000; r->last_data_tick = now; r->last_len = 0;
                r->phase = DLP_PHASE_SEND; r->req_sent = false; r->resend_done = false;
                serial_text("[POOL] dlp reuse host="); serial_text(r->host); serial_text("\r\n");
            } else {
            int slot = net_tcp_slot_alloc();
            if (slot < 0) continue;   /* slots busy: retry on a later beat, don't fail */
            int sv = tc_cur; tc_cur = slot;
            tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = r->dst_ip; tc.dst_port = r->dst_port;
            tc.src_port = tcp_sport_counter++; if (tcp_sport_counter > 60000) tcp_sport_counter = 50000;
            u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
            r->iss = iss; tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
            tcp_rxlen = 0; tc.fin_got = false; tc.rst_got = false;
            tcp_send(TF_SYN, 0, 0);
            tc_cur = sv;
            r->slot = slot; r->attempt = 0; r->attempt_dl = now + 250;
            r->deadline = now + 12000; r->last_data_tick = now; r->last_len = 0;
            r->phase = DLP_PHASE_CONNECT;
            }
        } else if (r->phase == DLP_PHASE_CONNECT) {
            int sv = tc_cur; tc_cur = r->slot;
            if (tc.state == 2) {
                r->phase = DLP_PHASE_SEND; r->req_sent = false; r->resend_done = false;
            } else if (tc.rst_got) {
                tc_cur = sv; dlp_fail_locked(r); continue;
            } else if (now >= r->attempt_dl) {
                if (++r->attempt >= 3) { tc_cur = sv; dlp_fail_locked(r); continue; }
                tc.snd_nxt = r->iss; tcp_send(TF_SYN, 0, 0); r->attempt_dl = now + 250;
            }
            tc_cur = sv;
        } else if (r->phase == DLP_PHASE_SEND) {
            int sv = tc_cur; tc_cur = r->slot;
            if (!r->req_sent) {
                char req[8192];
                u32 rn = dlp_build_req(r, req, sizeof(req));
                r->req_len = rn; r->req_seq = tc.snd_nxt;
                tcp_send(TF_PSH | TF_ACK, (const u8 *)req, rn);
                r->req_sent = true; r->send_dl = now + 200;
            } else if (!seq_before(tc.snd_una, r->req_seq + r->req_len) || tc.fin_got) {
                dlp_enter_drain(r);
                r->phase = DLP_PHASE_DRAIN;
            } else if (now >= r->send_dl && !r->resend_done) {
                char req[8192];
                u32 rn = dlp_build_req(r, req, sizeof(req));
                r->req_len = rn;
                tc.snd_nxt = r->req_seq; tcp_send(TF_PSH | TF_ACK, (const u8 *)req, rn);
                r->resend_done = true;
                dlp_enter_drain(r);
                r->phase = DLP_PHASE_DRAIN;
            }
            tc_cur = sv;
        } else if (r->phase == DLP_PHASE_DRAIN) {
            int sv = tc_cur; tc_cur = r->slot;
            for (int it = 0; it < 8; it++) {
                net_dbg_where = 0xD1;
                net_poll();
                u64 cb = http_consumed;
                net_dbg_where = 0xD2;
                http_drain(&r->d);
                u64 ca = http_consumed;
                if (ca != cb) { net_dbg_where = 0xD3; tcp_send(TF_ACK, 0, 0); }
                /* o200: progress beacon every 256 KiB of file bytes,
                   so the harness can watch parallel downloads rise. */
                if (r->d.dl_active && r->d.dl_off >= r->prog_mark) {
                    r->prog_mark += DLP_PROG_STEP;
                    serial_text("[DL] progress tag="); dlp_hex32((u32)r->tag);
                    serial_text(" name="); serial_text(r->d.dl_fname);
                    serial_text(" bytes="); dl_put_u64(r->d.dl_off);
                    serial_text(" total="); if (r->d.has_content_len) dl_put_u64(r->d.content_len + (r->d.dl_resumed ? r->d.dl_resume_from : 0)); else serial_text("?");
                    serial_text("\r\n");
                }
                if (ca == cb) break;
            }
            u64 cur = r->d.delivered + tcp_rxlen;
            if (cur != r->last_len) {
                r->last_len = cur; r->last_data_tick = now;
                /* o187: while a download is active and data keeps
                   arriving, push the deadline out another 120 s (a
                   3 MiB file at ~11 KiB/s needs ~285 s). Pages keep
                   the flat 120 s cap from CONNECT. */
                if (r->d.dl_active) r->deadline = now + 12000;
            }
            bool fin = tc.fin_got || tc.rst_got;
            bool stall = (cur > 0 && now - r->last_data_tick > 600);
            bool timeout = (now >= r->deadline);
            bool complete = http_drain_complete(&r->d);   /* o207: response done, no FIN wait */
            tc_cur = sv;
            net_dbg_where = 0xD4;
            if (r->d.bad) {
                dlp_fail_locked(r);
            } else if (complete || fin || stall || timeout) {
                /* o209: close-delimited page bodies end here; decode
                   now. A failed inflate sets d->bad, so ok goes false. */
                gz_maybe_finish(&r->d, true);
                bool ok = !r->d.bad && r->d.headers_done && (!r->d.has_content_len || r->d.chunked || r->d.delivered == r->d.content_len);
                if (ok) dlp_finish_locked(r, 1);
                else dlp_fail_locked(r);
            }
        }
    }
    net_dbg_where = 0xE1;
    net_rx_unlock();
    __sync_lock_release(&net_busy);
    /* Part C: download finalization (fs ops + sha final: outside both
       locks) and the cookie flush (dirty-only write-back). */
    /* o200 B11: flush bounce buffers first (fs_lock sleeps here are
       safe -- neither lock is held, so the tick runs). Cancelled /
       failed records drop the bounce (the partial file is unlinked
       by dl_cancel_finish / dl_finish below); in-flight and ok
       records write it out. A failed flush keeps the bytes for the
       next beat (backpressure via the bounce cap, not silent loss). */
    for (int i = 0; i < DLP_MAX; i++) {
        dlp_rec_t *r = &dlp_tab[i];
        if (!r->used || !r->d.dl_bounce || !r->d.dl_active) continue;
        if (r->done == -2 || r->done == -1) { r->d.dl_blen = 0; continue; }
        if (r->d.dl_resume_abandoned) {
            /* o215: the server answered 200 to a Range request: the
               stale partial must go before the fresh bytes land, so
               the restarted download reuses the same filename. Runs
               before the empty-bounce early-out (an empty restarted
               body still needs the stale file gone). */
            if (r->d.dl_path[0]) fs_unlink(r->d.dl_path);
            r->d.dl_resume_abandoned = false;
            r->d.dl_open = false;
        }
        if (r->d.dl_blen == 0) continue;
        if (!r->d.dl_path[0]) {
            /* o200 B13: resolve the deferred path (lock-free here). */
            if (!dl_pick_path(r->d.dl_fname, r->d.dl_path, sizeof(r->d.dl_path))) { r->d.dl_failed = true; continue; }
            u32 i = 0; while (r->d.dl_path[i] && i + 1 < sizeof(r->d.dl_out->path)) { r->d.dl_out->path[i] = r->d.dl_path[i]; i++; } r->d.dl_out->path[i] = 0;
        }
        if (!r->d.dl_open) {
            (void)fs_mkdir("/DOWNLOADS");
            if (!fs_create_file(r->d.dl_path, "", 0)) { r->d.dl_failed = true; continue; }
            r->d.dl_open = true;
        }
        if (!fs_write_range(r->d.dl_path, r->d.dl_boff, r->d.dl_bbuf, r->d.dl_blen)) {
            r->d.dl_failed = true;
            continue;
        }
        r->d.dl_boff += r->d.dl_blen;
        r->d.dl_blen = 0;
    }
    for (int i = 0; i < DLP_MAX; i++) {
        dlp_rec_t *r = &dlp_tab[i];
        if (!r->used || !r->done || r->finish_done) continue;
        if (r->d.dl_active) {
            if (r->done == 1) dl_finish(&r->d, (long)r->d.delivered);
            else if (r->done == -2) dl_cancel_finish(&r->d);
            else dl_finish(&r->d, -1);
        }
        r->finish_done = true;
    }
    cookie_flush_if_dirty();
    hsts_flush_if_dirty();   /* o213: same flush point as the cookie jar */
}


/* ---------------- init ---------------- */
static bool rtl8139_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t* dv = pci_device(i);
        if(!dv || dv->vendor != 0x10EC || dv->device != 0x8139 || !dv->bar_is_io[0]) continue;
        iobase = (u16)(dv->bars[0] & 0xFFFC);
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x0001 | 0x0004));  /* I/O + bus master */
        u64 rxp = pmm_alloc_frames(17);
        if(!rxp) return false;
        rx_ring = (u8*)(uptr)rxp;
        kmemset(rx_ring, 0, 17 * 4096);
        for(int k = 0; k < 4; k++){
            tx_phys[k] = pmm_alloc_frames(1);
            if(!tx_phys[k]) return false;
            tx_buf[k] = (u8*)(uptr)tx_phys[k];
        }
        outb(iobase + REG_CONFIG1, 0x00);            /* power on */
        outb(iobase + REG_CR, 0x10);                 /* reset */
        for(int spin = 0; spin < 100000 && (inb(iobase + REG_CR) & 0x10); spin++);
        outl(iobase + REG_RBSTART, (u32)rxp);
        outw(iobase + REG_IMR, 0x0000);              /* interrupts off: polling */
        outl(iobase + REG_RCR, 0x0000F88Eu);         /* 64K ring, wrap, accept bcast/mcast/match */
        rx_off = 0;
        outb(iobase + REG_CR, 0x0C);                 /* RE | TE */
        for(int k = 0; k < 6; k++) my_mac[k] = inb(iobase + REG_IDR + k);
        nic_tx = rtl_tx; nic_rx_poll = rtl_rx_poll; nic_name = "RTL8139";
        present = true;
        char ipstr[16]; net_format_ip(my_ip, ipstr);
        serial_text("[NET] rtl8139 io=0x"); serial_hex32(iobase);
        serial_text(" mac="); for(int k = 0; k < 6; k++){ u32 b = my_mac[k]; const char* hx = "0123456789abcdef"; char s[3] = { hx[b>>4], hx[b&15], 0 }; serial_text(s); if(k < 5) serial_text(":"); }
        serial_text(" ip="); serial_text(ipstr); serial_text("\r\n");
        return true;
    }
    return false;
}

/* ---------------- Intel e1000 (8254x) backend (O25) ----------------
   Legacy descriptor rings over MMIO BAR0, polled like the 8139.
   Covers QEMU's default "e1000" (82540EM, 8086:100E) and its 8254x
   siblings, which share this register/descriptor model.
   O36: the 82574L "e1000e" (8086:10D3) joins the same backend — its
   queue/MAC register map and legacy descriptors are identical for
   the polled single-queue path (RFCTL.EXTEN stays 0, IMS stays off);
   only the reported name differs. QEMU-verified against e1000e. */
#define E1_CTRL   0x0000
#define E1_STATUS 0x0008
#define E1_EERD   0x0014
#define E1_RCTL   0x0100
#define E1_TCTL   0x0400
#define E1_TIPG   0x0410
#define E1_RDBAL  0x2800
#define E1_RDBAH  0x2804
#define E1_RDLEN  0x2808
#define E1_RDH    0x2810
#define E1_RDT    0x2818
#define E1_TDBAL  0x3800
#define E1_TDBAH  0x3804
#define E1_TDLEN  0x3808
#define E1_TDH    0x3810
#define E1_TDT    0x3818
#define E1_MTA    0x5200
#define E1_RAL0   0x5400
#define E1_RAH0   0x5404
#define E1_NDESC  256

typedef struct { u64 addr; u16 len; u16 csum; u8 status; u8 errors; u16 special; } e1_rxdesc_t;
typedef struct { u64 addr; u16 len; u8 cso; u8 cmd; u8 status; u8 css; u16 special; } e1_txdesc_t;

static uptr e1_mmio;
static e1_rxdesc_t* e1_rxd;
static e1_txdesc_t* e1_txd;
static u8* e1_rxbufs;              /* E1_NDESC x 2048, contiguous */
static u8* e1_txbuf;               /* one 2048 B staging frame */
static u64 e1_txbuf_phys;
static u32 e1_rx_tail;             /* last descriptor handed to HW */

static inline u32 e1_r(u32 off){ return *(volatile u32*)(e1_mmio + off); }
static inline void e1_w(u32 off, u32 v){ *(volatile u32*)(e1_mmio + off) = v; }

static bool e1_tx(const u8* frame, u32 len){
    if(len > 1514) return false;
    kmemcpy(e1_txbuf, frame, len);
    u32 idx = e1_r(E1_TDT);
    e1_txdesc_t* d = &e1_txd[idx];
    d->addr = e1_txbuf_phys; d->len = (u16)len; d->cso = 0;
    d->cmd = 0x0B;                             /* EOP | IFCS | RS */
    d->status = 0; d->css = 0; d->special = 0;
    e1_w(E1_TDT, (idx + 1) & (E1_NDESC - 1));
    for(int spin = 0; spin < 200000; spin++)
        if(d->status & 1) return true;         /* DD */
    return true;                               /* best effort, like the 8139 */
}

static void e1_rx_poll(void){
    int guard = 0;
    for(;;){
        u32 idx = (e1_rx_tail + 1) & (E1_NDESC - 1);
        e1_rxdesc_t* d = &e1_rxd[idx];
        if(!(d->status & 1)) return;           /* DD clear: nothing more */
        if(++guard > 96) return;
        u32 plen = d->len;
        if(plen >= 18 && plen <= 1604){
            kmemcpy(pkt_buf, e1_rxbufs + (uptr)idx * 2048, plen);
            handle_packet(pkt_buf, plen);
        }
        d->status = 0;
        e1_rx_tail = idx;
        e1_w(E1_RDT, idx);
    }
}

static bool e1000_init(void){
    static const u16 ids[] = { 0x100E, 0x100F, 0x1010, 0x1075, 0x1076, 0x1077, 0x1078, 0x10D3 };
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t* dv = pci_device(i);
        if(!dv || dv->vendor != 0x8086 || dv->bar_is_io[0]) continue;
        bool match = false;
        for(u32 k = 0; k < sizeof(ids) / sizeof(ids[0]); k++) if(dv->device == ids[k]) match = true;
        if(!match) continue;
        e1_mmio = (uptr)(dv->bars[0] & 0xFFFFFFF0u);
        if(!e1_mmio) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x0002 | 0x0004));  /* MEM + bus master */
        e1_w(E1_CTRL, e1_r(E1_CTRL) | (1u << 26));            /* RST */
        for(int spin = 0; spin < 1000000; spin++) if(!(e1_r(E1_CTRL) & (1u << 26))) break;
        e1_w(0x00D0, 0);                                       /* IMS: interrupts off */
        /* MAC: receive address registers first, EEPROM as fallback. */
        u32 ral = e1_r(E1_RAL0), rah = e1_r(E1_RAH0);
        if((rah & (1u << 31)) && (ral || (rah & 0xFFFF))){
            my_mac[0] = (u8)ral; my_mac[1] = (u8)(ral >> 8); my_mac[2] = (u8)(ral >> 16); my_mac[3] = (u8)(ral >> 24);
            my_mac[4] = (u8)rah; my_mac[5] = (u8)(rah >> 8);
        } else {
            for(int wdi = 0; wdi < 3; wdi++){
                e1_w(E1_EERD, 1u | ((u32)wdi << 8));           /* START | addr */
                u32 v = 0;
                for(int spin = 0; spin < 100000; spin++){ v = e1_r(E1_EERD); if(v & 0x10) break; }
                u16 word = (u16)(v >> 16);
                my_mac[2 * wdi] = (u8)word; my_mac[2 * wdi + 1] = (u8)(word >> 8);
            }
        }
        for(int k = 0; k < 128; k++) e1_w(E1_MTA + 4 * k, 0);
        /* RX ring: 1 frame of descriptors + 128 frames of buffers. */
        u64 rxdp = pmm_alloc_frames(1);
        u64 rxbp = pmm_alloc_frames(128);
        u64 txdp = pmm_alloc_frames(1);
        u64 txbp = pmm_alloc_frames(1);
        if(!rxdp || !rxbp || !txdp || !txbp) return false;
        e1_rxd = (e1_rxdesc_t*)(uptr)rxdp;
        e1_txd = (e1_txdesc_t*)(uptr)txdp;
        e1_rxbufs = (u8*)(uptr)rxbp;
        e1_txbuf = (u8*)(uptr)txbp; e1_txbuf_phys = txbp;
        kmemset(e1_rxd, 0, 4096); kmemset(e1_txd, 0, 4096);
        for(int k = 0; k < E1_NDESC; k++) e1_rxd[k].addr = rxbp + (u64)k * 2048;
        e1_w(E1_RDBAL, (u32)rxdp); e1_w(E1_RDBAH, (u32)(rxdp >> 32));
        e1_w(E1_RDLEN, E1_NDESC * 16);
        e1_w(E1_RDH, 0); e1_w(E1_RDT, E1_NDESC - 1);
        e1_rx_tail = E1_NDESC - 1;
        e1_w(E1_RCTL, (1u << 1) | (1u << 15) | (1u << 26));   /* EN | BAM | SECRC; BSIZE=2048 */
        /* TX ring. */
        e1_w(E1_TDBAL, (u32)txdp); e1_w(E1_TDBAH, (u32)(txdp >> 32));
        e1_w(E1_TDLEN, E1_NDESC * 16);
        e1_w(E1_TDH, 0); e1_w(E1_TDT, 0);
        e1_w(E1_TIPG, 10u | (10u << 10) | (10u << 20));
        e1_w(E1_TCTL, (1u << 1) | (1u << 3) | (0x0Fu << 4) | (0x40u << 12));  /* EN | PSP | CT | COLD */
        e1_w(E1_CTRL, e1_r(E1_CTRL) | (1u << 6) | (1u << 5));  /* SLU | ASDE: link up */
        nic_tx = e1_tx; nic_rx_poll = e1_rx_poll; nic_name = dv->device == 0x10D3 ? "Intel e1000e" : "Intel e1000";
        present = true;
        char ipstr[16]; net_format_ip(my_ip, ipstr);
        serial_text("[NET] e1000 dev=0x"); serial_hex32(dv->device);
        serial_text(" mac="); for(int k = 0; k < 6; k++){ u32 b = my_mac[k]; const char* hx = "0123456789abcdef"; char s[3] = { hx[b>>4], hx[b&15], 0 }; serial_text(s); if(k < 5) serial_text(":"); }
        serial_text(" ip="); serial_text(ipstr); serial_text("\r\n");
        return true;
    }
    return false;
}

/* ---------------- virtio-net backend (O25) ----------------
   Legacy virtio transport (shared core in virtio.c): queue 0 is
   RX (buffers pre-posted as hdr+data descriptor pairs), queue 1
   is TX (single-flight chains via virtio_submit_wait). */
#include "virtio.h"

#define VNET_HDR 10               /* no MRG_RXBUF negotiated */

typedef struct {
    u16 io;
    vring_t rxq, txq;
    u8 *rx_bufs;                  /* qsize x 2048 */
    u8 *rx_hdrs;                  /* qsize x header (10 legacy / 12 modern) */
    u8 tx_hdr[16] __attribute__((aligned(16)));   /* modern TX uses a 12-byte v1 header (o137 experiment) */
    u8 tx_stage[2048] __attribute__((aligned(16)));
    u32 nbuf;
    bool modern;                  /* modern (1.x) transport, dev 0x1041 */
    virtio_modern_t mod;
    u16 rx_ntf, tx_ntf;           /* per-queue notify offsets (modern) */
} vnet_t;
static vnet_t vn;

static inline void vnet_notify(u16 q){
    if(vn.modern) virtio_modern_notify(&vn.mod, q == 0 ? vn.rx_ntf : vn.tx_ntf, q);
    else outw((u16)(vn.io + VIO_QUEUE_NOTIFY), q);
}
static inline u32 vnet_hlen(void){
    /* o137 (proven by pcap + RX dump): QEMU's modern device uses a
       12-byte virtio-net header in both directions (used len = 12 +
       framelen; frame data starts 2 bytes into the data buffer when the
       header descriptor is 10). Legacy uses the 10-byte header. */
    return vn.modern ? 12 : VNET_HDR;
}

static void vnet_post(u32 bi){
    vring_desc_t *ds = vn.rxq.desc;
    u32 hl = vnet_hlen();
    u32 head = bi * 2;
    ds[head].addr = (u64)(uptr)(vn.rx_hdrs + bi * hl);
    ds[head].len = hl;
    ds[head].flags = VRING_DESC_F_NEXT | VRING_DESC_F_WRITE;
    ds[head].next = (u16)(head + 1);
    ds[head + 1].addr = (u64)(uptr)(vn.rx_bufs + bi * 2048);
    ds[head + 1].len = 2048;
    ds[head + 1].flags = VRING_DESC_F_WRITE;
    ds[head + 1].next = 0;
    vn.rxq.avail_ring[vn.rxq.avail_pos % vn.rxq.size] = (u16)head;
    __asm__ volatile("mfence" ::: "memory");
    vn.rxq.avail_pos++;
    *vn.rxq.avail_idx = vn.rxq.avail_pos;
}

static void vnet_rx_poll(void){
    int guard = 0;
    while(*vn.rxq.used_idx != vn.rxq.used_pos){
        if(++guard > 96) return;
        u32 slot = vn.rxq.used_pos % vn.rxq.size;
        u32 head = vn.rxq.used_elems[2 * slot];
        u32 len = vn.rxq.used_elems[2 * slot + 1];
        vn.rxq.used_pos++;
        u32 bi = head / 2;
        u32 hl = vnet_hlen();
        if(bi < vn.nbuf && len > hl && len <= 2048 + hl){
            u32 plen = len - hl;
            kmemcpy(pkt_buf, vn.rx_bufs + bi * 2048, plen);
            handle_packet(pkt_buf, plen);
        }
        vnet_post(bi < vn.nbuf ? bi : 0);
        vnet_notify(0);
    }
}

static bool vnet_tx(const u8 *frame, u32 len){
    if(len > 1514) return false;
    /* o137: QEMU's modern device consumes a 12-byte TX header (v1);
       legacy uses 10. See vnet_hlen. */
    u32 hlen = vn.modern ? 12 : VNET_HDR;
    for(u32 i = 0; i < hlen; i++) vn.tx_hdr[i] = 0;
    kmemcpy(vn.tx_stage, frame, len);
    vring_desc_t *ds = vn.txq.desc;
    ds[0].addr = (u64)(uptr)vn.tx_hdr; ds[0].len = hlen;
    ds[0].flags = VRING_DESC_F_NEXT; ds[0].next = 1;
    ds[1].addr = (u64)(uptr)vn.tx_stage; ds[1].len = len;
    ds[1].flags = 0; ds[1].next = 0;
    if(vn.modern) return virtio_modern_submit_wait(&vn.mod, vn.tx_ntf, 1, &vn.txq) >= 0;
    return virtio_submit_wait(vn.io, 1, &vn.txq) >= 0;
}

static bool virtio_net_init_legacy(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || dv->vendor != 0x1AF4 || dv->device != 0x1000) continue;
        device_t shim;                 /* the virtio core works on device_t */
        for(u32 k = 0; k < sizeof(shim); k++) ((u8*)&shim)[k] = 0;
        shim.bus = DEV_BUS_PCI; shim.pci_bus = dv->bus; shim.pci_dev = dv->dev; shim.pci_func = dv->func;
        shim.vendor_id = dv->vendor; shim.device_id = dv->device;
        u16 io = virtio_io_base(&shim, 0x1000);
        if(!io) continue;
        vn.io = io;
        virtio_reset(io);
        virtio_status_set(io, VIO_ACK);
        virtio_status_set(io, VIO_DRIVER);
        u32 feats = virtio_host_features(io);
        virtio_guest_features(io, feats & (1u << 5));        /* VIRTIO_NET_F_MAC only */
        if(!virtio_queue_init(io, 0, &vn.rxq)) return false;
        if(!virtio_queue_init(io, 1, &vn.txq)) return false;
        /* Each posted RX buffer spends TWO descriptors (hdr + data)
           and the table holds qsize entries in total. */
        vn.nbuf = vn.rxq.size / 2;
        u64 bp = pmm_alloc_frames((vn.nbuf * 2048) / 4096);
        u64 hp = pmm_alloc_frames(1);
        if(!bp || !hp) return false;
        vn.rx_bufs = (u8*)(uptr)bp;
        vn.rx_hdrs = (u8*)(uptr)hp;
        virtio_config_read(io, 0, my_mac, 6);
        virtio_status_set(io, VIO_DRIVER_OK);
        for(u32 bi = 0; bi < vn.nbuf; bi++) vnet_post(bi);
        vnet_notify(0);
        nic_tx = vnet_tx; nic_rx_poll = vnet_rx_poll; nic_name = "virtio-net";
        present = true;
        char ipstr[16]; net_format_ip(my_ip, ipstr);
        serial_text("[NET] virtio-net io=0x"); serial_hex32(io);
        serial_text(" mac="); for(int k = 0; k < 6; k++){ u32 b = my_mac[k]; const char* hx = "0123456789abcdef"; char s[3] = { hx[b>>4], hx[b&15], 0 }; serial_text(s); if(k < 5) serial_text(":"); }
        serial_text(" ip="); serial_text(ipstr); serial_text("\r\n");
        return true;
    }
    return false;
}

/* Modern (1.x) virtio-net (o137): device 0x1041, MMIO common/notify
   caps via the shared virtio.c layer. Queue/buffer logic, RX poll
   and TX staging are the same as the legacy path; only the
   transport (feature negotiation, queue programming, notify, device
   config) differs. */
static bool virtio_net_init_modern(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || dv->vendor != 0x1AF4 || dv->device != 0x1041) continue;
        if(!virtio_modern_caps(dv, &vn.mod)) continue;
        vn.modern = true;
        virtio_modern_begin(&vn.mod);
        u64 feats = virtio_modern_host_features(&vn.mod);
        virtio_modern_guest_features(&vn.mod, feats & ((1ull << 32) | (1ull << 5)));  /* VERSION_1 + MAC */
        if(!virtio_modern_features_ok(&vn.mod)) return false;
        if(!virtio_modern_queue_init(&vn.mod, 0, &vn.rxq, &vn.rx_ntf)) return false;
        if(!virtio_modern_queue_init(&vn.mod, 1, &vn.txq, &vn.tx_ntf)) return false;
        vn.nbuf = vn.rxq.size / 2;
        u64 bp = pmm_alloc_frames((vn.nbuf * 2048) / 4096);
        u64 hp = pmm_alloc_frames(1);
        if(!bp || !hp) return false;
        vn.rx_bufs = (u8*)(uptr)bp;
        vn.rx_hdrs = (u8*)(uptr)hp;
        virtio_modern_config_read(&vn.mod, 0, my_mac, 6);
        virtio_modern_driver_ok(&vn.mod);
        for(u32 bi = 0; bi < vn.nbuf; bi++) vnet_post(bi);
        vnet_notify(0);
        nic_tx = vnet_tx; nic_rx_poll = vnet_rx_poll; nic_name = "virtio-net";
        present = true;
        char ipstr[16]; net_format_ip(my_ip, ipstr);
        serial_text("[NET] virtio-net modern dev=0x1041");
        serial_text(" mac="); for(int k = 0; k < 6; k++){ u32 b = my_mac[k]; const char* hx = "0123456789abcdef"; char s[3] = { hx[b>>4], hx[b&15], 0 }; serial_text(s); if(k < 5) serial_text(":"); }
        serial_text(" ip="); serial_text(ipstr); serial_text("\r\n");
        return true;
    }
    return false;
}

/* Legacy first (transitional devices expose both transports and the
   legacy path is the proven one), modern second. */
static bool virtio_net_init(void){
    if(virtio_net_init_legacy()) return true;
    return virtio_net_init_modern();
}

/* ---------------- DHCP client (O38, gap-audit P0) ----------------
   Runs inside net_init, BEFORE the APIC timer starts: waits are
   spin-counted net_poll loops, never ticks. DISCOVER -> OFFER ->
   REQUEST -> ACK; applies address/mask/gateway/DNS/lease. Any
   failure keeps the compiled-in statics (10.0.2.15/24 etc.). */
static u8 dhcp_buf[1024];
static u32 dhcp_xid_v;

static bool dhcp_tx(u8 mtype, u32 req_ip, u32 server_id){
    static u8 fr[360];
    u8 *b = fr + 42;                       /* BOOTP body after eth+ip+udp */
    kmemset(fr, 0, sizeof(fr));
    b[0] = 1; b[1] = 1; b[2] = 6; b[3] = 0;
    put32(b + 4, dhcp_xid_v);
    put16(b + 10, 0x8000);                 /* broadcast flag */
    kmemcpy(b + 28, my_mac, 6);
    put32(b + 236, 0x63825363u);
    u32 o = 240;
    b[o++] = 53; b[o++] = 1; b[o++] = mtype;
    if(mtype == 3){
        b[o++] = 50; b[o++] = 4; put32(b + o, req_ip); o += 4;
        b[o++] = 54; b[o++] = 4; put32(b + o, server_id); o += 4;
    }
    b[o++] = 55; b[o++] = 4; b[o++] = 1; b[o++] = 3; b[o++] = 6; b[o++] = 51;
    b[o++] = 255;
    while(o < 300) b[o++] = 0;             /* pad to the classic 300 B */
    u8 *u = fr + 34;
    put16(u + 0, 68); put16(u + 2, 67); put16(u + 4, (u16)(8 + o)); put16(u + 6, 0);
    u8 *ip = fr + 14;
    ip[0] = 0x45; ip[1] = 0;
    put16(ip + 2, (u16)(20 + 8 + o));
    put16(ip + 4, ip_id_counter++);
    put16(ip + 6, 0);
    ip[8] = 64; ip[9] = 17;
    put32(ip + 12, 0); put32(ip + 16, 0xFFFFFFFFu);
    put16(ip + 10, ip_checksum(ip, 20));
    static const u8 bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    /* eth_send wants just the frame payload; rebuild via nic directly:
       eth header is prepended by eth_send from dst/type. Our fr layout
       assumed hand-rolled headers, so send the IP packet onward: */
    (void)fr;
    return eth_send(bcast, 0x0800, ip, 20 + 8 + o);
}

/* Parse a BOOTP reply in dhcp_buf; returns the DHCP message type
   (53) or 0. Fills the out-params it finds (0 = absent). */
static int dhcp_parse(u32 n, u32 *yiaddr, u32 *mask, u32 *gw, u32 *dns, u32 *srv, u32 *lease){
    if(n < 240) return 0;
    const u8 *b = dhcp_buf;
    if(b[0] != 2) return 0;
    if(get32(b + 4) != dhcp_xid_v) return 0;
    if(get32(b + 236) != 0x63825363u) return 0;
    *yiaddr = get32(b + 16);
    int type = 0;
    u32 o = 240;
    while(o + 1 < n){
        u8 t = b[o];
        if(t == 0){ o++; continue; }
        if(t == 255) break;
        u32 l = b[o + 1];
        if(o + 2 + l > n) break;
        const u8 *v = b + o + 2;
        if(t == 53 && l >= 1) type = v[0];
        else if(t == 1 && l >= 4) *mask = get32(v);
        else if(t == 3 && l >= 4) *gw = get32(v);
        else if(t == 6 && l >= 4) *dns = get32(v);
        else if(t == 54 && l >= 4) *srv = get32(v);
        else if(t == 51 && l >= 4) *lease = get32(v);
        o += 2 + l;
    }
    return type;
}

static bool dhcp_wait(int want_type, u32 *yiaddr, u32 *mask, u32 *gw, u32 *dns, u32 *srv, u32 *lease){
    uw.active = true; uw.sport = 68; uw.buf = dhcp_buf; uw.cap = sizeof(dhcp_buf);
    uw.len = 0; uw.done = false;
    dhcp_listening = true;
    for(u32 spin = 0; spin < 4000000u; spin++){
        net_poll();
        if(uw.done){
            uw.active = false;
            int t = dhcp_parse(uw.len, yiaddr, mask, gw, dns, srv, lease);
            if(t == want_type){ dhcp_listening = false; return true; }
            uw.active = true; uw.done = false; uw.len = 0;   /* keep waiting for ours */
        }
    }
    uw.active = false;
    dhcp_listening = false;
    return false;
}

static bool dhcp_got;
static void dhcp_run(void){
    dhcp_got = false;
    u8 seedb[4];
    extern void rng_bytes(u8 *out, u32 n);
    rng_bytes(seedb, 4);
    dhcp_xid_v = get32(seedb) | 0x4C4F0000u;
    for(int attempt = 0; attempt < 3; attempt++){
        u32 yi = 0, mk = 0, gw = 0, dn = 0, sv = 0, ls = 0;
        if(!dhcp_tx(1, 0, 0)) continue;
        if(!dhcp_wait(2, &yi, &mk, &gw, &dn, &sv, &ls)) continue;
        if(!yi) continue;
        if(!sv) sv = gw;
        if(!dhcp_tx(3, yi, sv)) continue;
        u32 y2 = 0, m2 = 0, g2 = 0, d2 = 0, s2 = 0, l2 = 0;
        if(!dhcp_wait(5, &y2, &m2, &g2, &d2, &s2, &l2)) continue;
        if(y2) yi = y2;
        if(m2) mk = m2;
        if(g2) gw = g2;
        if(d2) dn = d2;
        if(l2) ls = l2;
        my_ip = yi;
        dhcp_got = true;
        if(mk) mask_ip = mk;
        if(gw) gw_ip = gw;
        if(dn) dns_ip = dn;
        char b1[16], b2[16], b3[16], b4[16];
        net_format_ip(my_ip, b1); net_format_ip(mask_ip, b2); net_format_ip(gw_ip, b3); net_format_ip(dns_ip, b4);
        serial_text("[NET] dhcp ip="); serial_text(b1);
        serial_text(" mask="); serial_text(b2);
        serial_text(" gw="); serial_text(b3);
        serial_text(" dns="); serial_text(b4);
        serial_text(" lease="); serial_hex32(ls); serial_text("\r\n");
        return;
    }
    serial_text("[NET] dhcp no answer, keeping static\r\n");
}

/* ---------------- manual static config (/NET.CFG) ----------------
   Written by ush `net set`, read back by net_cfg_apply() from the
   boot path once storage is mounted (net_init itself runs before
   the filesystem, so the override lands a few seconds into boot,
   ahead of any shell or desktop networking). Plain text:
     ip 10.0.0.50 / mask 255.255.255.0 / gw 10.0.0.1 / dns 10.0.0.1
   (one key per line). `net dhcp` deletes the file. */
#include "vfs.h"
static bool manual_cfg;
bool net_is_manual(void){ return manual_cfg; }
bool net_cfg_save(u32 ip, u32 mask, u32 gw, u32 dns){
    manual_cfg = true;
    char b[160]; u32 n = 0;
    char t[16];
    const char* keys[4] = { "ip ", "mask ", "gw ", "dns " };
    u32 vals[4] = { ip, mask, gw, dns };
    for(int i = 0; i < 4; i++){
        if(i == 3 && !dns) continue;
        const char* k = keys[i];
        while(*k) b[n++] = *k++;
        net_format_ip(vals[i], t);
        const char* v = t; while(*v) b[n++] = *v++;
        b[n++] = '\n';
    }
    int fd = vfs_open("/NET.CFG", VFS_O_CREAT | VFS_O_WRONLY | VFS_O_TRUNC, 0644);
    if(fd < 0) return false;
    bool ok = vfs_write(fd, b, n) == (long)n;
    vfs_close(fd);
    return ok;
}
void net_cfg_clear(void){ manual_cfg = false; vfs_unlink("/NET.CFG"); }
void net_cfg_apply(void){
    int fd = vfs_open("/NET.CFG", VFS_O_RDONLY, 0);
    if(fd < 0) return;
    char b[256];
    long n = vfs_read(fd, b, sizeof(b) - 1);
    vfs_close(fd);
    if(n <= 0) return;
    b[n] = 0;
    u32 ip = 0, mk = 0, gw = 0, dn = 0; bool have = false;
    const char* p = b;
    while(*p){
        while(*p == '\n' || *p == '\r' || *p == ' ') p++;
        if(!*p) break;
        const char* e = p; while(*e && *e != '\n') e++;
        /* match "key a.b.c.d" within [p, e) */
        const char* sp = p; while(sp < e && *sp != ' ') sp++;
        if(sp < e){
            u32 keylen = (u32)(sp - p);
            char vb[20]; u32 vn = 0;
            const char* v = sp + 1;
            while(v < e && vn < 19 && *v != '\r') vb[vn++] = *v++;
            vb[vn] = 0;
            u32 val = 0;
            if(net_parse_ip(vb, &val)){
                if(keylen == 2 && p[0] == 'i' && p[1] == 'p'){ ip = val; have = true; }
                else if(keylen == 4 && p[0] == 'm'){ mk = val; }
                else if(keylen == 2 && p[0] == 'g'){ gw = val; }
                else if(keylen == 3 && p[0] == 'd'){ dn = val; }
            }
        }
        p = (*e == '\n') ? e + 1 : e;
    }
    if(!have) return;
    manual_cfg = true;
    my_ip = ip;
    if(mk) mask_ip = mk;
    if(gw) gw_ip = gw;
    if(dn) dns_ip = dn;
    char b1[16]; net_format_ip(my_ip, b1);
    serial_text("[NET] manual cfg from /NET.CFG ip="); serial_text(b1); serial_text("\r\n");
}
void net_dhcp_renew(void){ dhcp_run(); }

/* Boot-time DHCP (2026-11-06, user call): on the NAS VM the first
   DISCOVER can be lost while the virtual NIC / OVS port is still
   coming up - the guest then sits on the 10.0.2.15 fallback until
   someone types `net dhcp` by hand (real-machine evidence
   2026-11-05: one manual retry immediately got 192.168.101.25).
   So at boot, run the ordinary exchange up to 3 rounds with
   growing gaps (about 1s, then 2s, then 4s of net_poll between
   rounds - polling, not sleeping: net_init may run before thread
   sleeps are safe here, and polling also keeps receiving). Only
   when every round fails does the static fallback stay. The
   manual `net dhcp` path (net_dhcp_renew) is unchanged. */
static void dhcp_boot_wait(u32 ticks){
    u64 deadline = sched_ticks_count() + ticks;
    u32 spins = 0;
    while(sched_ticks_count() < deadline && spins < 60000000u){
        net_poll();
        spins++;
    }
}
static void dhcp_run_boot(void){
    static const u32 gaps[3] = { 100, 200, 400 };
    for(int round = 0; round < 3; round++){
        dhcp_run();
        if(dhcp_got) return;
        if(round < 2){
            serial_text("[NET] dhcp boot retry "); serial_hex32((u32)(round + 1)); serial_text("\r\n");
            dhcp_boot_wait(gaps[round]);
        }
    }
}

void net_init(void){
    if(rtl8139_init() || e1000_init() || virtio_net_init()){
        dhcp_run_boot();
        return;
    }
    serial_text("[NET] no supported NIC found\r\n");
}