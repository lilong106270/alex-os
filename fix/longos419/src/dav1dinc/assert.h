/* assert.h shim for the Alex OS dav1d port. The dav1d build defines
 * NDEBUG (release semantics, like distribution builds), so assert()
 * is a no-op. The non-NDEBUG branch is kept for host debug builds. */
#ifndef DAV1DINC_ASSERT_H
#define DAV1DINC_ASSERT_H

#ifdef NDEBUG
#define assert(x) ((void)0)
#else
void dav1d_shim_assert_fail(const char *expr, const char *file, int line);
#define assert(x) ((x) ? (void)0 : dav1d_shim_assert_fail(#x, __FILE__, __LINE__))
#endif

#endif /* DAV1DINC_ASSERT_H */
