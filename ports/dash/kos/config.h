/* dash's config.h for KOS, written by hand in place of what configure
   would find (see ../KOS.md). Every dash source file is compiled with
   -include this. */

#define HAVE_ALIAS_ATTRIBUTE 1
#define HAVE_DECL_ISBLANK 1
#define SIZEOF_INTMAX_T 8
#define SIZEOF_LONG_LONG_INT 8

#define _PATH_BSHELL "/bin/sh"
#define _PATH_DEVNULL "/dev/null"
#define _PATH_TTY "/dev/tty"

/* What KOS's libc has (dash's system.h covers the rest). */
#define HAVE_BSEARCH 1
#define HAVE_GETPWNAM 1
#define HAVE_GETRLIMIT 1
#define HAVE_ISALPHA 1
#define HAVE_KILLPG 1
#define HAVE_STRSIGNAL 1
#define HAVE_STRTOD 1
#define HAVE_SYSCONF 1

/* 64-bit file calls are the plain ones. */
#define stat64 stat
#define fstat64 fstat
#define lstat64 lstat
#define open64 open
#define readdir64 readdir
#define dirent64 dirent
#define glob64_t glob_t
#define glob64 glob
#define globfree64 globfree

/* No job control yet (KOS has no process groups), and no libedit. */
#define JOBS 0
#define SMALL 1
#define WITH_LINENO 1
#define HAVE_ALLOCA_H 1
