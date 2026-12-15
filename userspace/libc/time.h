#ifndef C_TIME_H
#define C_TIME_H

// Dates and times, from the machine's clock. uptime_ms() (in sys.h) is
// better for timing things.

#include <stddef.h>

#ifndef C_TIME_T
#define C_TIME_T
typedef long time_t;
#endif

// Processor time used, in CLOCKS_PER_SEC ticks: KOS gives the time that
// has passed since the program first called clock() (so the first call
// returns 0), to the millisecond. Near enough for timing a program that
// keeps busy; the difference of two calls is what matters anyway.
typedef long clock_t;
#define CLOCKS_PER_SEC 1000000L
clock_t clock(void);

// t1 - t0, in seconds, as a double.
double difftime(time_t t1, time_t t0);

struct tm {
    int tm_sec;    // 0-59
    int tm_min;    // 0-59
    int tm_hour;   // 0-23
    int tm_mday;   // 1-31
    int tm_mon;    // 0-11
    int tm_year;   // years since 1900
    int tm_wday;   // 0-6, Sunday is 0
    int tm_yday;   // 0-365
    int tm_isdst;  // daylight saving time: always 0 (KOS has a fixed offset)
};

// Seconds since 1970-01-01 00:00 UTC (also stored in *t if t isn't NULL),
// or -1 if there's no clock.
time_t time(time_t* t);

// Splits t into a date and time: in UTC, or in the local time zone (a
// fixed offset from UTC, sys.h's utc_offset(): the clock.utc_offset setting). Fills
// and returns *out.
struct tm* gmtime_r(const time_t* t, struct tm* out);
struct tm* localtime_r(const time_t* t, struct tm* out);
// The same, into a static struct shared between calls.
struct tm* gmtime(const time_t* t);
struct tm* localtime(const time_t* t);

// The other way: a UTC date / a local date back to seconds since 1970.
// Out-of-range fields (a 32nd of January) roll over. tm_wday, tm_yday
// and tm_isdst are ignored, and *tm isn't changed (unlike standard C's
// mktime, which normalizes it).
time_t timegm(const struct tm* tm);
time_t mktime(const struct tm* tm);

// Formats tm into buf (size bytes, NUL-terminated). Returns the length,
// or 0 (and buf "") if it didn't fit. Conversions, in English:
//   %Y 2026   %y 26     %m 01-12  %d 01-31  %e  1-31 (space-padded)
//   %H 00-23  %I 01-12  %M 00-59  %S 00-59  %p AM/PM
//   %a Mon    %A Monday %b Jan    %B January  %j 001-366 (day of the year)
//   %F %Y-%m-%d  %T %H:%M:%S  %R %H:%M  %n newline  %t tab  %% %
// Any other conversion is copied as it is.
size_t strftime(char* buf, size_t size, const char* format, const struct tm* tm);

#endif //C_TIME_H
