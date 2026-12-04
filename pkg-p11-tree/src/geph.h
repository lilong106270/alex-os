/* O52/O53: Geph client integration — secret-key store (/GEPH.CFG,
   key=value, same plaintext-on-local-volume honesty as /ACCOUNTS.TXT)
   plus a supervisor that, when the Settings → Network switch is on,
   assembles the geph5-client YAML config (/GEPH5.YML, from the
   client's official template in geph_yaml.h) and spawns /GEPH.BIN as
   a Linux-personality process; switching off terminates the process
   group. Status is real: ON means a socket is listening on the
   SOCKS5 port (9909).

   O53 note: the bundled client is geph5-client. The previous geph4
   v4.99.32 build cannot authenticate with a secret key at all — its
   connect tunnel constructs credentials only for AuthPassword and
   hits todo!() for keypair auth (src/connect/tunnel.rs) — while
   geph5's Credential::Secret is a first-class citizen. */
#ifndef GEPH_H
#define GEPH_H
#include "types.h"

enum { GEPH_OFF = 0, GEPH_STARTING = 1, GEPH_ON = 2, GEPH_EXITED = 3 };

bool geph_config_load(void);          /* true when a secret key is on file */
void geph_config_save(const char *key);
bool geph_configured(void);
const char *geph_key(void);           /* form prefill only; never rendered */
bool geph_binary_present(void);       /* /GEPH.BIN exists on the root volume */

bool geph_start(void);                /* write config + spawn; false if unconfigured */
void geph_stop(void);                 /* terminate the process group */
void geph_poll(void);                 /* 1 Hz: reap exits, detect SOCKS5 listen */
int  geph_status(void);               /* GEPH_* */
int  geph_exit_code(void);            /* valid when status == GEPH_EXITED */

#endif
