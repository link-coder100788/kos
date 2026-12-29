// term.h: terminfo and termcap for KOS's one terminal, "kos" (see term.h).
// The descriptions are xterm's, cut down to what the Terminal window
// (kernel/src/ui/console.rs) and a terminal on the serial port both
// understand. One difference: moving
// down a line (cud1) is ESC [ B, not a newline, since the console's
// newline also goes back to the line's start.

#include "term.h"
#include <stdarg.h>
#include "stdlib.h"
#include "string.h"
#include "unistd.h"

struct kos_terminal {
    int fd;
};

static TERMINAL kos_terminal;
TERMINAL* cur_term;

// ---- the capabilities ------------------------------------------------------------

#define E "\033"

const char* const boolnames[] = {"am", "xenl", "mir", "msgr", "bce", NULL};
const char* const boolcodes[] = {"am", "xn", "mi", "ms", "ut", NULL};
const char* const boolfnames[] = {"auto_right_margin", "eat_newline_glitch", "move_insert_mode", "move_standout_mode", "back_color_erase", NULL};
static const char bool_values[] = {1, 1, 1, 1, 0};

const char* const numnames[] = {"cols", "lines", "it", "colors", "pairs", NULL};
const char* const numcodes[] = {"co", "li", "it", "Co", "pa", NULL};
const char* const numfnames[] = {"columns", "lines", "init_tabs", "max_colors", "max_pairs", NULL};
static const int num_values[] = {80, 25, 8, 8, 64};

#define STRS(X) \
    X("bel", "bl", "bell", "\007") \
    X("cr", "cr", "carriage_return", "\r") \
    X("ht", "ta", "tab", "\t") \
    X("ind", "sf", "scroll_forward", "\n") \
    X("nel", "nw", "newline", "\r\n") \
    X("clear", "cl", "clear_screen", E "[H" E "[2J") \
    X("el", "ce", "clr_eol", E "[K") \
    X("el1", "cb", "clr_bol", E "[1K") \
    X("ed", "cd", "clr_eos", E "[J") \
    X("home", "ho", "cursor_home", E "[H") \
    X("cup", "cm", "cursor_address", E "[%i%p1%d;%p2%dH") \
    X("hpa", "ch", "column_address", E "[%i%p1%dG") \
    X("cub1", "le", "cursor_left", "\b") \
    X("cuf1", "nd", "cursor_right", E "[C") \
    X("cuu1", "up", "cursor_up", E "[A") \
    X("cud1", "do", "cursor_down", E "[B") \
    X("cub", "LE", "parm_left_cursor", E "[%p1%dD") \
    X("cuf", "RI", "parm_right_cursor", E "[%p1%dC") \
    X("cuu", "UP", "parm_up_cursor", E "[%p1%dA") \
    X("cud", "DO", "parm_down_cursor", E "[%p1%dB") \
    X("sc", "sc", "save_cursor", E "7") \
    X("rc", "rc", "restore_cursor", E "8") \
    X("civis", "vi", "cursor_invisible", E "[?25l") \
    X("cnorm", "ve", "cursor_normal", E "[?25h") \
    X("dch1", "dc", "delete_character", E "[P") \
    X("dch", "DC", "parm_dch", E "[%p1%dP") \
    X("ich", "IC", "parm_ich", E "[%p1%d@") \
    X("il1", "al", "insert_line", E "[L") \
    X("dl1", "dl", "delete_line", E "[M") \
    X("sgr0", "me", "exit_attribute_mode", E "[m") \
    X("bold", "md", "enter_bold_mode", E "[1m") \
    X("dim", "mh", "enter_dim_mode", E "[2m") \
    X("rev", "mr", "enter_reverse_mode", E "[7m") \
    X("smul", "us", "enter_underline_mode", E "[4m") \
    X("rmul", "ue", "exit_underline_mode", E "[24m") \
    X("smso", "so", "enter_standout_mode", E "[7m") \
    X("rmso", "se", "exit_standout_mode", E "[27m") \
    X("setaf", "AF", "set_a_foreground", E "[3%p1%dm") \
    X("setab", "AB", "set_a_background", E "[4%p1%dm") \
    X("op", "op", "orig_pair", E "[39;49m") \
    X("kbs", "kb", "key_backspace", "\177") \
    X("kcuu1", "ku", "key_up", E "[A") \
    X("kcud1", "kd", "key_down", E "[B") \
    X("kcuf1", "kr", "key_right", E "[C") \
    X("kcub1", "kl", "key_left", E "[D") \
    X("khome", "kh", "key_home", E "[H") \
    X("kend", "@7", "key_end", E "[F") \
    X("kdch1", "kD", "key_dc", E "[3~") \
    X("kpp", "kP", "key_ppage", E "[5~") \
    X("knp", "kN", "key_npage", E "[6~")

