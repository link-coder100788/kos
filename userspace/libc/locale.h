#ifndef C_LOCALE_H
#define C_LOCALE_H

// KOS has one locale, "C": numbers with a "." and no grouping.

#define LC_ALL 0
#define LC_COLLATE 1
#define LC_CTYPE 2
#define LC_MONETARY 3
#define LC_NUMERIC 4
#define LC_TIME 5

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
};

// "C" for NULL, "", "C" or "POSIX"; NULL (not available) for any other.
char* setlocale(int category, const char* locale);
// The "C" locale's number formatting: decimal_point ".", the other strings
// "", and the chars CHAR_MAX (127: not given). Don't change it.
struct lconv* localeconv(void);

#endif //C_LOCALE_H
