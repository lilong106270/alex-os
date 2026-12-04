#ifndef APPREG_H
#define APPREG_H
#include "types.h"
/* Developer platform v1, N8: the application registry.
 *
 * The registry is the single authority for "which applications
 * exist". Enumeration order:
 *   [0..6]  built-in entries - the WM's own windows (terminal, user
 *           shell, files, system, browser, store, settings). Their
 *           entry is a "wm:<key>" pseudo-path; they cannot be
 *           removed. Registered from a static table in appreg.c.
 *   [7..]   disk entries - one per /APPS/<name>/MANIFEST.TXT.
 *
 * A manifest is a key=value text file (see appreg.c for the format).
 * Deleting the manifest (or its directory) deregisters the app.
 * Write points: store.c authors a manifest after a successful
 * install; pkg.c rescans after install/remove (a package shipping
 * /APPS/<name>/MANIFEST.TXT registers itself); the ush `appreg`
 * tool rescans and removes on demand.
 *
 * loader: "native" (the default) or "lx" (L1: a Linux-personality
 * binary, launched via process_spawn_linux). Any other value is
 * rejected loudly at scan time, never silently misparsed.
 */
#define APPREG_MAX       19   /* 7 builtins + 12 disk apps */
#define APPREG_NBUILTIN  7

typedef struct {
    char name[24];       /* unique id, [A-Za-z0-9-_]{1,23} */
    char title[44];
    char entry[128];     /* absolute ELF path, or "wm:<key>" */
    char dir[64];        /* /APPS/<name> for disk apps, "" else */
    char icon[4];        /* 1-2 char glyph for the desktop icon */
    char version[16];
    char category[20];
    char loader[8];      /* "native" | "lx" */
    char caps[64];       /* declared capabilities (display only) */
    char wmkey[12];      /* builtins: WM window key, "" otherwise */
    bool builtin;
} appreg_entry_t;

void appreg_ensure(void);                 /* load builtins + first scan */
void appreg_rescan(void);                 /* rebuild disk entries from /APPS */
int  appreg_count(void);
const appreg_entry_t *appreg_get(int idx);
const appreg_entry_t *appreg_find(const char *name);   /* case-insensitive */
void appreg_dump_serial(void);            /* [APPREG] app ... lines + total */

/* Store write point: author /APPS/<name>/MANIFEST.TXT for a store
 * app whose ELF landed at /<name>.ELF, then rescan. */
void appreg_store_register(const char *name, const char *title);

/* Deregister + uninstall a disk app: removes every file in its
 * /APPS/<name> directory, the directory itself, and (for store
 * apps) the payload ELF the manifest points at. Returns 0 on
 * success or a static error string. Builtins refuse. */
const char *appreg_remove(const char *name);

#endif
