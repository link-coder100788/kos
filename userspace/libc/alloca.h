#ifndef C_ALLOCA_H
#define C_ALLOCA_H

// alloca(n): n bytes on the caller's stack, gone when it returns. The
// compiler does it (clang's builtin); tcc has none on arm64.

#include "stdint.h"

#if defined(__clang__) || defined(__GNUC__)
#define alloca(n) __builtin_alloca(n)
#endif

#endif //C_ALLOCA_H
