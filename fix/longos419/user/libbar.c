/* N6-2 probe library: libbar (SONAME LIBBAR.SO), depends on libfoo.
   bar_fn(1) = foo_fn(1) + foo_data + bar_data = 112 + 111 + 222 = 445. */
extern long foo_data;
long foo_fn(long);
long bar_data = 222;
long bar_fn(long x) { return foo_fn(x) + foo_data + bar_data; }
