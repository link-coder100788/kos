#ifndef C_SYS_WAIT_H
#define C_SYS_WAIT_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Waiting for programs this one started (process.c). KOS only knows a
// program's exit status, so every status says it exited: Ctrl+C makes it
// 130, being killed 137 and crashing 139, as a Unix shell would show them.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

#define WNOHANG 1    // don't wait: return 0 if it's still running
#define WUNTRACED 2  // (nothing on KOS: programs aren't stopped)

#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WTERMSIG(s) ((s) & 0x7f)
#define WSTOPSIG(s) WEXITSTATUS(s)
#define WIFEXITED(s) (WTERMSIG(s) == 0)
#define WIFSIGNALED(s) (((signed char)(((s) & 0x7f) + 1) >> 1) > 0)
#define WIFSTOPPED(s) (((s) & 0xff) == 0x7f)

// Waits for program pid to end (any of the ones fork or posix_spawn
// started, for -1 or 0), puts its status in *status (if not NULL) and returns its id.
// With WNOHANG, returns 0 if it hasn't ended. -1 with errno ECHILD if
// there's no such program (or none to wait for).
pid_t waitpid(pid_t pid, int* status, int options);
// waitpid(-1, status, 0).
pid_t wait(int* status);
// waitpid(-1, status, options); *usage (if not NULL) is all zeros.
struct rusage;
pid_t wait3(int* status, int options, struct rusage* usage);

__KOS_END_C
#endif //C_SYS_WAIT_H
