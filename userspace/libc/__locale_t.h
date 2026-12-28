#ifndef C___LOCALE_T_H
#define C___LOCALE_T_H

#include "__kos_c.h"
__KOS_BEGIN_C

// locale_t, for the headers whose functions take one (locale.h has the
// rest). KOS has one locale, "C", so every locale_t is that one.
typedef struct __kos_locale* locale_t;

__KOS_END_C
#endif // C___LOCALE_T_H
