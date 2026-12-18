// Wide characters and UTF-8 (wchar.h, and stdlib.h's multibyte
// functions).

#include "wchar.h"
#include "stdlib.h"
#include "errno.h"

size_t wcslen(const wchar_t* s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int wcscmp(const wchar_t* a, const wchar_t* b) {
    while (*a && *a == *b) a++, b++;
    return *a < *b ? -1 : *a > *b;
}

wchar_t* wcscpy(wchar_t* to, const wchar_t* from) {
    wchar_t* d = to;
    while ((*d++ = *from++)) {}
    return to;
}

wchar_t* wcschr(const wchar_t* s, wchar_t c) {
    for (;; s++) {
        if (*s == c) return (wchar_t*)s;
        if (!*s) return NULL;
    }
}

// ---- widths ----------------------------------------------------------------------
// After Markus Kuhn's wcwidth: the main ranges of combining marks (zero
// columns) and of wide East Asian characters and emoji (two columns).

typedef struct { unsigned int first, last; } range_t;

static const range_t ZERO_WIDTH[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x05BF, 0x05BF},
    {0x05C1, 0x05C2}, {0x05C4, 0x05C5}, {0x05C7, 0x05C7}, {0x0610, 0x061A},
    {0x064B, 0x065F}, {0x0670, 0x0670}, {0x06D6, 0x06DC}, {0x06DF, 0x06E4},
    {0x06E7, 0x06E8}, {0x06EA, 0x06ED}, {0x0711, 0x0711}, {0x0730, 0x074A},
    {0x07A6, 0x07B0}, {0x0900, 0x0902}, {0x093C, 0x093C}, {0x0941, 0x0948},
    {0x094D, 0x094D}, {0x0951, 0x0957}, {0x0962, 0x0963}, {0x0E31, 0x0E31},
    {0x0E34, 0x0E3A}, {0x0E47, 0x0E4E}, {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF},
    {0x200B, 0x200F}, {0x202A, 0x202E}, {0x2060, 0x2064}, {0x20D0, 0x20FF},
    {0xFE00, 0xFE0F}, {0xFE20, 0xFE2F}, {0xFEFF, 0xFEFF}, {0xE0100, 0xE01EF},
};

static const range_t DOUBLE_WIDTH[] = {
    {0x1100, 0x115F}, {0x231A, 0x231B}, {0x2329, 0x232A}, {0x23E9, 0x23EC},
    {0x23F0, 0x23F0}, {0x23F3, 0x23F3}, {0x25FD, 0x25FE}, {0x2614, 0x2615},
    {0x2648, 0x2653}, {0x267F, 0x267F}, {0x2693, 0x2693}, {0x26A1, 0x26A1},
    {0x26AA, 0x26AB}, {0x26BD, 0x26BE}, {0x26C4, 0x26C5}, {0x26CE, 0x26CE},
    {0x26D4, 0x26D4}, {0x26EA, 0x26EA}, {0x26F2, 0x26F3}, {0x26F5, 0x26F5},
    {0x26FA, 0x26FA}, {0x26FD, 0x26FD}, {0x2705, 0x2705}, {0x270A, 0x270B},
    {0x2728, 0x2728}, {0x274C, 0x274C}, {0x274E, 0x274E}, {0x2753, 0x2755},
    {0x2757, 0x2757}, {0x2795, 0x2797}, {0x27B0, 0x27B0}, {0x27BF, 0x27BF},
    {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50}, {0x2B55, 0x2B55}, {0x2E80, 0x303E},
    {0x3041, 0x33FF}, {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xA000, 0xA4CF},
    {0xA960, 0xA97F}, {0xAC00, 0xD7A3}, {0xF900, 0xFAFF}, {0xFE10, 0xFE19},
    {0xFE30, 0xFE6F}, {0xFF00, 0xFF60}, {0xFFE0, 0xFFE6}, {0x16FE0, 0x16FE4},
    {0x17000, 0x18AFF}, {0x1B000, 0x1B16F}, {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF},
    {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F200, 0x1F251}, {0x1F300, 0x1F64F},
    {0x1F680, 0x1F6FF}, {0x1F7E0, 0x1F7EB}, {0x1F900, 0x1F9FF}, {0x1FA70, 0x1FAFF},
    {0x20000, 0x2FFFD}, {0x30000, 0x3FFFD},
};

static int in_ranges(unsigned int c, const range_t* r, size_t n) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (c < r[mid].first) hi = mid;
        else if (c > r[mid].last) lo = mid + 1;
        else return 1;
    }
    return 0;
}

int wcwidth(wchar_t wc) {
    unsigned int c = (unsigned int)wc;
    if (c == 0) return 0;
    if (c < 32 || (c >= 0x7F && c < 0xA0)) return -1;
    if (c > 0x10FFFF) return -1;
    if (in_ranges(c, ZERO_WIDTH, sizeof ZERO_WIDTH / sizeof *ZERO_WIDTH)) return 0;
    if (in_ranges(c, DOUBLE_WIDTH, sizeof DOUBLE_WIDTH / sizeof *DOUBLE_WIDTH)) return 2;
    return 1;
}

