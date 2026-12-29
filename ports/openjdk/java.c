// /bin/java (and /bin/javac) on KOS: runs /jdk/bin/<TOOL>, the JDK's real
// launcher, with the same arguments. The JDK's launcher finds the JDK
// from where it was loaded (/proc/self/exe), so it has to be run from
// /jdk/bin itself; this is what the shell finds. build.sh builds one per
// tool, with -DTOOL="javac" and so on.
#include <stdio.h>
#include <unistd.h>

#ifndef TOOL
#define TOOL "java"
#endif

int main(int argc, char** argv) {
    (void)argc;
    argv[0] = "/jdk/bin/" TOOL;
    execv(argv[0], argv);
    perror(TOOL ": /jdk/bin/" TOOL);
    return 127;
}
