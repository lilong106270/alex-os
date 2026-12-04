/* urlutil.c — o214: pure URL/site/origin helpers (no kernel deps).
 * "Site" = scheme + registrable domain (RFC 6797 / HTML "site" notion),
 * port is NOT part of a site. Origin = scheme + host + normalized port.
 * Registrable domain is approximated as the last two labels (no PSL in
 * the kernel); IP literals and single-label hosts are their own site.
 * Host unit test: tools/test_urlutil_host.c (host cc, no QEMU). */
#ifndef URLUTIL_H
#define URLUTIL_H
#include "types.h"

typedef struct { char scheme[16]; char host[256]; u16 port; char path[1024]; bool ok; } url_parts_t;

bool url_parse(const char *url, url_parts_t *out);
u16  url_default_port(const char *scheme);
bool url_reg_domain(const char *host, char *out, u32 cap);
bool url_site(const char *url, char *out, u32 cap);
bool url_same_origin(const char *a, const char *b);
bool url_same_site(const char *a, const char *b);
#endif
