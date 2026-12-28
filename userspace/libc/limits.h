#ifndef C_LIMITS_H
#define C_LIMITS_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The ranges of the integer types (int is 32 bits; long and pointers 64).

#define CHAR_BIT 8
#define SCHAR_MIN (-128)
#define SCHAR_MAX 127
#define UCHAR_MAX 255
// Plain char is unsigned on arm64 (unless -fsigned-char).
#ifdef __CHAR_UNSIGNED__
#define CHAR_MIN 0
#define CHAR_MAX UCHAR_MAX
#else
#define CHAR_MIN SCHAR_MIN
#define CHAR_MAX SCHAR_MAX
#endif
#define SHRT_MIN (-32767 - 1)
#define SHRT_MAX 32767
#define USHRT_MAX 65535
#define INT_MIN (-2147483647 - 1)
#define INT_MAX 2147483647
#define UINT_MAX 4294967295U
#define LONG_MIN (-9223372036854775807L - 1)
#define LONG_MAX 9223372036854775807L
#define ULONG_MAX 18446744073709551615UL
#define LLONG_MIN (-9223372036854775807LL - 1)
#define LLONG_MAX 9223372036854775807LL
#define ULLONG_MAX 18446744073709551615ULL
#define PATH_MAX 4096
// The longest file name.
#define NAME_MAX 255
// The most bytes a character can take (UTF-8: 4).
#define MB_LEN_MAX 4
// regex.h: the most a {m,n} repeat may count, and the longest [:class:]
// name.
#define RE_DUP_MAX 255
#define CHARCLASS_NAME_MAX 14
#define SSIZE_MAX LONG_MAX

__KOS_END_C
#endif //C_LIMITS_H
