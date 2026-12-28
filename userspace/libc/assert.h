// No include guard: each include sees the NDEBUG of the moment, as the
// standard says.

#include "__kos_c.h"

#undef assert
#ifdef NDEBUG
#define assert(e) ((void)0)
#else
// Prints the failed condition and where it is, then exits.
#ifdef __cplusplus
extern "C"
#endif
__attribute__((noreturn)) void __assert_fail(const char* expr, const char* file, int line) __KOS_NOTHROW;
#define assert(e) ((e) ? (void)0 : __assert_fail(#e, __FILE__, __LINE__))
#endif
