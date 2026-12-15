#ifndef C_CTYPE_H
#define C_CTYPE_H

// Character classes, for ASCII only (KOS has only the "C" locale). Each
// takes a character as an int (an unsigned char's value, or EOF) and
// returns nonzero if it's in the class, else 0; bytes above 127 are in
// none of them. Pass a char through (unsigned char) first, as everywhere.

// '0'-'9'.
static inline int isdigit(int c) { return c >= '0' && c <= '9'; }
// 'A'-'Z'.
static inline int isupper(int c) { return c >= 'A' && c <= 'Z'; }
// 'a'-'z'.
static inline int islower(int c) { return c >= 'a' && c <= 'z'; }
// A letter, either case.
static inline int isalpha(int c) { return isupper(c) || islower(c); }
// A letter or a digit.
static inline int isalnum(int c) { return isalpha(c) || isdigit(c); }
// A hex digit: 0-9, a-f, A-F.
static inline int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
// Space, \t, \n, \v, \f or \r.
static inline int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
// Space or \t.
static inline int isblank(int c) { return c == ' ' || c == '\t'; }
// A control character: 0-31 and 127 (DEL).
static inline int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
// Printable, space included: 32-126.
static inline int isprint(int c) { return c >= 32 && c < 127; }
// Printable and visible, so not space: 33-126.
static inline int isgraph(int c) { return c > 32 && c < 127; }
// Visible but not a letter or digit: !"#$%&'()*+,-./:;<=>?@[\]^_`{|}~
static inline int ispunct(int c) { return isgraph(c) && !isalnum(c); }

// The other case of a letter; anything else comes back unchanged.
static inline int toupper(int c) { return islower(c) ? c - 'a' + 'A' : c; }
static inline int tolower(int c) { return isupper(c) ? c - 'A' + 'a' : c; }

#endif //C_CTYPE_H
