#ifndef LONGOS_NET_H
#define LONGOS_NET_H
#include "types.h"
#include "h2.h"   /* o211: h2m_sess_t for the h2conn_t record below */

/* Kernel network stack: RTL8139 driver + Ethernet/ARP/IPv4/ICMP,
   plus (M2) UDP/DNS and a single-connection TCP client with an
   HTTP/1.0 GET helper. Everything is polled: blocking calls pump
   net_poll() while waiting, guarded by a single-operation lock so
   only one exchange is in flight at a time. Addressing defaults to
   the QEMU user-net layout (guest .15, host .2, DNS .3); a missing
   NIC is not fatal - net_present() just stays false. */

#define NET_IP(a,b,c,d) (((u32)(a)<<24)|((u32)(b)<<16)|((u32)(c)<<8)|(u32)(d))

void net_init(void);
bool net_present(void);
void net_poll(void);
u32  net_my_ip(void);
u32  net_netmask(void);              /* o94: for netlink addr/route dumps */
void net_my_mac(u8 out[6]);          /* o94: the NIC's real MAC */
const char *net_kind(void);   /* O26: backend display name */
/* s99 P7 netdev registry: every probed backend is registered;
   index 0 is the primary carrying the protocol stack. */
u32 netdev_count(void);
bool netdev_info(u32 i, const char **name, u8 mac[6], bool *primary, u64 *tx_frames, u64 *rx_frames);
bool netdev_arp_probe(u32 i, u32 ip);   /* s99: ARP out device i */
/* s100 P7: late registration for USB CDC-ECM (enumerates after
 * net_init). First device overall becomes primary + DHCP. */
bool netdev_register_external(const char *name, const u8 mac[6],
                              bool (*tx)(const u8*, u32), void (*rx_poll)(void));
void netdev_rx_deliver(const u8 *frame, u32 len);
/* s109 P7: per-interface address (secondary NICs answer ARP for
 * their own IP on their own link) + r8169 backend registration. */
bool netdev_set_ip(u32 i, u32 ip, u32 mask);
bool netdev_get_ip(u32 i, u32 *ip, u32 *mask);
u32  net_gateway(void);
void net_format_ip(u32 ip, char* out);          /* "10.0.2.15" */
bool net_parse_ip(const char* s, u32* out);

/* ICMP echo: resolves ARP first. Returns true and sets *rtt_ticks
   when a matching reply arrives within ~2 s. */
bool net_ping_once(u32 dst, u32* rtt_ticks);
/* Full ping for the shell command: logs progress to serial and the
   console via the caller's print is unnecessary - returns #replies. */
int  net_ping(u32 dst, int count);

/* M2: DNS over UDP (server = QEMU user-net DNS by default). */
bool net_dns_resolve(const char* name, u32* ip_out);
u32  net_dns_server(void);
void net_set_dns(u32 ip);
/* o208: <link rel=dns-prefetch> queue (beat-thread pump). */
void net_dns_prefetch_url(const char* href);
bool net_dns_prefetch_pending(void);
void net_dns_prefetch_pump(void);
/* NAS batch (3): manual static configuration from ush `net set`. */
void net_set_ip(u32 ip);
void net_set_mask(u32 ip);
void net_set_gw(u32 ip);
void net_dhcp_renew(void);
void net_cfg_apply(void);              /* boot hook: /NET.CFG override */
bool net_cfg_save(u32 ip, u32 mask, u32 gw, u32 dns);
void net_cfg_clear(void);
bool net_is_manual(void);

/* M2: HTTP/1.0 GET. Parses "http://host[:port]/path" (host may be a
   dotted IP or a DNS name). Copies the response BODY (headers
   stripped) into out, returns its length (<= cap) or -1. */
/* O32: raw single-connection TCP session (IMAP etc.). connect takes a
 * binary IP (resolve first). read returns >0 bytes, 0 on timeout or
 * orderly FIN with no data, -1 on reset/closed. */
