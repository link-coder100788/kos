#ifndef C_WCTYPE_H
#define C_WCTYPE_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Wide character classes (wctype.c). ASCII is classified exactly. Above
// it, KOS has no Unicode tables: the Unicode spaces are spaces, other
// printable characters count as letters (so words in any script match
// [[:alpha:]] and \w), and case maps only within Latin-1.

__KOS_END_C
#include "wchar.h"
__KOS_BEGIN_C

typedef unsigned long wctype_t;
typedef const int* wctrans_t;

int iswalnum(wint_t c) __KOS_NOTHROW;
int iswalpha(wint_t c) __KOS_NOTHROW;
int iswblank(wint_t c) __KOS_NOTHROW;
int iswcntrl(wint_t c) __KOS_NOTHROW;
int iswdigit(wint_t c) __KOS_NOTHROW;
int iswgraph(wint_t c) __KOS_NOTHROW;
int iswlower(wint_t c) __KOS_NOTHROW;
int iswprint(wint_t c) __KOS_NOTHROW;
int iswpunct(wint_t c) __KOS_NOTHROW;
int iswspace(wint_t c) __KOS_NOTHROW;
int iswupper(wint_t c) __KOS_NOTHROW;
int iswxdigit(wint_t c) __KOS_NOTHROW;
wint_t towlower(wint_t c) __KOS_NOTHROW;
wint_t towupper(wint_t c) __KOS_NOTHROW;
// A class by name ("alpha", "digit"...; 0 if there's none), and whether c
// is in it.
wctype_t wctype(const char* name) __KOS_NOTHROW;
int iswctype(wint_t c, wctype_t type) __KOS_NOTHROW;
wctrans_t wctrans(const char* name) __KOS_NOTHROW;
wint_t towctrans(wint_t c, wctrans_t t) __KOS_NOTHROW;

// The same, given a locale (every one is "C": see locale.h; wide.c).
#include "__locale_t.h"
int iswalnum_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswalpha_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswblank_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswcntrl_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswdigit_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswgraph_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswlower_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswprint_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswpunct_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswspace_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswupper_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswxdigit_l(wint_t c, locale_t l) __KOS_NOTHROW;
wint_t towlower_l(wint_t c, locale_t l) __KOS_NOTHROW;
wint_t towupper_l(wint_t c, locale_t l) __KOS_NOTHROW;
int iswctype_l(wint_t c, wctype_t type, locale_t l) __KOS_NOTHROW;

__KOS_END_C
#endif //C_WCTYPE_H
