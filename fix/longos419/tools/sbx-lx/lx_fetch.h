/* lx_fetch.h -- LX renderer fetch adapter (Stage 5). */
#ifndef SBX_LX_FETCH_H
#define SBX_LX_FETCH_H
#include "types.h"
#include "sbx_ipc.h"

/* FETCH_RESP (H->R) handler: route a decoded payload to the job table
 * (headers/chunk/done). Called from main.c's dispatch. */
void lx_fetch_on_resp(const u8 *payload, u32 plen);
/* Multipart body builder (net_mp_* backing). Returns body length, 0 on error. */
u32 lx_mp_build(void *mp, u8 *out, u32 cap, char *ctype_out, u32 ctype_cap);
/* Collecting sink for net_https_get. */
bool lx_cap_sink(void *ctx, const u8 *data, u32 n);

#endif /* SBX_LX_FETCH_H */
/* WS_EVENT (H->R) handler: enqueue one event. */
void lx_ws_on_event(const u8 *payload, u32 plen);
