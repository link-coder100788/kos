#ifndef C___KOS_C_H
#define C___KOS_C_H

// C linkage for the library's declarations when C++ includes its headers:
// each header puts its declarations between __KOS_BEGIN_C and __KOS_END_C
// (and steps out of them around its own #includes, which in C++ may be
// libc++'s headers, with templates). Nothing in C.
// __KOS_NOTHROW follows a function's declaration: C functions don't throw,
// so C++ sees them as noexcept (as glibc's __THROW does), and code that
// redeclares them that way (HotSpot) agrees. Not on functions that call
// back into the program (qsort, bsearch, pthread_once, pthread_create).
#ifdef __cplusplus
#  define __KOS_BEGIN_C extern "C" {
#  define __KOS_END_C }
#  define __KOS_NOTHROW noexcept
#else
#  define __KOS_BEGIN_C
#  define __KOS_END_C
#  define __KOS_NOTHROW
#endif

#endif // C___KOS_C_H
