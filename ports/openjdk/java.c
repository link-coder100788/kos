// /bin/java on KOS: runs /jdk/bin/java, the real launcher, with the same
// arguments. The JDK's launcher finds the JDK from where it was loaded
// (/proc/self/exe), so it has to be run from /jdk/bin itself; this is
// what the shell finds as `java`.
#include <stdio.h>
#include <unistd.h>

int main(int argc, char** argv) {
    (void)argc;
    argv[0] = "/jdk/bin/java";
    execv(argv[0], argv);
    perror("java: /jdk/bin/java");
    return 127;
}
