#ifndef C_LANGINFO_H
#define C_LANGINFO_H

// The locale's details (posix.c): KOS only has "C", in UTF-8.

typedef int nl_item;

#define CODESET 14
#define RADIXCHAR 0x10000
#define THOUSEP 0x10001
#define D_T_FMT 0x20028
#define D_FMT 0x20029
#define T_FMT 0x2002A

// "UTF-8" for CODESET, "." for RADIXCHAR, "" for THOUSEP, strftime formats
// for the date ones, and "" for anything else.
char* nl_langinfo(nl_item item);

#endif //C_LANGINFO_H
