/* libsdka — linked-in shared library for hello-sdk-dyn.
 * sdka_fn also prints through the SDK wrappers (the .so links
 * libalexos.a, so its syscall wrappers are its own copies — stateless
 * and safe). sdka_fn(x) = x*10 + sdka_data = x*10 + 111.
 */
#include <alexos.h>

long sdka_data = 111;

long sdka_fn(long x) {
    ax_printf("LIBSDKA fn x=%ld data=%ld\n", x, sdka_data);
    return x * 10 + sdka_data;
}
