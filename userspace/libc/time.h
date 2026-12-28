#ifndef C_TIME_H
#define C_TIME_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Dates and times, from the machine's clock. uptime_ms() (in sys.h) is
// better for timing things.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C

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
clock_t clock(void) __KOS_NOTHROW;

// t1 - t0, in seconds, as a double.
double difftime(time_t t1, time_t t0) __KOS_NOTHROW;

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
    long tm_gmtoff;        // seconds east of UTC (localtime's offset; 0 for gmtime)
    const char* tm_zone;   // the zone's name ("UTC", or KOS's local one)
};

// Seconds since 1970-01-01 00:00 UTC (also stored in *t if t isn't NULL),
// or -1 if there's no clock.
time_t time(time_t* t) __KOS_NOTHROW;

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
time_t timegm(const struct tm* tm) __KOS_NOTHROW;
time_t mktime(const struct tm* tm) __KOS_NOTHROW;

// Formats tm into buf (size bytes, NUL-terminated). Returns the length,
// or 0 (and buf "") if it didn't fit. Conversions, in English:
//   %Y 2026   %y 26     %m 01-12  %d 01-31  %e  1-31 (space-padded)
//   %H 00-23  %I 01-12  %M 00-59  %S 00-59  %p AM/PM
//   %a Mon    %A Monday %b Jan    %B January  %j 001-366 (day of the year)
//   %F %Y-%m-%d  %T %H:%M:%S  %R %H:%M  %n newline  %t tab  %% %
// Any other conversion is copied as it is.
size_t strftime(char* buf, size_t size, const char* format, const struct tm* tm) __KOS_NOTHROW;

// The date as text, in C's fixed format "Thu Dec 18 07:52:01 2026\n"
// (26 bytes with the NUL): of tm, or of t in local time. The plain ones
// use a static buffer shared between calls; the _r ones write buf.
char* asctime(const struct tm* tm) __KOS_NOTHROW;
char* asctime_r(const struct tm* tm, char* buf) __KOS_NOTHROW;
char* ctime(const time_t* t) __KOS_NOTHROW;
char* ctime_r(const time_t* t, char* buf) __KOS_NOTHROW;

// ---- POSIX clocks (posix.c) -----------------------------------------------------

#ifndef C_TIMESPEC
#define C_TIMESPEC
struct timespec {
    time_t tv_sec;
    long tv_nsec;
};
#endif

typedef int clockid_t;

// CLOCK_REALTIME is the time since 1970 (UTC); the others all count from
// when KOS started, and the CPU-time ones are that too (KOS doesn't keep
// CPU time per program).
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_PROCESS_CPUTIME_ID 2
#define CLOCK_THREAD_CPUTIME_ID 3
#define CLOCK_MONOTONIC_RAW 4
#define CLOCK_REALTIME_COARSE 5
#define CLOCK_MONOTONIC_COARSE 6
#define CLOCK_BOOTTIME 7
#define TIMER_ABSTIME 1

// The clock's time, in nanoseconds. 0, or -1 with EINVAL.
int clock_gettime(clockid_t clock, struct timespec* ts) __KOS_NOTHROW;
// Each clock ticks in nanoseconds (the timer is finer than 1 µs).
int clock_getres(clockid_t clock, struct timespec* res) __KOS_NOTHROW;
// Sleeps for *req (rounded up to the scheduler's 10 ms tick). A handled
// signal stops it early: -1 with EINTR, and what was left in *rem (if
// not NULL).
int nanosleep(const struct timespec* req, struct timespec* rem) __KOS_NOTHROW;
// nanosleep, on clock; with TIMER_ABSTIME, until it reads *req. Returns 0
// or an error number.
int clock_nanosleep(clockid_t clock, int flags, const struct timespec* req, struct timespec* rem) __KOS_NOTHROW;

// POSIX timers (posix.c): up to 31 per program. When one is due the
// kernel sends its signal (sigev_signo; SIGALRM by default), and again
// every it_interval if that isn't zero. Only SIGEV_SIGNAL and SIGEV_NONE
// work (SIGEV_THREAD fails with ENOTSUP), and a handler's siginfo doesn't
// carry sigev_value. Any clock may be named: all of them count real time.
// fork's child has none of its parent's timers, and exec drops them.
typedef void* timer_t;
struct sigevent;
struct itimerspec {
    struct timespec it_interval;
    struct timespec it_value;
};
int timer_create(clockid_t clock, struct sigevent* ev, timer_t* timer) __KOS_NOTHROW;
int timer_delete(timer_t timer) __KOS_NOTHROW;
// With TIMER_ABSTIME, it_value is a time on the timer's clock.
int timer_settime(timer_t timer, int flags, const struct itimerspec* value, struct itimerspec* old) __KOS_NOTHROW;
int timer_gettime(timer_t timer, struct itimerspec* value) __KOS_NOTHROW;
// Always 0: missed periods aren't counted.
int timer_getoverrun(timer_t timer) __KOS_NOTHROW;

extern char* tzname[2];
extern long timezone;
extern int daylight;
// Reads nothing (KOS's time zone is a fixed offset): sets tzname.
void tzset(void) __KOS_NOTHROW;

// strftime, given a locale (every one is "C": see locale.h; locale.c).
__KOS_END_C
#include "__locale_t.h"
__KOS_BEGIN_C
size_t strftime_l(char* buf, size_t size, const char* format, const struct tm* tm, locale_t l) __KOS_NOTHROW;

__KOS_END_C
#endif //C_TIME_H