int wcswidth(const wchar_t* s, size_t n) {
    int total = 0;
    for (size_t i = 0; i < n && s[i]; i++) {
        int w = wcwidth(s[i]);
        if (w < 0) return -1;
        total += w;
    }
    return total;
}

// ---- UTF-8 -----------------------------------------------------------------------

size_t mbrtowc(wchar_t* out, const char* s, size_t n, mbstate_t* state) {
    (void)state;
    if (!s) return 0;
    if (n == 0) return (size_t)-2;
    const unsigned char* p = (const unsigned char*)s;
    unsigned int c = p[0], need, min;
    if (c < 0x80) {
        if (out) *out = (wchar_t)c;
        return c ? 1 : 0;
    }
    if (c >= 0xC2 && c <= 0xDF) need = 1, c &= 0x1F, min = 0x80;
    else if (c >= 0xE0 && c <= 0xEF) need = 2, c &= 0x0F, min = 0x800;
    else if (c >= 0xF0 && c <= 0xF4) need = 3, c &= 0x07, min = 0x10000;
    else goto bad;
    for (unsigned int i = 1; i <= need; i++) {
        if (i >= n) return (size_t)-2;
        if ((p[i] & 0xC0) != 0x80) goto bad;
        c = c << 6 | (p[i] & 0x3F);
    }
    // Overlong forms, surrogates and beyond U+10FFFF aren't UTF-8.
    if (c < min || (c >= 0xD800 && c <= 0xDFFF) || c > 0x10FFFF) goto bad;
    if (out) *out = (wchar_t)c;
    return need + 1;
bad:
    errno = EILSEQ;
    return (size_t)-1;
}

size_t wcrtomb(char* s, wchar_t wc, mbstate_t* state) {
    (void)state;
    char buf[4];
    if (!s) s = buf;
    unsigned int c = (unsigned int)wc;
    if (c < 0x80) {
        s[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        s[0] = (char)(0xC0 | c >> 6);
        s[1] = (char)(0x80 | (c & 0x3F));
        return 2;
    }
    if ((c >= 0xD800 && c <= 0xDFFF) || c > 0x10FFFF) {
        errno = EILSEQ;
        return (size_t)-1;
    }
    if (c < 0x10000) {
        s[0] = (char)(0xE0 | c >> 12);
        s[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        s[2] = (char)(0x80 | (c & 0x3F));
        return 3;
    }
    s[0] = (char)(0xF0 | c >> 18);
    s[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    s[2] = (char)(0x80 | ((c >> 6) & 0x3F));
    s[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

size_t mbrlen(const char* s, size_t n, mbstate_t* state) {
    return mbrtowc(NULL, s, n, state);
}

int mbsinit(const mbstate_t* state) {
    (void)state;
    return 1;
}

size_t mbsrtowcs(wchar_t* to, const char** from, size_t n, mbstate_t* state) {
    const char* s = *from;
    size_t count = 0;
    while (!to || count < n) {
        wchar_t c;
        size_t k = mbrtowc(&c, s, 4, state);
        if (k == (size_t)-1 || k == (size_t)-2) {
            errno = EILSEQ;
            if (to) *from = s;
            return (size_t)-1;
        }
        if (to) to[count] = c;
        if (k == 0) {
            if (to) *from = NULL;
            return count;
        }
        s += k;
        count++;
    }
    *from = s;
    return count;
}

size_t wcsrtombs(char* to, const wchar_t** from, size_t n, mbstate_t* state) {
    const wchar_t* w = *from;
    size_t count = 0;
    for (;; w++) {
        char buf[4];
        size_t k = wcrtomb(buf, *w, state);
        if (k == (size_t)-1) {
            if (to) *from = w;
            return (size_t)-1;
        }
        if (to && count + k > n) break;
        if (*w == 0) {
            if (to) {
                to[count] = 0;
                *from = NULL;
            }
            return count;
        }
        if (to) for (size_t i = 0; i < k; i++) to[count + i] = buf[i];
        count += k;
    }
    *from = w;
    return count;
}

wint_t btowc(int c) {
    return c >= 0 && c < 0x80 ? (wint_t)c : WEOF;
}

int wctob(wint_t c) {
    return c >= 0 && c < 0x80 ? (int)c : -1;
}

// ---- stdlib.h's multibyte functions ----------------------------------------------

int mblen(const char* s, size_t n) {
    if (!s) return 0;   // UTF-8 has no shift states
    size_t k = mbrtowc(NULL, s, n, NULL);
    return k == (size_t)-1 || k == (size_t)-2 ? -1 : (int)k;
}

int mbtowc(wchar_t* out, const char* s, size_t n) {
    if (!s) return 0;
    size_t k = mbrtowc(out, s, n, NULL);
    return k == (size_t)-1 || k == (size_t)-2 ? -1 : (int)k;
}

int wctomb(char* s, wchar_t c) {
    if (!s) return 0;
    size_t k = wcrtomb(s, c, NULL);
    return k == (size_t)-1 ? -1 : (int)k;
}

size_t mbstowcs(wchar_t* to, const char* from, size_t n) {
    return mbsrtowcs(to, &from, n, NULL);
}

size_t wcstombs(char* to, const wchar_t* from, size_t n) {
    return wcsrtombs(to, &from, n, NULL);
}
