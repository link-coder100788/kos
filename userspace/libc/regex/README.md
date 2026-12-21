# regex

POSIX regular expressions (`regex.h`: `regcomp`, `regexec`, `regerror`,
`regfree`), from musl 1.2.5's `src/regex`, which is Ville Laurikari's TRE
matcher. Basic and extended syntax, `REG_ICASE`, `REG_NEWLINE`,
`REG_NOSUB`, back references, character classes (`[[:alpha:]]`, through
`wctype.h`), and UTF-8 text.

Changed for KOS: `tre.h` defines musl's `hidden` as nothing, and
`regerror.c` drops musl's message translation (`LCTRANS_CUR`). Nothing
else, so newer musl files can be dropped in. `regex.h` (one folder up) is
musl's, with its own includes swapped for KOS's.

musl's licence (MIT) and TRE's (BSD) are in `COPYRIGHT` and at the top of
each file.