bool net_tcp_connect(u32 ip, u16 port);
bool net_tcp_send(const u8* data, u32 len);
int  net_tcp_read(u8* out, u32 cap, u32 timeout_ticks);
void net_tcp_close(void);

/* O44: per-connection API for Linux-process sockets (slots >= 1). */
int  net_tcp_slot_alloc(void);
/* o188: non-blocking slot I/O for the wss:// pump (Part B). The caller
 * holds net_rx_lock (and net_busy via the pump's test-and-set) and
 * must NOT sleep. read_nb copies what is already in the slot's
 * rxbuf (0 = nothing yet), -1 if the slot is dead/rst; send_nb sends
 * fire-and-forget in <=1400-byte segments (no ACK wait), false only
 * if the slot is dead/rst. Both save/restore tc_cur. */
int  net_tcp_slot_read_nb(int idx, u8 *out, u32 cap);
bool net_tcp_slot_send_nb(int idx, const u8 *data, u32 len);
/* o206: test-only TCP fault injection (shell `tcpdrop`): set the
 * count of data segments to drop on RX (rx >= 0) or TX (tx >= 0);
 * -1 leaves that counter unchanged. */
void net_tcp_drop_set(int rx, int tx);
/* o222: RX TCP checksum verification: count of inbound segments
 * dropped for a bad checksum, and a serial report of the same. */
u32  net_tcp_badcksum_count(void);
void net_tcp_badcksum_report(void);
/* o224: RX IP-header / UDP checksum verification counters. */
u32  net_ip_badcksum_count(void);
void net_ip_badcksum_report(void);
u32  net_udp_badcksum_count(void);
void net_udp_badcksum_report(void);
void net_tcp_slot_free(int idx);   /* o98: releases one reference; frees at zero (fork shares slots) */
void net_tcp_slot_ref(int idx);    /* o98: fork-dup bumps the reference */
bool net_tcp_conn_connect(int idx, u32 ip, u16 port);
bool net_tcp_conn_send(int idx, const u8* data, u32 len);
int  net_tcp_conn_read(int idx, u8* out, u32 cap, u32 timeout_ticks);
void net_tcp_conn_close(int idx);
bool net_tcp_conn_readable(int idx);
bool net_tcp_conn_established(int idx);
bool net_tcp_conn_fin(int idx);   /* o225: peer FIN received (EOF once drained) */
void net_tcp_conn_set_rcvtimeo(int idx, u32 ticks);   /* o225: SO_RCVTIMEO, 0 = none */
u32  net_tcp_conn_rcvtimeo(int idx);

/* O46: TCP server side for Linux processes. */
bool net_tcp_slot_bind(int idx, u16 port);
bool net_tcp_slot_listen(int idx);
int  net_tcp_slot_accept(int idx, u32 timeout_ticks);
bool net_tcp_conn_peer(int idx, u32* ip, u16* port);
u16  net_tcp_slot_lport(int idx);
bool net_tcp_slot_acceptable(int idx);
bool net_tcp_any_listen(u16 port);   /* O52: any slot listening on port? */

/* O44: UDP sockets for Linux processes. */
int  net_udp_sock_alloc(void);
void net_udp_sock_ref(int idx);    /* o98: fork-dup bumps the reference */
int  net_udp_sock_bind(int idx, u16 port);
bool net_udp_sock_send(int idx, u32 dst, u16 dport, const u8* data, u32 len);
int  net_udp_sock_recv(int idx, u8* out, u32 cap, u32* src_ip, u16* src_port, u32 timeout_ticks);
void net_udp_sock_set_rcvtimeo(int idx, u32 ticks);   /* o225: SO_RCVTIMEO, 0 = none */
u32  net_udp_sock_rcvtimeo(int idx);
void net_udp_sock_set_peer(int idx, u32 ip, u16 port);
bool net_udp_sock_peer(int idx, u32* ip, u16* port);
void net_udp_sock_free(int idx);
bool net_udp_sock_readable(int idx);
u16  net_udp_sock_lport(int idx);

