/* O32: minimal IMAP4rev1 client — plaintext (port 143) verification
 * only: greeting, LOGIN, SELECT INBOX (read EXISTS), LOGOUT. No TLS
 * exists in this kernel, so providers that require encryption are out
 * of reach; the boundary is stated wherever this is surfaced. */
#ifndef LONGOS_IMAP_H
#define LONGOS_IMAP_H
#include "types.h"

/* Returns 0 on success (*exists set), else a short static error tag:
 * "resolve" / "connect" / "greeting" / "login" / "select" / "timeout".
 * The password is used in the LOGIN line only; it is never logged. */
const char *imap_verify(const char *host, u16 port, const char *user,
                        const char *pass, u32 *exists);

/* Pure parsers (host-testable). */
bool imap_tagged_ok(const char *line, const char *tag);
bool imap_parse_exists(const char *line, u32 *exists);

#endif
