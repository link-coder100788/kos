// echo [-n]: prints its arguments, separated by spaces, then a newline
// (not with -n). It starts at main(), like a program anywhere else (the
// libc's crt1.c calls it).

#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
    int newline = 1, first = 1;
    if (argc > 1 && !strcmp(argv[1], "-n")) {
        newline = 0;
        first = 2;
    }
    for (int i = first; i < argc; i++) {
        if (i > first) fputs(" ", stdout);
        fputs(argv[i], stdout);
    }
    if (newline) fputs("\n", stdout);
    return 0;
}