long net_http_get(const char* url, char* out, u64 cap);
long net_https_get(const char *url, char *out, u64 cap);
/* o216: document.cookie (jsdom.c). Host/path/scheme of the page. */
u32 net_cookie_document(const char *host, const char *path, bool is_secure, char *out, u32 cap);
bool net_cookie_set_js(const char *host, const char *path, bool is_secure, const char *str);
/* o210: h2c (HTTP/2 prior-knowledge over cleartext TCP). Returns the
 * body length, -1 on error, or -2 when the server sent GOAWAY before
 * completing the response (the caller downgrades to HTTP/1.1). */
long net_h2c_get(const char *url, char *out, u64 cap);
bool net_https_unpinned(void);
const char *net_https_error(void);
typedef bool (*http_sink_fn)(void *ctx, const u8 *data, u32 n);
long net_http_get_cb(const char *url, http_sink_fn sink, void *ctx);
long net_http_get_cb_nc(const char *url, http_sink_fn sink, void *ctx); /* o183: GET bypassing the cache */
/* o211: fresh-hit lookup in the HTTP memory cache (same semantics as
 * the lookup inside net_http_get_cb). Returns body length, or -1. */
long net_http_cache_lookup(const char *url, u8 *out, u32 cap);
/* o211: batch-fetch same-origin h2 URLs concurrently over one
 * connection (multiplexed streams) and store completed 200 bodies
 * in the HTTP cache. Returns the number stored (0..n); -1 when the
 * origin could not be reached at all. Falls back to sequential
 * fetches when the server does not negotiate h2. */
int net_h2_multi_fetch(const char **urls, int n);
/* o211: persistent HTTP/2 connection record (single slot, one origin
 * at a time). */
typedef struct {
    bool valid;
    bool is_tls;
    char host[96];
    u16 port;
    u32 ip;
    int tcp_slot;       /* 1..7, -1 = none */
    int tls_idx;        /* pool session, -1 = h2c */
    h2m_sess_t sess;
    u64 last_used;
    u32 magic;
} h2conn_t;

/* o187: file download. A GET whose response carries
 * "Content-Disposition: attachment" (or which is forced by an
 * <a download> click) streams its body to /DOWNLOADS/<name> instead
 * of the page sink. dl is both in/out: the caller reads active /
 * filename / bytes / sha after the call; force_name != NULL forces a
 * download even without the header ("" = fall back to the URL tail).
 * The download runs on the synchronous path only; fetch/XHR and
 * fetch_binary keep the old entries (body to JS / buffer). */
typedef struct {
    bool active;        /* this response was (or was forced as) a download */
    bool failed;        /* transfer/write failed; partial file removed */
    bool forced;        /* forced by <a download> (no attachment header) */
    char filename[128]; /* final sanitized name (no path separators) */
    char path[176];     /* full /DOWNLOADS/<filename> */
    u64 bytes;          /* bytes written to disk */
    u64 total; bool has_total;
    int status;         /* HTTP status of the response */
    char sha[65];       /* sha256 hex of the downloaded bytes (if !failed) */
} dl_result_t;
long net_http_get_dl(const char *url, http_sink_fn sink, void *ctx, dl_result_t *dl, const char *force_name);
long net_http_post_cb(const char *url, const char *body, u32 body_len, http_sink_fn sink, void *ctx); /* o153: form POST */
long net_http_xhr_cb(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *ctx); /* o157: XHR */

/* o186: multipart/form-data streaming upload. A handle owns the part
 * list (text values and Blob bytes are heap-copied; file parts keep
 * only the path and are read on demand, so a multi-MiB file never
 * sits whole in memory). Total length is known up front (Content-
 * Length); mp_fill() emits the body as a virtual byte stream.
 * mp_fill() may read file content through fs_read_range, which
 * sleeps on fs_lock: call it ONLY outside net_rx_lock (async pump
 * Part A, or the synchronous send path which holds no lock).
 * Ownership: net_async_submit_mp takes the handle on success (the
 * engine frees it in take_done); on failure the caller frees it. */