#define NAME(n, c, f, v) n,
#define CODE(n, c, f, v) c,
#define FNAME(n, c, f, v) f,
#define VALUE(n, c, f, v) v,
const char* const strnames[] = {STRS(NAME) NULL};
const char* const strcodes[] = {STRS(CODE) NULL};
const char* const strfnames[] = {STRS(FNAME) NULL};
static const char* const str_values[] = {STRS(VALUE) NULL};

// Where `name` is in `names` (or `codes`, for termcap), or -1.
static int find(const char* const* names, const char* const* codes, const char* name) {
    if (!name) return -1;
    for (int i = 0; names[i]; i++)
        if (!strcmp(names[i], name) || (codes && !strcmp(codes[i], name))) return i;
    return -1;
}

// ---- terminfo ---------------------------------------------------------------------

int setupterm(const char* term, int fd, int* errret) {
    if (!term) term = getenv("TERM");
    if (term && !strcmp(term, "dumb")) {
        if (errret) *errret = 0;
        return ERR;
    }
    kos_terminal.fd = fd < 0 ? 1 : fd;
    cur_term = &kos_terminal;
    if (errret) *errret = 1;
    return OK;
}

TERMINAL* set_curterm(TERMINAL* term) {
    TERMINAL* old = cur_term;
    cur_term = term;
    return old;
}

int del_curterm(TERMINAL* term) {
    if (term == cur_term) cur_term = NULL;
    return OK;
}

int tigetflag(const char* name) {
    int i = find(boolnames, NULL, name);
    return i < 0 ? -1 : bool_values[i];
}

int tigetnum(const char* name) {
    int i = find(numnames, NULL, name);
    if (i < 0) return find(boolnames, NULL, name) >= 0 || find(strnames, NULL, name) >= 0 ? -2 : -1;
    return num_values[i];
}

char* tigetstr(const char* name) {
    int i = find(strnames, NULL, name);
    if (i < 0) return find(boolnames, NULL, name) >= 0 || find(numnames, NULL, name) >= 0 ? (char*)-1 : NULL;
    return (char*)str_values[i];
}

