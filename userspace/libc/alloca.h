#ifndef C_ALLOCA_H
#define C_ALLOCA_H

#include "__kos_c.h"
__KOS_BEGIN_C

// alloca(n): n bytes on the caller's stack, gone when it returns. The
// compiler does it (clang's builtin); tcc has none on arm64.

__KOS_END_C
#include "stdint.h"
__KOS_BEGIN_C

#if defined(__clang__) || defined(__GNUC__)
#define alloca(n) __builtin_alloca(n)
#endif

__KOS_END_C
#endif //C_ALLOCA_H