#define MP_MAX_BLOB (256u * 1024u)   /* one Blob part of a multipart body */
void *net_mp_new(void);
void net_mp_free(void *h);
bool net_mp_add_text(void *h, const char *name, const char *value);
bool net_mp_add_file(void *h, const char *name, const char *path);
bool net_mp_add_blob(void *h, const char *name, const void *data, u32 len, const char *filename, const char *type);
u64 net_mp_total(void *h);
void net_mp_content_type(void *h, char *out, u32 cap);
long net_http_post_mp_cb(const char *url, void *mp, http_sink_fn sink, void *ctx);
long net_http_mp_cb(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *ctx);
int net_async_submit_mp(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag);
/* o214: extended variants — cred_omit suppresses the Cookie header,
   stream disables the stall/deadline caps (EventSource). */
int net_async_submit_mp_ex(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag, bool cred_omit);
/* O41: status code and Location header of the most recent
   net_http_get_cb / net_https_get response (for redirect handling). */
/* o182: true-async HTTP engine (one active transfer + FIFO queue).
   The engine owns a dedicated TCP slot (1..7) per active transfer and
   is pumped from browser_tick (beat thread, no js_lock); completions
   are taken from jsdom_pump (under js_lock) or drained synchronously
   at page navigation. Pump steps take net_busy by atomic try-take and
   skip the beat when the line is busy; they never sleep while holding
   it. Queue cap is 4 outstanding (1 active + 3 queued); submit
   returns -1 when full, -2 on tag collision. */
#define NET_ASYNC_MAX 4
int  net_async_submit(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag);
int  net_async_submit_ex(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag, bool cred_omit, bool stream);
bool net_async_pending(void);
void net_async_pump(void);
bool net_async_take_done(int *tag_out, int *status_out, long *delivered_out, int *fail_out, char *location_out, int location_cap, char *headers_out, int headers_cap);
bool net_async_query(int tag, bool *headers_done, int *status_out, u64 *delivered_out);
bool net_async_query_headers(int tag, char *out, int cap); /* o215: non-consuming hdr_out read */
bool net_async_is_done(int tag); /* o214: engine record finished (or absent) */
void net_async_abort_tag(int tag);
void net_async_cancel_all(void);

/* o181: /WEBDATA persistence helpers (implemented in net.c, shared by
   cookie jar and localStorage). Format: [magic 4B][u32 ver=1 LE]
   [u32 count LE][count x rec_len fixed records][SHA-256 32B].
   webdata_load returns 1 loaded, 0 no file yet, -1 corrupt. */
bool webdata_save(const char *path, const char *magic, u32 count, u32 rec_len, const void *recs, u8 *scratch, u32 scratch_cap);
int webdata_load(const char *path, const char *magic, u32 rec_len, u32 max_count, void *recs_out, u32 *count_out, u8 *scratch, u32 scratch_cap);
int net_http_last_status(void);
const char *net_http_last_location(void);
const char *net_http_last_charset(void);   /* O41: Content-Type charset, if any */
const char *net_http_last_headers(void);   /* o189: raw response header block */

/* o184: WebSocket ws:// engine (implemented in net.c, pumped from
   browser_tick). WS_MAX mirrors NET_ASYNC_MAX (4 concurrent). Events
   are queued by the pump and drained by jsdom_pump; the caller owns
   any data pointer take_event returns and must kfree it. */
#define WS_MAX 4
/* o217: one reassembled WS message (text or binary, plain or
   permessage-deflate decompressed) may be up to 256 KiB, so a 200 KiB
   binary round trip fits (was 128 KiB, o184). */
