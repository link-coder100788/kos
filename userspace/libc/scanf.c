// The scanf family: sscanf, fscanf, scanf and their v versions. One reader
// does the work, over a string or a FILE (which gets back the one
// character it looked at past the end of a field, with ungetc).

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "ctype.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char* s;   // reading a string, or
    FILE* f;         // a stream
    int count;       // characters read so far, for %n
} in_t;

static int get(in_t* in) {
    int c;
    if (in->f) {
        c = fgetc(in->f);
    } else {
        c = *in->s ? (unsigned char)*in->s++ : EOF;
    }
    if (c != EOF) in->count++;
    return c;
}

static void unget(in_t* in, int c) {
    if (c == EOF) return;
    in->count--;
    if (in->f) ungetc(c, in->f);
    else in->s--;
}

static void skip_space(in_t* in) {
    int c;
    while ((c = get(in)) != EOF && isspace(c)) {}
    unget(in, c);
}

// Stores v in the integer argument `size` says (hh h l ll z j t).
static void store_int(va_list* args, int size, unsigned long long v) {
    switch (size) {
    case 'H': *va_arg(*args, signed char*) = (signed char)v; break;
    case 'h': *va_arg(*args, short*) = (short)v; break;
    case 'l': *va_arg(*args, long*) = (long)v; break;
    case 'q': *va_arg(*args, long long*) = (long long)v; break;
    case 'z': *va_arg(*args, size_t*) = (size_t)v; break;
    case 'j': *va_arg(*args, intmax_t*) = (intmax_t)v; break;
    case 't': *va_arg(*args, ptrdiff_t*) = (ptrdiff_t)v; break;
    default: *va_arg(*args, int*) = (int)v; break;
    }
}

// Reads up to `width` characters that can make a number in `base` (0:
// as C writes it) into buf. Returns how many, or 0 if none.
static int read_int_text(in_t* in, char* buf, int cap, int width, int base) {
    int n = 0, c = get(in);
    if ((c == '+' || c == '-') && n < width) {
        buf[n++] = (char)c;
        c = get(in);
    }
    if (c == '0' && n < width && (base == 0 || base == 16)) {
        buf[n++] = (char)c;
        c = get(in);
        if ((c == 'x' || c == 'X') && n < width) {
            int next = get(in);
            if (isxdigit(next)) {
                buf[n++] = (char)c;
                base = 16;
                c = next;
            } else {
                // "0x" followed by no digit: the number is just 0.
                unget(in, next);
            }
        } else if (base == 0) {
            base = 8;
        }
    }
    if (base == 0) base = 10;
    while (c != EOF && n < width && n < cap - 1) {
        int ok = base == 16 ? isxdigit(c) : base == 8 ? (c >= '0' && c <= '7') : isdigit(c);
        if (!ok) break;
        buf[n++] = (char)c;
        c = get(in);
    }
    unget(in, c);
    buf[n] = 0;
    // A sign alone isn't a number.
    if (n == 1 && (buf[0] == '+' || buf[0] == '-')) return 0;
    return n;
}

// Reads text that can make a floating-point number (as strtod reads it).
static int read_float_text(in_t* in, char* buf, int cap, int width) {
    int n = 0, c = get(in), digits = 0;
    #define TAKE() do { buf[n++] = (char)c; c = get(in); } while (0)
    if ((c == '+' || c == '-') && n < width) TAKE();
    if (c == 'i' || c == 'I' || c == 'n' || c == 'N') {
        // inf, infinity, nan
        while (c != EOF && isalpha(c) && n < width && n < cap - 1) TAKE();
        unget(in, c);
        buf[n] = 0;
        return n;
    }
    while (isdigit(c) && n < width && n < cap - 1) { TAKE(); digits++; }
    if (c == '.' && n < width && n < cap - 1) {
        TAKE();
        while (isdigit(c) && n < width && n < cap - 1) { TAKE(); digits++; }
    }
    if (digits && (c == 'e' || c == 'E') && n < width && n < cap - 1) {
        int save = n;
        TAKE();
        if ((c == '+' || c == '-') && n < width && n < cap - 1) TAKE();
        if (!isdigit(c)) {
            // "1e" with no exponent: give back what isn't part of the number.
            unget(in, c);
            while (n > save + 1) unget(in, (unsigned char)buf[--n]);
            c = (unsigned char)buf[--n];
        }
        while (isdigit(c) && n < width && n < cap - 1) TAKE();
    }
    #undef TAKE
    unget(in, c);
    buf[n] = 0;
    return digits ? n : 0;
}

