#ifndef C_LOCALE_H
#define C_LOCALE_H

#include "__kos_c.h"
__KOS_BEGIN_C

// KOS has one locale, "C": numbers with a "." and no grouping.

#define LC_ALL 0
#define LC_COLLATE 1
#define LC_CTYPE 2
#define LC_MONETARY 3
#define LC_NUMERIC 4
#define LC_TIME 5
#define LC_MESSAGES 6

__KOS_END_C
#include "__locale_t.h"
__KOS_BEGIN_C

// POSIX 2008's locale objects. Every one is the "C" locale: newlocale
// gives one for NULL, "", "C", "POSIX", "C.UTF-8" or "C.utf8" (fails with
// ENOENT for any other name), and the *_l functions (ctype.h, stdlib.h,
// string.h, time.h) do what the plain ones do.
#define LC_COLLATE_MASK (1 << LC_COLLATE)
#define LC_CTYPE_MASK (1 << LC_CTYPE)
#define LC_MONETARY_MASK (1 << LC_MONETARY)
#define LC_NUMERIC_MASK (1 << LC_NUMERIC)
#define LC_TIME_MASK (1 << LC_TIME)
#define LC_MESSAGES_MASK (1 << LC_MESSAGES)
#define LC_ALL_MASK (LC_COLLATE_MASK | LC_CTYPE_MASK | LC_MONETARY_MASK | LC_NUMERIC_MASK | LC_TIME_MASK | LC_MESSAGES_MASK)
#define LC_GLOBAL_LOCALE ((locale_t)-1)

locale_t newlocale(int category_mask, const char* name, locale_t base) __KOS_NOTHROW;
locale_t duplocale(locale_t locale) __KOS_NOTHROW;
void freelocale(locale_t locale) __KOS_NOTHROW;
// The calling thread's locale before; a NULL argument only asks.
locale_t uselocale(locale_t locale) __KOS_NOTHROW;

struct lconv {
    char* decimal_point;
    char* thousands_sep;
    char* grouping;
    char* int_curr_symbol;
    char* currency_symbol;
    char* mon_decimal_point;
    char* mon_thousands_sep;
    char* mon_grouping;
    char* positive_sign;
    char* negative_sign;
    char int_frac_digits;
    char frac_digits;
    char p_cs_precedes;
    char p_sep_by_space;
    char n_cs_precedes;
    char n_sep_by_space;
    char p_sign_posn;
    char n_sign_posn;
    char int_p_cs_precedes;
    char int_p_sep_by_space;
    char int_n_cs_precedes;
    char int_n_sep_by_space;
    char int_p_sign_posn;
    char int_n_sign_posn;
};

// "C" for NULL, "", "C" or "POSIX"; NULL (not available) for any other.
char* setlocale(int category, const char* locale) __KOS_NOTHROW;
// The "C" locale's number formatting: decimal_point ".", the other strings
// "", and the chars CHAR_MAX (127: not given). Don't change it.
struct lconv* localeconv(void);

__KOS_END_C
#endif //C_LOCALE_H
