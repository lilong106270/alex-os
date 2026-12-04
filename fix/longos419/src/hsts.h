/* O213: HTTP Strict Transport Security (RFC 6797, client side).
 * Table of HSTS hosts (host + max-age + includeSubDomains) persisted
 * in /WEBDATA/HSTS.DB via the webdata framing (magic "HTS1", same
 * shape as the cookie jar). Recording happens only for https
 * responses (an STS header on an http response is ignored, RFC 6797
 * 8.1); enforcement rewrites http:// URLs to https:// for listed
 * hosts (exact match, or a parent with includeSubDomains). Locking
 * mirrors the cookie jar: note() only mutates memory and sets dirty;
 * the flush runs at the cookie-flush sites, never under net_rx_lock.
 * The h2 path in net_https_get returns before the header scan, so
 * h2 responses are not recorded (documented boundary). */
#ifndef LONGOS_HSTS_H
#define LONGOS_HSTS_H
#include "types.h"

#define HSTS_MAX 32
#define HSTS_HOST_MAX 64

typedef struct {
    char host[HSTS_HOST_MAX];   /* lowercase, no port, no trailing dot */
    u32 max_age;                /* seconds, as stored */
    bool include_subdomains;
    u64 expires;                /* epoch seconds (noted time + max_age) */
} hsts_entry_t;

/* Load the table from /WEBDATA/HSTS.DB (once; empty when absent or corrupt). */
void hsts_load_once(void);
/* Flush when dirty (same call sites as cookie_flush_if_dirty). */
void hsts_flush_if_dirty(void);
/* Record a Strict-Transport-Security header value seen on an https
 * response for `host`. Returns true when the table changed. A
 * missing max-age directive ignores the header; max-age=0 deletes
 * the host's entry. */
bool hsts_note(const char *host, const char *sts_value);
/* Rewrite an http:// URL to https:// when the host is HSTS-listed.
 * Returns true when rewritten (out holds the new URL, NUL-terminated);
 * false leaves out untouched (https URLs, unlisted hosts, bad input). */
bool hsts_upgrade_url(const char *url, char *out, u32 out_cap);
/* Direct host query: true when the host is HSTS-listed and unexpired
 * (expired entries are dropped lazily). */
bool hsts_host_listed(const char *host);
/* Accessors for the shell `hsts` command (diagnostic; expired
 * entries are still listed until an enforcement query drops them). */
u32 hsts_count(void);
const hsts_entry_t *hsts_entry(u32 i);

/* Serial dump of the table (shell `hsts` command). */
void hsts_dump(void);

#endif
