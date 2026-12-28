#ifndef C___KOS_C_H
#define C___KOS_C_H

// C linkage for the library's declarations when C++ includes its headers:
// each header puts its declarations between __KOS_BEGIN_C and __KOS_END_C
// (and steps out of them around its own #includes, which in C++ may be
// libc++'s headers, with templates). Nothing in C.
#ifdef __cplusplus
#  define __KOS_BEGIN_C extern "C" {
#  define __KOS_END_C }
#else
#  define __KOS_BEGIN_C
#  define __KOS_END_C
#endif

#endif // C___KOS_C_H
