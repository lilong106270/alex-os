#ifndef LONGOS_PKG_H
#define LONGOS_PKG_H
/* o100: native package manager (simple, no dependency solving).
   Repo layout on the server: <base>/INDEX.TXT lists packages,
   <base>/<file> is the .apkg. Local state under /var/lib/pkg/:
   INDEX (cached), REPO (base url), <name>.list (installed files).
   All functions return 0 on success, else error text; progress and
   results are reported on the serial line as [PKG] markers. */
const char* pkg_update(const char* base_url);
const char* pkg_list(void);
const char* pkg_install(const char* name);
const char* pkg_remove(const char* name);
/* Store-channel install (N9-supplement): fetch an .apkg from a
   direct URL (no repo index), verify the catalog's optional
   sha256 / Ed25519 fields under the unified signature policy,
   derive the package name from its own /APPS/<name>/MANIFEST.TXT,
   install and register it. On success the name is copied to
   name_out (when non-null). */
const char* pkg_install_url(const char* url, const char* shahex, const char* sighex, char* name_out, u32 name_cap);
#endif
