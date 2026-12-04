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

/* o184: js_lock/js_unlock live in jsdom.c (browser.c already externs them). */
extern void js_lock(void);
extern void js_unlock(void);
extern const char *browser_cur_url(void);   /* o189: WS Origin header */

static inline void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1"::"a"(v),"Nd"(p)); }
static inline void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static inline u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }

static void* kmemcpy(void* d, const void* s, u64 n){ u8* a=d; const u8* b=s; for(u64 i=0;i<n;i++)a[i]=b[i]; return d; }
static void kmemset(void* d, u8 v, u64 n){ u8* a=d; for(u64 i=0;i<n;i++)a[i]=v; }
static int kstrlen(const char* s){ int n=0; while(s[n])n++; return n; }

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
        if(me >= 0 && net_rx_owner == me){ net_rx_depth++; return; }
        if(__sync_lock_test_and_set(&net_rx_word, 1) == 0){
            net_rx_owner = me;
            if(me >= 0) net_rx_depth = 1;
            return;
        }
        if((spins & ((1u << 24) - 1)) == 0 && spins != 0 && net_rx_spin_diag < 20){
            net_rx_spin_diag++;
            serial_text("[NETRX] spin owner="); serial_hex32((u32)net_rx_owner);
            serial_text(" me="); serial_hex32((u32)me);
            serial_text(" depth="); serial_hex32((u32)net_rx_depth);
            serial_text(" word="); serial_hex32((u32)net_rx_word);
            serial_text(" tick="); serial_hex32((u32)sched_ticks_count());
            serial_text(" hpet_irq="); serial_hex32(hpet_irq_count());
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
            if(net_rx_depth > 1){ net_rx_depth--; return; }
            net_rx_owner = -2;
            __sync_lock_release(&net_rx_word);
            return;
        }
        if(me < 0 && net_rx_owner == -1){
            net_rx_owner = -2;
            __sync_lock_release(&net_rx_word);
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
        if(proto == 6){ net_tcp_input(lsrc, payload, len); return true; }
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
bool arp_resolve(u32 ip, u8* mac_out){
    net_rx_lock();
    if(arp_lookup(ip, mac_out)){ net_rx_unlock(); return true; }
    net_rx_unlock();
    u8 req[42]; static const u8 bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    for(int attempt = 0; attempt < 3; attempt++){
        kmemset(req, 0, sizeof(req));
        put16(req + 0, 1); put16(req + 2, 0x0800); req[4] = 6; req[5] = 4; put16(req + 6, 1);
        kmemcpy(req + 8, my_mac, 6); put32(req + 14, my_ip);
        put32(req + 24, ip);
        eth_send(bcast, 0x0806, req, 28);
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
    if(proto == 17) net_udp_input(get32(p + 12), body, blen);
    if(proto == 6) net_tcp_input(get32(p + 12), body, blen);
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
u16 net_udp_sock_lport(int idx){
    if(idx < 0 || idx >= UDP_SLOTS || !usocks[idx].inuse) return 0;
    return usocks[idx].lport;
}

/* ---------------- DNS ---------------- */
static bool dns_resolve_locked(const char* name, u32* ip_out){
    u8 q[256]; u32 qn = 0;
    put16(q + 0, 0xD001); put16(q + 2, 0x0100); put16(q + 4, 1); put16(q + 6, 0); put16(q + 8, 0); put16(q + 10, 0);
    qn = 12;
    const char* p = name;
    while(*p){
        const char* dot = p; while(*dot && *dot != '.') dot++;
        u32 lab = (u32)(dot - p);
        if(!lab || lab > 63 || qn + lab + 6 > sizeof(q)) return false;
        q[qn++] = (u8)lab;
        for(u32 i = 0; i < lab; i++) q[qn++] = (u8)p[i];
        p = *dot ? dot + 1 : dot;
    }
    q[qn++] = 0; put16(q + qn, 1); put16(q + qn + 2, 1); qn += 4;
    static u8 resp[1024];
    for(int attempt = 0; attempt < 2; attempt++){
        long n = udp_exchange(dns_ip, 53, q, qn, resp, sizeof(resp), 300);
        if(n < 12) continue;
        if(get16(resp + 0) != 0xD001) continue;
        u32 an = get16(resp + 6);
        if(!an) return false;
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
            off += 10;
            if(type == 1 && rdlen == 4 && off + 4 <= (u32)n){ *ip_out = get32(resp + off); return true; }
            off += rdlen;
        }
        return false;
    }
    return false;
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
void net_set_ip(u32 ip){ my_ip = ip; }
void net_set_mask(u32 ip){ mask_ip = ip; }
void net_set_gw(u32 ip){ gw_ip = ip; }

/* ---------------- TCP client (one connection) ---------------- */
#define TF_FIN 0x01
#define TF_SYN 0x02
#define TF_RST 0x04
#define TF_PSH 0x08
#define TF_ACK 0x10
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
} tconn_t;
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

static void tcp_send(u8 flags, const u8* data, u32 len){
    static u8 seg[1600];
    if(len + 20 > sizeof(seg)) return;
    /* o179 v4: resolve the peer MAC BEFORE taking the lock (the resolve
     * may sleep on an ARP miss). Under net_poll's lock (input path) the
     * resolve is always a cache hit (B3 learns the peer MAC from every
     * received frame), so it never sleeps there either. */
    u8 mac[6]; bool is_loopback = false;
    if(!ip_resolve_hop(tc.dst_ip, mac, &is_loopback)) return;
    /* o179: serialize the shared segment buffer + snd_nxt bookkeeping. */
    net_rx_lock();
    put16(seg + 0, tc.src_port); put16(seg + 2, tc.dst_port);
    put32(seg + 4, tc.snd_nxt); put32(seg + 8, tc.rcv_nxt);
    seg[12] = 5 << 4; seg[13] = flags;
    put16(seg + 14, 8192); put16(seg + 16, 0); put16(seg + 18, 0);
    if(len) kmemcpy(seg + 20, data, len);
    put16(seg + 16, tcp_checksum(my_ip, tc.dst_ip, seg, 20 + len));
    /* Bookkeeping BEFORE the send: local (loopback) delivery is
     * synchronous, so the peer's reply is processed inside ip_send and
     * must already see the advanced snd_nxt. On send failure roll back;
     * callers retransmit. (O46) */
    u32 adv = len + ((flags & TF_SYN) ? 1u : 0u) + ((flags & TF_FIN) ? 1u : 0u);
    tc.snd_nxt += adv;
    if(!ip_send_inner_resolved(tc.dst_ip, 6, seg, 20 + len, mac, is_loopback)) tc.snd_nxt -= adv;
    net_rx_unlock();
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
    if(flags & TF_ACK && seq_after(ack, tc.snd_una) && !seq_after(ack, tc.snd_nxt)) tc.snd_una = ack;
    if(plen){
        if(seq == tc.rcv_nxt){
            u32 space = sizeof(tcp_rxbuf) - tcp_rxlen;
            u32 n = plen > space ? space : plen;
            kmemcpy(tcp_rxbuf + tcp_rxlen, pay, n); tcp_rxlen += n;
            tc.rcv_nxt += n;   /* only what we kept: the rest is retransmitted (O14) */
            tcp_send(TF_ACK, 0, 0);
        } else if(seq_before(seq, tc.rcv_nxt)){          /* retransmission overlap */
            u32 overlap = tc.rcv_nxt - seq;
            if(plen > overlap){
                u32 fresh = plen - overlap;
                u32 space = sizeof(tcp_rxbuf) - tcp_rxlen;
                u32 n = fresh > space ? space : fresh;
                kmemcpy(tcp_rxbuf + tcp_rxlen, pay + overlap, n); tcp_rxlen += n;
                tc.rcv_nxt += n;   /* only what we kept (O14) */
            }
            tcp_send(TF_ACK, 0, 0);
        } else tcp_send(TF_ACK, 0, 0);                    /* out of order: re-ACK, drop */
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
        u32 n = len - off > 1400 ? 1400 : len - off;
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
    return (int)n;
}
bool net_tcp_slot_send_nb(int idx, const u8 *data, u32 len){
    if(idx <= 0 || idx >= TCP_SLOTS || !tc_slots[idx].inuse) return false;
    int saved = tc_cur; tc_cur = idx;
    if(!tc.active || tc.state != 2 || tc.rst_got){ tc_cur = saved; return false; }
    u32 off = 0;
    while(off < len){
        u32 n = len - off > 1400 ? 1400 : len - off;
        tcp_send(TF_PSH | TF_ACK, data + off, n);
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
/* o154: cookie jar. Scope: exact host + path prefix.
   o181: MAXCOOKIE 32->128; cookie_t gains domain[64] / expires[32] (raw
   string) / max_age+has_max_age, parsed and stored but NEVER enforced
   (no expiry semantics this step; kept as the o182+ interface).
   Disk persistence: /WEBDATA/COOKIE.JAR via webdata_save/load.
   LOCKING: net_cookie_store runs inside http_drain, which holds the
   net_rx_lock spinlock, so it must never touch disk: it only mutates
   memory and sets g_ck_dirty. The flush happens at the tail of
   net_http_req_cb (drain loop done, lock released). The load runs in
   the lock-free request-construction path (net_cookie_header, called
   before any drain in the same request), never from the store path. */
#define MAXCOOKIE 128
typedef struct { char host[64]; char path[64]; char name[32]; char value[64]; char domain[64]; char expires[32]; u32 max_age; u32 has_max_age; } cookie_t;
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
static void net_cookie_store(const char *host, const char *path, const char *name, const char *value, const char *domain, const char *expires, u32 max_age, u32 has_max_age) {
    if (!host || !*host || !name || !*name) return;
    ck_persist_ensure();
    if (!g_ck_loaded) {
        if (!g_ck_store_warn) { g_ck_store_warn = 1; serial_text("[WEBDATA] cookie store before load (unexpected)\r\n"); }
        if (g_ncookies < 0 || g_ncookies > MAXCOOKIE) g_ncookies = 0;
    }
    /* empty value = delete */
    for (int i = 0; i < g_ncookies; i++) {
        if (ck_streq(g_cookies[i].host, host) && ck_streq(g_cookies[i].path, path) && ck_streq(g_cookies[i].name, name)) {
            if (!value || !*value) { for (int j = i + 1; j < g_ncookies; j++) g_cookies[j - 1] = g_cookies[j]; g_ncookies--; g_ck_dirty = 1; return; }
            ck_copy(g_cookies[i].value, value, 64);
            ck_copy(g_cookies[i].domain, domain ? domain : "", 64);
            ck_copy(g_cookies[i].expires, expires ? expires : "", 32);
            g_cookies[i].max_age = max_age; g_cookies[i].has_max_age = has_max_age;
            g_ck_dirty = 1;
            return;
        }
    }
    if (!value || !*value) return;
    if (g_ncookies >= MAXCOOKIE) { /* full: evict oldest (index 0) */
        for (int j = 1; j < g_ncookies; j++) g_cookies[j - 1] = g_cookies[j];
        g_ncookies--;
    }
    cookie_t *c = &g_cookies[g_ncookies++];
    ck_copy(c->host, host, 64); ck_copy(c->path, path, 64);
    ck_copy(c->name, name, 32); ck_copy(c->value, value, 64);
    ck_copy(c->domain, domain ? domain : "", 64);
    ck_copy(c->expires, expires ? expires : "", 32);
    c->max_age = max_age; c->has_max_age = has_max_age;
    g_ck_dirty = 1;
}
/* Build "Cookie: n1=v1; n2=v2" (no trailing CRLF) into out; returns len, 0 if none. */
static u32 net_cookie_header(const char *host, const char *path, char *out, u32 cap) {
    cookie_load_once();   /* o181: lock-free here; must precede any drain/store in this request */
    u32 o = 0;
    for (int i = 0; i < g_ncookies; i++) {
        cookie_t *c = &g_cookies[i];
        if (!ck_streq(c->host, host)) continue;
        /* path prefix match: cookie path must be a prefix of request path */
        u32 pl = 0; while (c->path[pl]) pl++;
        u32 ql = 0; while (path[ql]) ql++;
        if (ql < pl) continue;
        bool ok = true;
        for (u32 k = 0; k < pl; k++) if (path[k] != c->path[k]) { ok = false; break; }
        if (!ok) continue;
        /* o189: emit a cookie only if it fits whole; a half-emitted
           "name=val" would corrupt the header. */
        u32 nl = 0; while (c->name[nl]) nl++;
        u32 vl = 0; while (c->value[vl]) vl++;
        u32 need = (o ? 2 : 8) + nl + 1 + vl;
        if (o + need >= cap) break;
        if (o) { out[o++] = ';'; out[o++] = ' '; }
        else { const char *h = "Cookie: "; while (*h) out[o++] = *h++; }
        for (u32 k = 0; c->name[k]; k++) out[o++] = c->name[k];
        out[o++] = '=';
        for (u32 k = 0; c->value[k]; k++) out[o++] = c->value[k];
    }
    out[o] = 0;
    return o;
}
/* o181: scan one "name=" attribute inside the Set-Cookie tail (j..eol);
   copies the raw value (up to ';' or EOL) into out; returns true if found. */
static bool ck_scan_attr(const char *h, u32 j, u32 eol, const char *pat, u32 plen, char *out, u32 cap) {
    for (u32 a = j; a + plen < eol; a++) {
        if (a > j && h[a - 1] != ';' && h[a - 1] != ' ') continue;
        u32 m = 0;
        while (m < plen) { char ch = h[a + m]; if (ch >= 'A' && ch <= 'Z') ch += 32; if (ch != pat[m]) break; m++; }
        if (m != plen) continue;
        u32 q = a + plen, o = 0;
        while (q < eol && h[q] != ';' && h[q] != '\r' && h[q] != '\n' && o + 1 < cap) out[o++] = h[q++];
        out[o] = 0;
        return true;
    }
    return false;
}
/* Scan all "Set-Cookie:" header lines; store name=value (first '=' splits),
   honouring the Path= attribute (default "/"). */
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
        /* Path= attribute (scan to EOL) */
        char cpath[64]; ck_copy(cpath, "/", 64);
        u32 eol = j;
        while (eol < hlen && h[eol] != '\r' && h[eol] != '\n') eol++;
        for (u32 a = j; a + 5 < eol; a++) {
            if (a > j && h[a - 1] != ';' && h[a - 1] != ' ') continue;
            u32 m = 0; const char *pp = "path=";
            while (m < 5) { char ch = h[a + m]; if (ch >= 'A' && ch <= 'Z') ch += 32; if (ch != pp[m]) break; m++; }
            if (m != 5) continue;
            u32 q = a + 5, o = 0;
            while (q < eol && h[q] != ';' && h[q] != '\r' && h[q] != '\n' && o < 63) cpath[o++] = h[q++];
            cpath[o] = 0;
            break;
        }
        /* o181: capture Domain=/Expires=/Max-Age= raw (stored, never enforced). */
        char cdom[64]; ck_copy(cdom, "", 64);
        char cexp[32]; ck_copy(cexp, "", 32);
        (void)ck_scan_attr(h, j, eol, "domain=", 7, cdom, 64);
        (void)ck_scan_attr(h, j, eol, "expires=", 8, cexp, 32);
        char cmaxbuf[16]; u32 cmaxage = 0; u32 chasmaxage = 0;
        if (ck_scan_attr(h, j, eol, "max-age=", 8, cmaxbuf, 16)) {
            u32 q = 0; u32 v = 0; bool neg = false; bool any = false;
            if (cmaxbuf[0] == '-') { neg = true; q = 1; }
            while (cmaxbuf[q] >= '0' && cmaxbuf[q] <= '9') { if (v < 4000000000u) v = v * 10 + (u32)(cmaxbuf[q] - '0'); q++; any = true; }
            if (any) { chasmaxage = 1; cmaxage = neg ? 0 : v; }
        }
        net_cookie_store(host, cpath, name, value, cdom, cexp, cmaxage, chasmaxage);
        serial_text("[NET] cookie store "); serial_text(name); serial_text("="); serial_text(value);
        serial_text(" path="); serial_text(cpath); serial_text("\r\n");
    }
}
/* ---------------- o183: in-memory HTTP cache ----------------
 * 32 entries / 4 MiB total / 256 KiB per entry, LRU eviction.
 * Key = full URL string (exact match). Only GET with no extra
 * headers consults/stores; only 200, no Set-Cookie, non-chunked,
 * capture-complete bodies are stored. Freshness = Cache-Control
 * max-age against the monotonic tick clock; no-cache forces
 * revalidation; no-store never stores. Revalidation via
 * If-None-Match / If-Modified-Since; a 304 serves the stored body
 * and reports 200 to the caller. Expires is ignored (the guest has
 * no wall clock); Vary is ignored. Bodies are kmalloc'd.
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
/* caller holds net_rx_lock */
static int cache_find(const char *url){
    cache_ensure();
    for (int i = 0; i < CACHE_N; i++)
        if (cache_tab[i].used && cache_streq(cache_tab[i].url, url)) return i;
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
static void cache_store(const char *url, const u8 *body, u32 len, const char *etag, const char *lastmod, const char *charset, u32 maxage, bool has_maxage, bool no_cache){
    if (!url || !body || !len || len > CACHE_ENTRY_CAP) return;
    if (kstrlen(url) >= CACHE_URL_CAP) return;
    u8 *copy = (u8 *)kmalloc(len);
    if (!copy) return;
    kmemcpy(copy, body, len);
    u8 *trash[40]; int ntrash = 0;
    cache_ensure();
    net_rx_lock();
    int old = cache_find(url);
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
    static char req[2048]; u32 rn = 0;
    req_app(req, &rn, sizeof(req), "GET ");
    req_app_lim(req, &rn, sizeof(req), path, NET_REQ_PATH_CAP);
    req_app(req, &rn, sizeof(req), " HTTP/1.0\r\nHost: ");
    req_app(req, &rn, sizeof(req), host);
    req_app(req, &rn, sizeof(req), "\r\nUser-Agent: AlexOS/");
    req_app(req, &rn, sizeof(req), LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\nConnection: close\r\n\r\n");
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
    u32 ncopy = body_len > cap ? (u32)cap : body_len;
    kmemcpy(out, rb + body_off, ncopy);
    serial_text("[NET] https ok bytes="); serial_hex32(ncopy);
    serial_text(https_unpinned_flag ? " unpinned=1\r\n" : " unpinned=0\r\n");
    return (long)ncopy;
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
    u32 rec_maxage; bool rec_has_maxage;
    bool rec_no_store; bool rec_no_cache; bool rec_set_cookie;
    char hdr_out[1024];  /* o189: raw response header block for getResponseHeader */
    u8 *cap_buf; u32 cap_len; u32 cap_cap; bool cap_over;
    /* o187: download mode (sync path only; async drains memset this
       whole struct, so these start zeroed there). */
    dl_result_t *dl_out; const char *dl_force_name;
    bool dl_active; bool dl_forced;
    char dl_fname[128]; char dl_path[176];
    u64 dl_off; sha256_ctx dl_hash;
    bool dl_open; bool dl_failed;
} http_drain_t;

/* o187: download drain-state helpers. The sink writes straight to
 * disk (fs_write_range + incremental SHA-256), the same shape as
 * store.c inst_sink (O14/O15 streaming install): no new lock order
 * is introduced — no fs_lock holder ever takes net_rx_lock (fs_*
 * never calls net; the async pump's mp_fill runs outside the lock
 * per o186). */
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
static bool dl_sink_cb(void *v, const u8 *data, u32 n) {
    http_drain_t *d = (http_drain_t *)v;
    if (d->dl_failed) return false;
    if (d->dl_off + n > DL_MAX) { d->dl_failed = true; return false; }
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
    char path[176];
    if (!dl_pick_path(name, path, sizeof(path))) return;   /* no free name: stay a page load */
    d->dl_active = true; d->dl_forced = force;
    u32 i = 0; while (name[i] && i + 1 < sizeof(d->dl_fname)) { d->dl_fname[i] = name[i]; i++; } d->dl_fname[i] = 0;
    i = 0; while (path[i] && i + 1 < sizeof(d->dl_path)) { d->dl_path[i] = path[i]; i++; } d->dl_path[i] = 0;
    d->dl_off = 0; d->dl_open = false; d->dl_failed = false;
    sha256_init(&d->dl_hash);
    if (d->dl_out) {
        d->dl_out->active = true; d->dl_out->forced = force;
        { const char *bn = dl_basename(path);
          i = 0; while (bn[i] && i + 1 < sizeof(d->dl_out->filename)) { d->dl_out->filename[i] = bn[i]; i++; } d->dl_out->filename[i] = 0; }
        i = 0; while (path[i] && i + 1 < sizeof(d->dl_out->path)) { d->dl_out->path[i] = path[i]; i++; } d->dl_out->path[i] = 0;
        d->dl_out->bytes = 0;
        d->dl_out->total = d->has_content_len ? d->content_len : 0;
        d->dl_out->has_total = d->has_content_len;
        d->dl_out->status = d->rec_status;
    }
    serial_text("[DOWNLOAD] started name="); serial_text(dl_basename(d->dl_path));
    serial_text(" total=");
    if (d->has_content_len) dl_put_u64(d->content_len); else serial_text("?");
    serial_text("\r\n");
}
static void dl_finish(http_drain_t *d, long result) {
    if (!d->dl_out) return;
    if (!d->dl_open && !d->dl_failed && result >= 0) {
        (void)fs_mkdir("/DOWNLOADS");
        if (!fs_create_file(d->dl_path, "", 0)) d->dl_failed = true;
        else d->dl_open = true;
    }
    d->dl_out->bytes = d->dl_off;
    d->dl_out->status = d->rec_status;
    d->dl_out->total = d->has_content_len ? d->content_len : 0;
    d->dl_out->has_total = d->has_content_len;
    if (result < 0 || d->dl_failed || d->bad) {
        if (d->dl_open) fs_unlink(d->dl_path);
        d->dl_out->failed = true;
        serial_text("[DOWNLOAD] failed name="); serial_text(dl_basename(d->dl_path));
        serial_text(" bytes="); dl_put_u64(d->dl_off); serial_text("\r\n");
        return;
    }
    u8 dig[32]; char hex[65];
    sha256_final(&d->dl_hash, dig);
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
        if (d->dl_out && d->rec_status == 200) dl_activate(d, (const char *)tcp_rxbuf, body_off);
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
        if (d->chunked) {
            bool ok = true;
            u32 used = chunk_feed(&d->dec, tcp_rxbuf, tcp_rxlen, cap_sink_cb, d, &d->delivered, &ok);
            if (!ok) d->bad = true;
            if (used) rx_consume(used);
        } else if (d->dl_active) {
            if (!dl_sink_cb(d, tcp_rxbuf, tcp_rxlen)) { d->bad = true; net_rx_unlock(); return; }
            d->delivered += tcp_rxlen;
            rx_consume(tcp_rxlen);
        } else {
            if (!d->sink(d->ctx, tcp_rxbuf, tcp_rxlen)) { d->bad = true; net_rx_unlock(); return; }
            d->delivered += tcp_rxlen;
            /* o183: capture for the cache (o189: chunked bodies are
               captured too, via cap_sink_cb in the chunked branch) */
            if (d->cap_buf) {
                if (d->cap_over || d->cap_len + tcp_rxlen > d->cap_cap) d->cap_over = true;
                else { kmemcpy(d->cap_buf + d->cap_len, tcp_rxbuf, tcp_rxlen); d->cap_len += tcp_rxlen; }
            }
            rx_consume(tcp_rxlen);
        }
    }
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

static long net_http_req_cb(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, void *mp, http_sink_fn sink, void *ctx, bool use_cache, dl_result_t *dl, const char *force_name) {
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
        int ci = cache_find(url);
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
    u32 ip = 0;
    if (!host_is_ip(host, &ip) && !dns_resolve_locked(host, &ip)) { net_busy = false; return -1; }
    { char is[16]; net_format_ip(ip, is); serial_text("[NET] http host "); serial_text(host); serial_text(" -> "); serial_text(is); serial_text("\r\n"); }
    kmemset(&tc, 0, sizeof(tc));
    tc.inuse = true; tc.active = true; tc.state = 1; tc.dst_ip = ip; tc.dst_port = (u16)port;
    tc.src_port = tcp_sport_counter++; if (tcp_sport_counter > 60000) tcp_sport_counter = 50000;
    u32 iss = 0x2B7E1516u ^ (u32)(sched_ticks_count() * 2654435761u);
    tc.snd_una = iss; tc.snd_nxt = iss; tc.rcv_nxt = 0;
    tcp_rxlen = 0; tc.fin_got = false; tc.rst_got = false;
    bool connected = false;
    for (int attempt = 0; attempt < 3 && !connected; attempt++) {
        tc.snd_nxt = iss;
        tcp_send(TF_SYN, 0, 0);
        u64 dl = sched_ticks_count() + 250;
        while (tc.state != 2 && !tc.rst_got && sched_ticks_count() < dl) { net_poll(); thread_sleep_ticks(1); }
        connected = (tc.state == 2);
    }
    long result = -1;
    if (connected && !tc.rst_got) {
        static char req[8192]; u32 rn = 0;
        req_app_lim(req, &rn, sizeof(req), method, 8);
        req_app(req, &rn, sizeof(req), " ");
        req_app_lim(req, &rn, sizeof(req), path, NET_REQ_PATH_CAP);
        req_app(req, &rn, sizeof(req), " HTTP/1.0\r\nHost: ");
        req_app(req, &rn, sizeof(req), host);
        { char ck[NET_REQ_COOKIE_CAP]; u32 cl = net_cookie_header(host, req_path, ck, sizeof(ck));
          serial_text("[NET] cookie send host="); serial_text(host); serial_text(" path="); serial_text(req_path);
          serial_text(" n="); serial_hex32((u32)g_ncookies); serial_text(" cl="); serial_hex32(cl);
          if (cl) { serial_text(" "); serial_text(ck); }
          serial_text("\r\n");
          if (cl) { req_app_res(req, &rn, sizeof(req), 512, "\r\n"); req_app_n_res(req, &rn, sizeof(req), 512, ck, cl); } }
        if (extra_headers && *extra_headers) { req_app_res(req, &rn, sizeof(req), 256, "\r\n"); req_app_res(req, &rn, sizeof(req), 256, extra_headers); }
        if (cond[0]) { req_app_res(req, &rn, sizeof(req), 256, "\r\n"); req_app_res(req, &rn, sizeof(req), 256, cond); }
        req_app_res(req, &rn, sizeof(req), 128, "\r\nUser-Agent: AlexOS/" LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\n");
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
            cookie_flush_if_dirty();
            tc.active = false; tc.state = 0;
            net_busy = false;
            return -1;
        }
        if (cache_ok) cap_buf = (u8 *)kmalloc(CACHE_ENTRY_CAP);
        http_drain_t d;
        d.headers_done = false; d.chunked = false; d.bad = false;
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
        d.dl_fname[0] = 0; d.dl_path[0] = 0;
        d.dl_off = 0; d.dl_open = false; d.dl_failed = false;
        http_consumed = 0;
        u64 overall = sched_ticks_count() + 12000;       /* 120 s cap: big bodies + slow WAL sinks */
        u64 last_data = sched_ticks_count(); u64 last_len = 0;
        u64 acked = 0;
        while (!tc.fin_got && sched_ticks_count() < overall) {
            net_poll(); thread_sleep_ticks(1);
            http_drain(&d);
            if (d.bad) break;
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
        if (d.headers_done) { u32 hi = 0; while (d.hdr_out[hi] && hi + 1 < sizeof(g_http_headers)) { g_http_headers[hi] = d.hdr_out[hi]; hi++; } g_http_headers[hi] = 0; }
        tcp_send(TF_FIN | TF_ACK, 0, 0);
        tcp_pump(20);
        serial_text("[NET] http "); serial_text(d.code); serial_text(" bytes=");
        { char nb[12]; int nn = 0; u64 v = d.delivered; if (!v) nb[nn++] = '0'; char t[12]; int tn = 0; while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; } while (tn) nb[nn++] = t[--tn]; nb[nn] = 0; serial_text(nb); }
        serial_text("\r\n");
        if (!d.bad && d.headers_done && d.rec_status == 304) {
            /* o183: revalidation hit — serve the stored body, report 200.
               A 304 with no stored entry (unsolicited) fails clean. */
            net_rx_lock();
            int ci2 = cache_find(url);
            bool served = false; u32 slen = 0;
            if (ci2 >= 0 && cache_ok) {
                cache_ent_t *e = &cache_tab[ci2];
                cache_touch(ci2);
                /* o183: the 304's own headers refresh the stored entry */
                if (d.rec_has_maxage) e->expires_tick = sched_ticks_count() + (u64)d.rec_maxage * 100u;
                if (d.rec_etag[0]) cache_copy(e->etag, d.rec_etag, sizeof(e->etag));
                if (d.rec_lastmod[0]) cache_copy(e->lastmod, d.rec_lastmod, sizeof(e->lastmod));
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
            result = (d.headers_done && !d.bad && (!d.has_content_len || d.chunked || d.delivered == d.content_len)) ? (long)d.delivered : -1;
        }
        if (d.dl_active) dl_finish(&d, result);
        if (result >= 0 && d.rec_status == 200 && cache_ok && !d.rec_no_store && !d.rec_set_cookie && !d.cap_over && !d.dl_active && cap_buf && d.cap_len == (u32)d.delivered && d.cap_len <= CACHE_ENTRY_CAP) {
            cache_store(url, cap_buf, d.cap_len, d.rec_etag, d.rec_lastmod, d.rec_charset, d.rec_maxage, d.rec_has_maxage, d.rec_no_cache);
        }
        if (cap_buf) kfree(cap_buf);
    }
    cookie_flush_if_dirty();   /* o181: drain loop done, net_rx_lock released; dirty-only write-back */
    tc.active = false; tc.state = 0;
    net_busy = false;
    return result;
}

long net_http_get_cb(const char *url, http_sink_fn sink, void *ctx) {
    return net_http_req_cb(url, "GET", 0, 0, 0, 0, sink, ctx, true, 0, 0);
}

/* o187: GET with download detection (see net.h). */
long net_http_get_dl(const char *url, http_sink_fn sink, void *ctx, dl_result_t *dl, const char *force_name) {
    return net_http_req_cb(url, "GET", 0, 0, 0, 0, sink, ctx, true, dl, force_name);
}

/* o183: GET that bypasses the cache (fetch_binary: fonts/images/
   scripts keep their own caches). */
long net_http_get_cb_nc(const char *url, http_sink_fn sink, void *ctx) {
    return net_http_req_cb(url, "GET", 0, 0, 0, 0, sink, ctx, false, 0, 0);
}

long net_http_post_cb(const char *url, const char *body, u32 body_len, http_sink_fn sink, void *ctx) {
    return net_http_req_cb(url, "POST", body, body_len, 0, 0, sink, ctx, true, 0, 0);
}

/* o186: synchronous multipart POST (HTML form upload, sync XHR). */
long net_http_post_mp_cb(const char *url, void *mp, http_sink_fn sink, void *ctx) {
    if (!mp) return -1;
    return net_http_req_cb(url, "POST", 0, 0, 0, mp, sink, ctx, true, 0, 0);
}

/* o186: synchronous multipart with an explicit method (sync XHR). */
long net_http_mp_cb(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *ctx) {
    if (!mp) return -1;
    return net_http_req_cb(url, method, 0, 0, extra_headers, mp, sink, ctx, true, 0, 0);
}

/* o157: XHR entry point (method + body + caller-supplied headers). */
long net_http_xhr_cb(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *ctx) {
    return net_http_req_cb(url, method, body, body_len, extra_headers, 0, sink, ctx, true, 0, 0);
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
    bool cache_ok; bool reval; bool cache_304;
    u8 *cap_buf;
    char cur[2048];
    char host[96];
    char req_path[2048];
    u32 dst_ip; u16 dst_port;
    bool resolved;
    int slot;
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
    if (!(url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]==':'&&url[5]=='/'&&url[6]=='/')) return false;
    const char *p = url + 7;
    u32 hn = 0;
    while (*p && *p != '/' && *p != ':' && hn < 95) r->host[hn++] = *p++;
    r->host[hn] = 0;
    u32 port = 80;
    if (*p == ':') { p++; port = 0; while (*p >= '0' && *p <= '9') { port = port * 10 + (u32)(*p - '0'); p++; } }
    if (!*p) p = "/";
    r->dst_port = (u16)port;
    anet_copy(r->req_path, p, sizeof(r->req_path));
    if (!hn) return false;
    return true;
}
/* Build the request bytes for the current hop (same format as the
   synchronous path: method, path, Host, Cookie, extra headers, UA,
   Accept, Content-Type/Length + body for POST). Returns length. */
static u32 anet_build_req(anet_rec_t *r, char *req, u32 cap){
    u32 rn = 0;
    req_app_lim(req, &rn, cap, r->method, 8);
    req_app(req, &rn, cap, " ");
    req_app_lim(req, &rn, cap, r->req_path, NET_REQ_PATH_CAP);
    req_app(req, &rn, cap, " HTTP/1.0\r\nHost: ");
    req_app(req, &rn, cap, r->host);
    { char ck[NET_REQ_COOKIE_CAP]; u32 cl = net_cookie_header(r->host, r->req_path, ck, sizeof(ck));
      if (cl) { req_app_res(req, &rn, cap, 512, "\r\n"); req_app_n_res(req, &rn, cap, 512, ck, cl); } }
    if (r->headers[0]) { req_app_res(req, &rn, cap, 256, "\r\n"); req_app_res(req, &rn, cap, 256, r->headers); }
    if (r->cond[0]) { req_app_res(req, &rn, cap, 256, "\r\n"); req_app_res(req, &rn, cap, 256, r->cond); }
    req_app_res(req, &rn, cap, 128, "\r\nUser-Agent: AlexOS/" LONGOS_VERSION "\r\nAccept: text/html,application/xhtml+xml,*/*\r\nAccept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\n");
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
    if (r->slot < 0) return;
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
    anet_teardown_locked(r);
    r->done = done; r->result = result; r->phase = ANET_PHASE_DONE;
    if (anet_active >= 0 && &anet_q[anet_active] == r) anet_active = -1;
}
static void anet_fail_locked(anet_rec_t *r){
    serial_text("[ANET] fail tag="); anet_hex32((u32)r->tag);
    serial_text(" phase="); anet_hex32((u32)r->phase); serial_text("\r\n");
    anet_finish_locked(r, -1, -1);
}
int net_async_submit(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag){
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
    r->slot = -1; r->phase = ANET_PHASE_QUEUED;
    r->d.rec_mode = true;
    r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
    net_rx_unlock();
    serial_text("[ANET] submit tag="); anet_hex32((u32)tag);
    serial_text(" "); serial_text(url); serial_text("\r\n");
    return 0;
}
/* o186: submit a streamed multipart transfer. Takes ownership of
   the handle on success (freed in take_done); on failure the
   caller keeps (and must free) it. The scratch buffer is allocated
   before the lock (no heap work under net_rx_lock, o183 rule). */
int net_async_submit_mp(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag){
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
    r->cache_ok = false; r->reval = false; r->cache_304 = false; r->cond[0] = 0;
    r->cap_buf = 0;
    r->slot = -1; r->phase = ANET_PHASE_QUEUED;
    r->d.rec_mode = true;
    r->d.code[0] = '0'; r->d.code[1] = '0'; r->d.code[2] = '0'; r->d.code[3] = 0;
    net_rx_unlock();
    serial_text("[ANET] submit-mp tag="); anet_hex32((u32)tag);
    serial_text(" "); serial_text(url); serial_text("\r\n");
    return 0;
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
        kmemset(r, 0, sizeof(*r));
        net_rx_unlock();
        if (cap) kfree(cap);
        if (msc) kfree(msc);
        if (mp) net_mp_free(mp);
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
void net_async_pump(void){
    if (!present) return;
    anet_ensure();
    u64 now = sched_ticks_count();
    /* Part A (lock-free): DNS resolution sleeps in udp_exchange; it
       must never run under net_rx_lock or net_busy. */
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
        if (!host_is_ip(r->host, &r->dst_ip)) {
            if (!dns_resolve_locked(r->host, &r->dst_ip)) {
                net_rx_lock();
                if (r->used && !r->done) anet_fail_locked(r);
                net_rx_unlock();
                return;
            }
        }
        net_rx_lock();
        if (r->used && !r->done) r->resolved = true;
        net_rx_unlock();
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
        if (r->cache_ok) {
            cache_ensure();
            int ci = cache_find(r->url);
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
    } else if (r->phase == ANET_PHASE_CONNECT) {
        int sv = tc_cur; tc_cur = r->slot;
        if (tc.state == 2) {
            r->phase = ANET_PHASE_SEND; r->req_sent = false; r->resend_done = false;
        } else if (tc.rst_got) {
            tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return;
        } else if (now >= r->attempt_dl) {
            if (++r->attempt >= 3) { tc_cur = sv; anet_fail_locked(r); net_rx_unlock(); __sync_lock_release(&net_busy); return; }
            tc.snd_nxt = r->iss; tcp_send(TF_SYN, 0, 0); r->attempt_dl = now + 250;
        }
        tc_cur = sv;
    } else if (r->phase == ANET_PHASE_SEND) {
        int sv = tc_cur; tc_cur = r->slot;
        if (r->mp) {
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
        for (int it = 0; it < 8; it++) {
            net_poll();
            u64 cb = http_consumed;
            http_drain(&r->d);
            u64 ca = http_consumed;
            if (ca != cb) tcp_send(TF_ACK, 0, 0);
            if (r->d.headers_done && !r->headers_done) {
                r->headers_done = true; r->status = r->d.rec_status;
                anet_copy(r->location, r->d.rec_location, sizeof(r->location));
                /* o183: 304 on a revalidation — serve the stored body, report 200 */
                if (r->d.rec_status == 304 && r->reval) {
                    int ci = cache_find(r->url);
                    if (ci >= 0) {
                        cache_ent_t *e = &cache_tab[ci];
                        bool ok = r->sink(r->sink_ctx, e->body, e->len);
                        if (ok) {
                            cache_touch(ci);
                            /* o183: the 304's own headers refresh the stored entry */
                            if (r->d.rec_has_maxage) e->expires_tick = sched_ticks_count() + (u64)r->d.rec_maxage * 100u;
                            if (r->d.rec_etag[0]) cache_copy(e->etag, r->d.rec_etag, sizeof(e->etag));
                            if (r->d.rec_lastmod[0]) cache_copy(e->lastmod, r->d.rec_lastmod, sizeof(e->lastmod));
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
            r->delivered = r->d.delivered;
            if (ca == cb) break;
        }
        u64 cur = r->delivered + tcp_rxlen;
        if (cur != r->last_len) { r->last_len = cur; r->last_data_tick = now; }
        bool fin = tc.fin_got || tc.rst_got;
        bool stall = (cur > 0 && now - r->last_data_tick > 600);
        bool timeout = (now >= r->deadline);
        tc_cur = sv;
        if (r->d.bad) {
            anet_fail_locked(r);
        } else if (fin || stall || timeout) {
            /* final flush already drained above; sync result predicate */
            bool ok = r->d.headers_done && (!r->d.has_content_len || r->d.chunked || r->d.delivered == r->d.content_len);
            if (r->cache_304) ok = true;   /* o183: body came from the cache */
            if (ok && r->cache_ok && !r->cache_304 && r->d.rec_status == 200 && !r->d.rec_no_store && !r->d.rec_set_cookie && !r->d.cap_over && r->cap_buf && r->d.cap_len == (u32)r->d.delivered && r->d.cap_len <= CACHE_ENTRY_CAP) {
                cache_store(r->url, r->cap_buf, r->d.cap_len, r->d.rec_etag, r->d.rec_lastmod, r->d.rec_charset, r->d.rec_maxage, r->d.rec_has_maxage, r->d.rec_no_cache);
            }
            if (ok) anet_finish_locked(r, 1, (long)r->d.delivered);
            else anet_fail_locked(r);
        }
    }
    net_rx_unlock();
    __sync_lock_release(&net_busy);
    /* o181: flush cookies stored by this beat's drain (disk I/O:
       outside both locks, dirty-only). */
    cookie_flush_if_dirty();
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

#define WS_MSG_CAP 131072u
#define WS_OUT_INIT 4096u
#define WS_OUT_CAP 131072u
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
    { const char *cu = browser_cur_url();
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
    { char ck[NET_REQ_COOKIE_CAP]; u32 cl = net_cookie_header(r->host, r->path, ck, sizeof(ck));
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
                if (!h.fin) { r->frag = true; r->frag_op = h.op; }
            } else if (h.op == 0x0) {
                if (!r->frag) { net_rx_lock(); ws_fail_locked(r, 1002, "cont"); net_rx_unlock(); return; }
            } else if (h.op == 0x8 || h.op == 0x9 || h.op == 0xA) {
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

int net_ws_submit(const char *url, int tag) {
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
                    u32 chunk = r->out_len - r->out_sent; if (chunk > 1400) chunk = 1400;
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
                }
                while (r->out_sent < r->out_len) {
                    u32 chunk = r->out_len - r->out_sent; if (chunk > 1400) chunk = 1400;
                    tcp_send(TF_PSH | TF_ACK, r->out_buf + r->out_sent, chunk);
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
    if (r->hs[8] != ' ' || r->hs[9] != '2' || r->hs[10] != '0' || r->hs[11] != '0') return false;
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
    serial_text(" boundary="); serial_text(r->boundary + 2); serial_text("\r\n");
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
            char ck[1024]; u32 ckn = net_cookie_header(r->host, r->path, ck, sizeof(ck));
            if (ckn) {
                req_app(req, &rn, sizeof(req), "Cookie: ");
                req_app_n_res(req, &rn, sizeof(req), 0, ck, ckn);
                req_app(req, &rn, sizeof(req), "\r\n");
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