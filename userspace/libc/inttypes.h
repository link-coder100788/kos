#ifndef C_INTTYPES_H
#define C_INTTYPES_H

#include "__kos_c.h"
__KOS_BEGIN_C

// stdint.h, and printf conversions for its types: printf("%" PRIu64, n).

__KOS_END_C
#include "stdint.h"
__KOS_BEGIN_C

#define PRId8 "d"
#define PRId16 "d"
#define PRId32 "d"
#define PRId64 "ld"
#define PRIi64 "li"
#define PRIu8 "u"
#define PRIu16 "u"
#define PRIu32 "u"
#define PRIu64 "lu"
#define PRIx8 "x"
#define PRIx16 "x"
#define PRIx32 "x"
#define PRIx64 "lx"
#define PRIX64 "lX"
#define PRIdPTR "ld"
#define PRIuPTR "lu"
#define PRIxPTR "lx"
#define PRIdMAX "ld"
#define PRIuMAX "lu"

__KOS_END_C
#endif //C_INTTYPES_H
