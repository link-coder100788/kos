// /bin/erl: starts Erlang. OTP's own `erl` is a shell script that runs
// erlexec, which runs the emulator; KOS has no shell scripts, so this does
// both: it sets the environment erts reads and runs beam.smp with the
// arguments erlexec would give it,
//
//   beam.smp -- -root /otp -bindir <bindir> -progname erl -- -home <home> -- <args> --
//
// Emulator flags (+S 2, +A 1...) come first, as with OTP's erl; the rest
// go to Erlang. ERTS_VSN comes from the build (ports/otp/build.sh).
//
// KOS's console is always line by line and echoes what's typed itself: it
// has no raw mode for Erlang's line-editing shell. So when stdin is the
// console and Erlang will read it, this adds -oldshell, Erlang's shell for
// terminals like that (it reads whole lines and leaves echoing to them).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef ERTS_VSN
#error "build with -DERTS_VSN=\"x.y.z\""
#endif

#define ROOT "/otp"
#define BINDIR ROOT "/erts-" ERTS_VSN "/bin"
#define BEAM BINDIR "/beam.smp.elf"

int main(int argc, char** argv) {
    const char* home = getenv("HOME");
    if (!home || !*home) home = "/";
    setenv("ROOTDIR", ROOT, 1);
    setenv("BINDIR", BINDIR, 1);
    setenv("EMU", "beam", 1);
    setenv("PROGNAME", "erl", 1);

    // argv[0], the emulator flags, 11 fixed words, maybe -oldshell, the
    // Erlang arguments, the closing "--" and NULL.
    char** args = malloc((size_t)(argc + 17) * sizeof *args);
    if (!args) {
        fprintf(stderr, "erl: out of memory\n");
        return 1;
    }
    int n = 0, i = 1;
    args[n++] = "beam.smp";
    while (i < argc && argv[i][0] == '+') {
        // An emulator flag and, if it's given separately, its value
        // ("+S 2" or "+S2").
        args[n++] = argv[i++];
        if (argv[i - 1][2] == 0 && i < argc && argv[i][0] != '-' && argv[i][0] != '+') args[n++] = argv[i++];
    }
    const char* fixed[] = { "--", "-root", ROOT, "-bindir", BINDIR, "-progname", "erl", "--", "-home", home, "--" };
    for (size_t k = 0; k < sizeof fixed / sizeof *fixed; k++) args[n++] = (char*)fixed[k];
    int reads_input = isatty(0);
    for (int k = i; k < argc; k++)
        if (!strcmp(argv[k], "-noshell") || !strcmp(argv[k], "-noinput") || !strcmp(argv[k], "-oldshell") || !strcmp(argv[k], "-detached"))
            reads_input = 0;
    if (reads_input) args[n++] = "-oldshell";
    while (i < argc) args[n++] = argv[i++];
    args[n++] = "--";
    args[n] = NULL;

    execv(BEAM, args);
    perror("erl: can't start " BEAM);
    return 127;
}
