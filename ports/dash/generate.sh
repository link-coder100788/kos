#!/bin/sh
# Makes the C files dash generates at build time into kos/gen, on the Mac:
# builtins.c/h (from builtins.def.in, run through the C preprocessor with
# kos/config.h), init.c, nodes.c/h, syntax.c/h, token.h, token_vars.h, and
# signames.c from KOS's own signal numbers (mksignames would use the
# Mac's). Run it again only when src/ or kos/config.h changes.
set -e
here=$(cd "$(dirname "$0")" && pwd)
src=$here/src
out=$here/kos/gen
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$out"
cp -R "$src"/. "$work"
cd "$work"
cc=${CC_FOR_BUILD:-cc}
cflags="-DBSD=1 -DSHELL -include $here/kos/config.h -w"
sh mktokens
clang -E -x c -include "$here/kos/config.h" -o builtins.def builtins.def.in
sh mkbuiltins builtins.def
for h in mkinit mknodes mksyntax; do $cc $cflags -o $h $h.c; done
./mkinit alias.c arith_yacc.c arith_yylex.c cd.c error.c eval.c exec.c expand.c \
    histedit.c input.c jobs.c mail.c main.c memalloc.c miscbltin.c \
    mystring.c options.c parser.c redir.c show.c trap.c output.c \
    bltin/printf.c system.c bltin/test.c bltin/times.c var.c
./mknodes nodetypes nodes.c.pat
./mksyntax
cp builtins.c builtins.h init.c nodes.c nodes.h syntax.c syntax.h token.h token_vars.h "$out"
python3 - "$here/../../userspace/libc/signal.h" "$out/signames.c" <<'PY'
import re, sys
names = {0: "EXIT"}
for line in open(sys.argv[1]):
    m = re.match(r"#define SIG([A-Z0-9]+) (\d+)\b", line)
    if m and int(m.group(2)) not in names:
        names[int(m.group(2))] = m.group(1)
    m = re.match(r"#define NSIG (\d+)", line)
    if m:
        nsig = int(m.group(1))
with open(sys.argv[2], "w") as f:
    f.write("/* Made by ports/dash/generate.sh from KOS's signal.h. */\n\n#include <signal.h>\n\n")
    f.write("const char *const signal_names[NSIG + 1] = {\n")
    for i in range(nsig):
        f.write('    "%s",\n' % names.get(i, str(i)))
    f.write("    (char *)0x0\n};\n")
PY
echo "made $(ls "$out" | wc -l | tr -d ' ') files in $out"
