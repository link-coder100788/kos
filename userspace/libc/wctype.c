// wctype.h: wide character classes, ASCII exactly and a rough guess above
// it (see wctype.h).

#include "wctype.h"
#include "string.h"

static int is_unicode_space(wint_t c) {
    return c == 0x85 || c == 0x1680 || (c >= 0x2000 && c <= 0x2006) || (c >= 0x2008 && c <= 0x200a)
        || c == 0x2028 || c == 0x2029 || c == 0x205f || c == 0x3000;
}

// Printable above ASCII: not C1 controls, surrogates or non-characters.
static int is_unicode_print(wint_t c) {
    return c >= 0xa0 && c <= 0x10ffff && !(c >= 0xd800 && c <= 0xdfff) && c != 0xfffe && c != 0xffff
        && c != 0x2028 && c != 0x2029;
}

// Latin-1 punctuation and symbols (¡ to ¿, × and ÷).
static int is_latin1_punct(wint_t c) {
    return (c >= 0xa1 && c <= 0xbf && c != 0xaa && c != 0xb5 && c != 0xba) || c == 0xd7 || c == 0xf7;
}

int iswdigit(wint_t c) { return c >= '0' && c <= '9'; }
int iswxdigit(wint_t c) { return iswdigit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
int iswupper(wint_t c) { return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7); }
int iswlower(wint_t c) { return (c >= 'a' && c <= 'z') || (c >= 0xdf && c <= 0xff && c != 0xf7); }
int iswblank(wint_t c) { return c == ' ' || c == '\t' || c == 0x1680 || c == 0x3000 || (c >= 0x2000 && c <= 0x2006) || (c >= 0x2008 && c <= 0x200a); }
int iswspace(wint_t c) { return c == ' ' || (c >= '\t' && c <= '\r') || is_unicode_space(c); }
int iswcntrl(wint_t c) { return c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0x2028 || c == 0x2029; }

int iswalpha(wint_t c) {
    if (c < 0x80) return (c | 32) >= 'a' && (c | 32) <= 'z';
    return is_unicode_print(c) && !is_unicode_space(c) && c != 0xa0 && !is_latin1_punct(c);
}

int iswalnum(wint_t c) { return iswalpha(c) || iswdigit(c); }
int iswprint(wint_t c) { return (c >= 0x20 && c < 0x7f) || is_unicode_print(c); }
int iswgraph(wint_t c) { return iswprint(c) && !iswspace(c) && c != ' ' && c != 0xa0; }
int iswpunct(wint_t c) { return iswgraph(c) && !iswalnum(c); }

wint_t towlower(wint_t c) { return iswupper(c) ? c + 32 : c; }

wint_t towupper(wint_t c) {
    // ß has no one-character upper case; ÿ's (Ÿ) is outside Latin-1.
    if (c == 0xdf) return c;
    if (c == 0xff) return 0x178;
    return iswlower(c) ? c - 32 : c;
}

static const char* const classes[] = {
    "alnum", "alpha", "blank", "cntrl", "digit", "graph", "lower", "print", "punct", "space", "upper", "xdigit",
};

wctype_t wctype(const char* name) {
    for (unsigned i = 0; i < sizeof classes / sizeof *classes; i++)
        if (!strcmp(name, classes[i])) return i + 1;
    return 0;
}

int iswctype(wint_t c, wctype_t type) {
    switch (type) {
        case 1: return iswalnum(c);
        case 2: return iswalpha(c);
        case 3: return iswblank(c);
        case 4: return iswcntrl(c);
        case 5: return iswdigit(c);
        case 6: return iswgraph(c);
        case 7: return iswlower(c);
        case 8: return iswprint(c);
        case 9: return iswpunct(c);
        case 10: return iswspace(c);
        case 11: return iswupper(c);
        case 12: return iswxdigit(c);
        default: return 0;
    }
}

// wctrans: "tolower" and "toupper", told apart by address.
static const int to_lower = 1, to_upper = 2;

wctrans_t wctrans(const char* name) {
    if (!strcmp(name, "tolower")) return &to_lower;
    if (!strcmp(name, "toupper")) return &to_upper;
    return 0;
}

wint_t towctrans(wint_t c, wctrans_t t) {
    if (t == &to_lower) return towlower(c);
    if (t == &to_upper) return towupper(c);
    return c;
}