#define WS_MSG_CAP 262144u
#define WS_EV_OPEN 1
#define WS_EV_MSG 2
#define WS_EV_ERR 3
#define WS_EV_CLOSE 4
int net_ws_submit(const char *url, int tag, const char *protocols);
int net_ws_get_protocol(int tag, char *out, u32 cap);
int net_ws_send(int tag, const u8 *data, u32 len, int opcode);
int net_ws_close(int tag, u16 code, const char *reason);
void net_ws_abort_tag(int tag);
void net_ws_close_all(void);
bool net_ws_take_event(int *tag_out, int *type_out, int *opcode_out, u8 **data_out, u32 *len_out, int *code_out, char *reason_out, u32 reason_cap);
bool net_ws_pending(void);
u32 net_ws_buffered(int tag);
void net_ws_pump(void);

/* o192: MJPEG stream engine. A dedicated-slot multipart/x-mixed-replace
 * reader for <video>: submit records a request (non-blocking), pump
 * advances it from browser_tick. Frames are handed to the browser via
 * frame_peek/frame_done (one pending frame max, backpressure via the
 * TCP window). pause stops the pump for that stream (resume refreshes
 * the stall clock). close_all aborts every stream (page reset). */
int  net_media_submit(const char *url);
bool net_media_pending(void);
void net_media_pump(void);
void net_media_close_all(void);
void net_media_pause(int tag, bool pause);
bool net_media_frame_peek(int tag, const u8 **data, u32 *len);
void net_media_frame_done(int tag);
void net_media_close_tag(int tag);   /* o193: replay / src change */
bool net_media_seek(int tag, u64 byte_off);   /* o215: Range re-open */
int  net_media_submit_range(const char *url, u64 byte_off);  /* o215 */
bool net_media_stats(int tag, u64 *bytes_out, u32 *frames_out, u64 *total_out);  /* o215 */
bool net_media_take_event(int *tag_out, int *type_out);  /* o193 */
bool net_media_events_pending(void);  /* o193 */
#define MED_EV_PLAY 1   /* o193: event types for net_media_take_event */
#define MED_EV_PAUSE 2
#define MED_EV_ENDED 3
#define MED_EV_ERROR 4
#define AUD_EV_PLAY 1   /* o194: event types for browser_aud_take_event -- same numbering as MED_EV_* */
#define AUD_EV_PAUSE 2
#define AUD_EV_ENDED 3
#define AUD_EV_ERROR 4

/* o200: async download pump. net_dl_pump() runs from browser_tick (after
 * net_media_pump) and advances up to DLP_MAX 4 parallel downloads. The
 * transfer reuses the o187 machinery (http_drain + dl_activate + dl_sink_cb
 * + dl_finish) -- the pump only drives it, so there is exactly one
 * download path. submit() also covers HTTP(S) GET navigations: the caller
 * passes its page sink; the pump drains the body into the sink, and if the
 * headers make it a download the body is instead streamed to /DOWNLOADS.
 * done: 0 in-flight, 1 ok, -1 failed, -2 cancelled. take_done() hands the
 * browser the oldest finished record and frees its slot. submit() returns
 * a per-boot monotonic sequence tag (o200 pump-race: the slot index
 * recycles, so it must not be the identity); cancel_tag/query resolve it
 * by scan. query() reports
 * live progress for about:downloads. A full table returns -1 from submit
 * (the caller then falls back to the synchronous path). */
int  net_dl_submit(const char *url, const char *force_name, bool is_nav, http_sink_fn sink, void *sink_ctx);
void net_dl_pump(void);
bool net_dl_pending(void);
bool net_dl_take_done(int *tag_out, int *done_out, dl_result_t *dl_out, bool *is_nav_out,
                      char *url_out, int url_cap, int *status_out, char *location_out, int location_cap);
bool net_dl_query(int tag, u64 *bytes_out, u64 *total_out, bool *has_total_out,
                  char *path_out, int path_cap);
void net_dl_cancel_tag(int tag);

#endif
