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
#endif
