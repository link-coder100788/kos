#ifndef C_CURSES_H
#define C_CURSES_H

#include "__kos_c.h"
__KOS_BEGIN_C

// curses' terminal-capability calls only (term.h): KOS has no curses
// windows. Software that includes <curses.h> and <term.h> to drive the
// terminal itself works.

__KOS_END_C
#include "term.h"
__KOS_BEGIN_C

__KOS_END_C
#endif //C_CURSES_H
