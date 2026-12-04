/* libsdkb — runtime-loaded shared library for hello-sdk-dyn.
 * Never linked into the executable; the app finds it only through
 * dlopen("LIBSDKB.SO"). sdkb_fn(x) = x*100 + sdkb_data = x*100 + 77.
 */
long sdkb_data = 77;

long sdkb_fn(long x) {
    return x * 100 + sdkb_data;
}
