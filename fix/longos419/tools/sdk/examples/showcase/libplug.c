/* libplug — runtime plugin for the showcase example (N10).
 * Built as a shared library and loaded by SHOWCASE.ELF with dlopen()
 * at run time (never linked in). Build:
 *   alexos-cc --shared -o LIBPLUG.SO libplug.c
 */
#include <alexos.h>

long plug_data = 4242;

long plug_fn(long x) {
    return x * 3 + 7;
}

const char *plug_name(void) {
    return "libplug-1.0";
}
