// /bin/erl, /bin/elixir and /bin/iex: start Erlang (or Elixir on it).
// OTP's `erl` and Elixir's `elixir` and `iex` are shell scripts that end
// up running erlexec, which runs the emulator; KOS has no shell scripts, so
// this does all of it: it sets the environment erts reads and runs
// beam.smp with the arguments erlexec would give it,
//
//   beam.smp <+flags> -- -root /otp -bindir <bindir> -progname erl -- -home <home> -- <erl args> -- [-- -extra <extra args>]
//
// Built three times (ports/otp/build.sh), with LAUNCH set to:
//   ERL     the arguments are Erlang's (emulator flags, +S 2..., first; then
//           -noshell, -eval...; anything after -extra is the program's)
//   ELIXIR  `elixir`: Elixir's command line (elixir -e 'IO.puts 1', or a
//           script), run by `-s elixir start_cli` with them after -extra
//   IEX     `iex`: Elixir's shell, as `elixir --no-halt +iex` with
//           `-user elixir`
// `elixir --run-beams <file.beams> <args>` runs a command written in
// Elixir (the kernel's loader starts .beams files this way): Erlang runs
// kos_cmd (ports/otp/kos_cmd.erl), which loads the file's modules and calls
// main/1, instead of Elixir's command line.
// ERTS_VSN comes from the build too.
//
// KOS's console is always line by line and echoes what's typed itself: it
// has no raw mode for Erlang's line-editing shell. So when stdin is the
// console and `erl` will read it, this adds -oldshell, Erlang's shell for
// terminals like that (it reads whole lines and leaves echoing to them).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef ERTS_VSN
#error "build with -DERTS_VSN=\"x.y.z\""
#endif

#define ERL 1
#define ELIXIR 2
#define IEX 3
#ifndef LAUNCH
#define LAUNCH ERL
#endif

#define ROOT "/otp"
#define BINDIR ROOT "/erts-" ERTS_VSN "/bin"
#define BEAM BINDIR "/beam.smp.elf"
#define ELIXIR_LIB ROOT "/elixir/lib"
#define KOS_CMD_EBIN ROOT "/lib/kos_cmd/ebin"

int main(int argc, char** argv) {
    const char* home = getenv("HOME");
    if (!home || !*home) home = "/";
    setenv("ROOTDIR", ROOT, 1);
    setenv("BINDIR", BINDIR, 1);
    setenv("EMU", "beam", 1);
    setenv("PROGNAME", "erl", 1);

    // Room for every argument, and the fixed words around them.
    char** args = malloc((size_t)(argc + 40) * sizeof *args);
    if (!args) {
        fprintf(stderr, "%s: out of memory\n", argv[0]);
        return 1;
    }
    int n = 0, i = 1;
    args[n++] = "beam.smp";
#if LAUNCH == ERL
    while (i < argc && argv[i][0] == '+') {
        // An emulator flag and, if it's given separately, its value
        // ("+S 2" or "+S2").
        args[n++] = argv[i++];
        if (argv[i - 1][2] == 0 && i < argc && argv[i][0] != '-' && argv[i][0] != '+') args[n++] = argv[i++];
    }
#endif
    const char* fixed[] = { "--", "-root", ROOT, "-bindir", BINDIR, "-progname", "erl", "--", "-home", home, "--" };
    for (size_t k = 0; k < sizeof fixed / sizeof *fixed; k++) args[n++] = (char*)fixed[k];

#if LAUNCH == ERL
    // Erlang's arguments, up to -extra.
    int extra = i;
    while (extra < argc && strcmp(argv[extra], "-extra")) extra++;
    int reads_input = isatty(0);
    for (int k = i; k < extra; k++)
        if (!strcmp(argv[k], "-noshell") || !strcmp(argv[k], "-noinput") || !strcmp(argv[k], "-oldshell") || !strcmp(argv[k], "-detached"))
            reads_input = 0;
    if (reads_input) args[n++] = "-oldshell";
    while (i < extra) args[n++] = argv[i++];
    args[n++] = "--";
    if (extra < argc) {
        args[n++] = "--";
        for (i = extra; i < argc; i++) args[n++] = argv[i];
    }
#else
#if LAUNCH == ELIXIR
    if (argc >= 3 && !strcmp(argv[1], "--run-beams")) {
        // A command: kos_cmd gets the file and its arguments.
        const char* cmd_args[] = {
            "-noshell", "-elixir_root", ELIXIR_LIB, "-pa", ELIXIR_LIB "/elixir/ebin", "-pa", KOS_CMD_EBIN,
            "-s", "kos_cmd", "main", "--", "--", "-extra",
        };
        for (size_t k = 0; k < sizeof cmd_args / sizeof *cmd_args; k++) args[n++] = (char*)cmd_args[k];
        for (i = 2; i < argc; i++) args[n++] = argv[i];
        args[n] = NULL;
        execv(BEAM, args);
        fprintf(stderr, "%s: can't start " BEAM "\n", argv[2]);
        return 127;
    }
#endif
    // Elixir's: Erlang gets its own switches, and Elixir's command line
    // goes after -extra.
    const char* erl_args[] = {
        "-noshell", "-elixir_root", ELIXIR_LIB, "-pa", ELIXIR_LIB "/elixir/ebin",
#if LAUNCH == ELIXIR
        "-s", "elixir", "start_cli",
#else
        "-user", "elixir",
#endif
    };
    for (size_t k = 0; k < sizeof erl_args / sizeof *erl_args; k++) args[n++] = (char*)erl_args[k];
    args[n++] = "--";
    args[n++] = "--";
    args[n++] = "-extra";
#if LAUNCH == IEX
    args[n++] = "--no-halt";
    args[n++] = "+iex";
#endif
    while (i < argc) args[n++] = argv[i++];
#endif
    args[n] = NULL;

    execv(BEAM, args);
    fprintf(stderr, "%s: can't start " BEAM "\n", argv[0]);
    return 127;
}