// tparm's language, for the parts these descriptions use and a little
// more: %p1-%p9 push a parameter, %d %c %s pop and print it, %i adds one
// to the first two, %{n} and %'c' push constants, %+ %- %* %/ %m do
// arithmetic, and %% is a %. Conditionals (%? %t %e %;) aren't handled.
static char* vtparm(const char* cap, va_list ap) {
    static char out[256];
    long params[9];
    for (int i = 0; i < 9; i++) params[i] = va_arg(ap, long);
    long stack[16];
    int sp = 0;
    size_t n = 0;
#define PUSH(v) do { if (sp < 16) stack[sp++] = (v); } while (0)
#define POP() (sp > 0 ? stack[--sp] : 0)
#define OUT(ch) do { if (n < sizeof out - 1) out[n++] = (ch); } while (0)
    for (const char* p = cap; p && *p; p++) {
        if (*p != '%') {
            OUT(*p);
            continue;
        }
        p++;
        switch (*p) {
            case '%': OUT('%'); break;
            case 'i': params[0]++; params[1]++; break;
            case 'p':
                if (p[1] >= '1' && p[1] <= '9') PUSH(params[*++p - '1']);
                break;
            case 'd': {
                char digits[24];
                long v = POP();
                int len = 0, neg = v < 0;
                unsigned long u = neg ? -(unsigned long)v : (unsigned long)v;
                do digits[len++] = (char)('0' + u % 10); while (u /= 10);
                if (neg) OUT('-');
                while (len) OUT(digits[--len]);
                break;
            }
            case 'c': OUT((char)POP()); break;
            case 's': {
                const char* s = (const char*)POP();
                while (s && *s) OUT(*s++);
                break;
            }
            case '{': {
                long v = 0;
                while (p[1] >= '0' && p[1] <= '9') v = v * 10 + (*++p - '0');
                if (p[1] == '}') p++;
                PUSH(v);
                break;
            }
            case '\'':
                if (p[1] && p[2] == '\'') {
                    PUSH((unsigned char)p[1]);
                    p += 2;
                }
                break;
            case '+': { long b = POP(), a = POP(); PUSH(a + b); break; }
            case '-': { long b = POP(), a = POP(); PUSH(a - b); break; }
            case '*': { long b = POP(), a = POP(); PUSH(a * b); break; }
            case '/': { long b = POP(), a = POP(); PUSH(b ? a / b : 0); break; }
            case 'm': { long b = POP(), a = POP(); PUSH(b ? a % b : 0); break; }
            case 0: p--; break;
            default: break;
        }
    }
    out[n] = 0;
    return out;
#undef PUSH
#undef POP
#undef OUT
}

char* tparm(const char* cap, ...) {
    va_list ap;
    va_start(ap, cap);
    char* s = vtparm(cap, ap);
    va_end(ap);
    return s;
}

char* tiparm(const char* cap, ...) {
    va_list ap;
    va_start(ap, cap);
    char* s = vtparm(cap, ap);
    va_end(ap);
    return s;
}

int tputs(const char* str, int affcnt, int (*putc)(int)) {
    (void)affcnt;
    if (!str) return ERR;
    for (const char* p = str; *p; p++) {
        // $<5> or $<2*/>: padding, which nothing here needs.
        if (p[0] == '$' && p[1] == '<') {
            const char* end = strchr(p, '>');
            if (end) {
                p = end;
                continue;
            }
        }
        putc((unsigned char)*p);
    }
    return OK;
}

static int putp_putc(int c) {
    char ch = (char)c;
    return write(cur_term ? cur_term->fd : 1, &ch, 1) == 1 ? c : -1;
}

int putp(const char* str) {
    return tputs(str, 1, putp_putc);
}

// ---- termcap ----------------------------------------------------------------------

int tgetent(char* bp, const char* name) {
    if (bp) bp[0] = 0;
    return setupterm(name, 1, NULL) == OK ? 1 : 0;
}

int tgetflag(const char* id) {
    int i = find(boolcodes, NULL, id);
    return i < 0 ? 0 : bool_values[i];
}

int tgetnum(const char* id) {
    int i = find(numcodes, NULL, id);
    return i < 0 ? -1 : num_values[i];
}

char* tgetstr(const char* id, char** area) {
    int i = find(strcodes, NULL, id);
    if (i < 0) return NULL;
    const char* s = str_values[i];
    if (!area || !*area) return (char*)s;
    char* at = *area;
    strcpy(at, s);
    *area += strlen(s) + 1;
    return at;
}

char* tgoto(const char* cap, int col, int row) {
    return tparm(cap, (long)row, (long)col, 0L, 0L, 0L, 0L, 0L, 0L, 0L);
}
