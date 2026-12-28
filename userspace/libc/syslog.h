#ifndef C_SYSLOG_H
#define C_SYSLOG_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The system log (posix.c). KOS has no log daemon: syslog writes the
// message to the program's stderr, as "ident: message", one line each.
// Priorities and facilities are accepted and only filter by setlogmask.

__KOS_END_C
#include <stdarg.h>
__KOS_BEGIN_C

// Priorities, most urgent first.
#define LOG_EMERG 0
#define LOG_ALERT 1
#define LOG_CRIT 2
#define LOG_ERR 3
#define LOG_WARNING 4
#define LOG_NOTICE 5
#define LOG_INFO 6
#define LOG_DEBUG 7
#define LOG_PRIMASK 0x07
#define LOG_PRI(p) ((p) & LOG_PRIMASK)
#define LOG_MASK(p) (1 << (p))
#define LOG_UPTO(p) ((1 << ((p) + 1)) - 1)

// Facilities (ignored).
#define LOG_KERN (0 << 3)
#define LOG_USER (1 << 3)
#define LOG_DAEMON (3 << 3)
#define LOG_AUTH (4 << 3)
#define LOG_LOCAL0 (16 << 3)
#define LOG_LOCAL1 (17 << 3)
#define LOG_LOCAL2 (18 << 3)
#define LOG_LOCAL3 (19 << 3)
#define LOG_LOCAL4 (20 << 3)
#define LOG_LOCAL5 (21 << 3)
#define LOG_LOCAL6 (22 << 3)
#define LOG_LOCAL7 (23 << 3)

// openlog options: LOG_PID adds the pid after ident; the rest are ignored.
#define LOG_PID 0x01
#define LOG_CONS 0x02
#define LOG_ODELAY 0x04
#define LOG_NDELAY 0x08
#define LOG_NOWAIT 0x10
#define LOG_PERROR 0x20

void openlog(const char* ident, int option, int facility) __KOS_NOTHROW;
void syslog(int priority, const char* format, ...) __KOS_NOTHROW __attribute__((format(printf, 2, 3)));
void vsyslog(int priority, const char* format, va_list args) __KOS_NOTHROW;
void closelog(void) __KOS_NOTHROW;
// Which priorities get through (LOG_MASK / LOG_UPTO); returns the old
// mask. 0 leaves it as it is.
int setlogmask(int mask) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYSLOG_H