static int scan(in_t* in, const char* f, va_list args) {
    int assigned = 0, converted = 0;
    va_list ap;
    va_copy(ap, args);
    while (*f) {
        if (isspace((unsigned char)*f)) {
            while (isspace((unsigned char)*f)) f++;
            skip_space(in);
            continue;
        }
        if (*f != '%' || f[1] == '%') {
            if (*f == '%') {
                f++;
                skip_space(in);
            }
            int c = get(in);
            if (c != (unsigned char)*f) {
                unget(in, c);
                goto done;
            }
            f++;
            continue;
        }
        f++;
        int skip = 0, width = 0, size = 0;
        if (*f == '*') {
            skip = 1;
            f++;
        }
        while (isdigit((unsigned char)*f)) width = width * 10 + (*f++ - '0');
        if (width == 0) width = 1 << 30;
        if (*f == 'h') { size = 'h'; f++; if (*f == 'h') { size = 'H'; f++; } }
        else if (*f == 'l') { size = 'l'; f++; if (*f == 'l') { size = 'q'; f++; } }
        else if (*f == 'L') { size = 'L'; f++; }
        else if (*f == 'z' || *f == 'j' || *f == 't') size = *f++;
        char conv = *f++;
        if (!conv) break;

        if (conv == 'n') {
            if (!skip) store_int(&ap, size, (unsigned long long)in->count);
            continue;
        }
        if (conv != 'c' && conv != '[') skip_space(in);

        char buf[512];
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p': {
            int base = conv == 'd' || conv == 'u' ? 10 : conv == 'i' ? 0 : conv == 'o' ? 8 : 16;
            if (!read_int_text(in, buf, sizeof buf, width, base)) goto done;
            if (skip) break;
            if (conv == 'p') {
                *va_arg(ap, void**) = (void*)(uintptr_t)strtoull(buf, NULL, 16);
            } else if (conv == 'd' || conv == 'i') {
                store_int(&ap, size, (unsigned long long)strtoll(buf, NULL, base));
            } else {
                store_int(&ap, size, strtoull(buf, NULL, base));
            }
            assigned++;
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            if (!read_float_text(in, buf, sizeof buf, width)) goto done;
            if (skip) break;
            double v = strtod(buf, NULL);
            if (size == 'l') *va_arg(ap, double*) = v;
            else if (size == 'L') *va_arg(ap, long double*) = v;
            else *va_arg(ap, float*) = (float)v;
            assigned++;
            break;
        }
        case 's': {
            char* out = skip ? NULL : va_arg(ap, char*);
            int n = 0, c;
            while (n < width && (c = get(in)) != EOF && !isspace(c)) {
                if (out) out[n] = (char)c;
                n++;
            }
            if (n < width) unget(in, c);
            if (n == 0) goto done;
            if (out) {
                out[n] = 0;
                assigned++;
            }
            break;
        }
        case 'c': {
            if (width == 1 << 30) width = 1;
            char* out = skip ? NULL : va_arg(ap, char*);
            for (int n = 0; n < width; n++) {
                int c = get(in);
                if (c == EOF) goto done;
                if (out) out[n] = (char)c;
            }
            if (out) assigned++;
            break;
        }
        case '[': {
            // A set of characters: [abc], [^abc], []abc], [a-z].
            int negate = 0;
            if (*f == '^') {
                negate = 1;
                f++;
            }
            const char* set = f;
            if (*f == ']') f++;
            while (*f && *f != ']') f++;
            const char* set_end = f;
            if (*f) f++;
            char* out = skip ? NULL : va_arg(ap, char*);
            int n = 0, c = EOF;
            while (n < width && (c = get(in)) != EOF) {
                int in_set = 0;
                for (const char* p = set; p < set_end; p++) {
                    if (p[1] == '-' && p + 2 < set_end) {
                        if (c >= (unsigned char)p[0] && c <= (unsigned char)p[2]) in_set = 1;
                        p += 2;
                    } else if (c == (unsigned char)*p) {
                        in_set = 1;
                    }
                }
                if (in_set == negate) break;
                if (out) out[n] = (char)c;
                n++;
                c = EOF;
            }
            unget(in, c);
            if (n == 0) goto done;
            if (out) {
                out[n] = 0;
                assigned++;
            }
            break;
        }
        default:
            goto done;
        }
        converted++;
    }
done:
    va_end(ap);
    // EOF if the input ran out before the first conversion.
    if (converted == 0) {
        int c = get(in);
        if (c == EOF) return EOF;
        unget(in, c);
    }
    return assigned;
}

int vsscanf(const char* s, const char* format, va_list args) {
    in_t in = {s, NULL, 0};
    return scan(&in, format, args);
}

int sscanf(const char* s, const char* format, ...) {
    va_list args;
    va_start(args, format);
    int n = vsscanf(s, format, args);
    va_end(args);
    return n;
}

int vfscanf(FILE* f, const char* format, va_list args) {
    in_t in = {NULL, f, 0};
    int n = scan(&in, format, args);
    if (n == 0 && in.count == 0 && feof(f)) return EOF;
    return n;
}

int fscanf(FILE* f, const char* format, ...) {
    va_list args;
    va_start(args, format);
    int n = vfscanf(f, format, args);
    va_end(args);
    return n;
}

int vscanf(const char* format, va_list args) {
    return vfscanf(stdin, format, args);
}

int scanf(const char* format, ...) {
    va_list args;
    va_start(args, format);
    int n = vscanf(format, args);
    va_end(args);
    return n;
}
