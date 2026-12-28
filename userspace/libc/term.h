#ifndef C_TERM_H
#define C_TERM_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Terminal capabilities (terminfo and termcap), terminfo.c. KOS has one
// kind of terminal, its console, which the Terminal window and the serial
// port both show, so there's no terminfo database: setupterm and tgetent
// always describe "kos", a VT100/xterm-like terminal with ANSI cursor
// movement, erasing and colours. That's what programs that ask curses
// how to drive the terminal (like Erlang's line-editing shell) need.
// TERM=dumb is the one terminal setupterm refuses.
//
// Only the low-level calls are here, not curses' windows (initscr...).

#define NCURSES_CONST const

#ifndef OK
#define OK 0
#endif
#ifndef ERR
#define ERR (-1)
#endif

typedef struct kos_terminal TERMINAL;
extern TERMINAL* cur_term;

// The capabilities "kos" has, as parallel lists ending in NULL: terminfo
// name, termcap code and long name (e.g. "cuu1", "up", "cursor_up").
extern const char* const boolnames[], * const boolcodes[], * const boolfnames[];
extern const char* const numnames[], * const numcodes[], * const numfnames[];
extern const char* const strnames[], * const strcodes[], * const strfnames[];

// terminfo.
int setupterm(const char* term, int fd, int* errret);
TERMINAL* set_curterm(TERMINAL* term);
int del_curterm(TERMINAL* term);
// 1/0; -1 if the terminal doesn't have it.
int tigetflag(const char* name);
// The number; -1 if the terminal doesn't have it, -2 if it's no number cap.
int tigetnum(const char* name);
// The string; NULL if the terminal doesn't have it, (char*)-1 if it's no
// string cap.
char* tigetstr(const char* name);
// Fills in a capability's %p1... parameters (in a static buffer).
char* tparm(const char* cap, ...);
char* tiparm(const char* cap, ...);
// Sends `str` a byte at a time to putc, leaving out $<...> padding.
int tputs(const char* str, int affcnt, int (*putc)(int));
int putp(const char* str);

// termcap.
int tgetent(char* bp, const char* name);
int tgetflag(const char* id);
int tgetnum(const char* id);
char* tgetstr(const char* id, char** area);
char* tgoto(const char* cap, int col, int row);

__KOS_END_C
#endif //C_TERM_H
