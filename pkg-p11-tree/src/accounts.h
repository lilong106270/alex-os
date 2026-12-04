/* O32: online account (one mail account) — model + persistence in
 * /ACCOUNTS.TXT (key=value, same style as /SYS.CFG). The password is
 * stored plaintext on the local data volume: documented boundary,
 * same threat model as the boot PIN hash file. It is masked on
 * screen and never written to any log. */
#ifndef LONGOS_ACCOUNTS_H
#define LONGOS_ACCOUNTS_H
#include "types.h"

typedef struct {
    bool configured;
    char email[48];
    char host[64];
    u16  port;
    char user[48];
    char pass[48];
} account_t;

extern account_t g_account;

bool accounts_load(void);        /* false when no file / not configured */
void accounts_save(void);        /* empty state clears the account */
void accounts_set(const char *email, const char *host, u16 port,
                  const char *user, const char *pass);
void accounts_clear(void);

/* Runs imap_verify() for the configured account and remembers the
 * outcome for the settings page. ok -> last_exists valid. */
void accounts_verify(void);
extern bool acct_last_done, acct_last_ok;
extern u32  acct_last_exists;
extern char acct_last_err[16];

#endif
