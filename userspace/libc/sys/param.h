#ifndef C_SYS_PARAM_H
#define C_SYS_PARAM_H

// BSD's system constants.

#include "../limits.h"

#define MAXPATHLEN PATH_MAX
#define MAXHOSTNAMELEN 64
#define NOFILE 64
#define NGROUPS 1
#define HZ 100
#define PAGE_SIZE 4096
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#define howmany(x, y) (((x) + ((y) - 1)) / (y))
#define roundup(x, y) (howmany(x, y) * (y))

#endif //C_SYS_PARAM_H
