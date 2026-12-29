// Starting other programs and waiting for them: posix_spawn (spawn.h),
// the exec family and getppid (unistd.h), and wait/waitpid (sys/wait.h).
//
// fork copies the calling program (copy-on-write, syscall 13's FORK), and
// execve turns it into another (EXEC), keeping its pid and descriptors.
// posix_spawn starts a new one beside it in one step (SPAWN_V, which
// takes argv and the environment).

#include "spawn.h"
#include "sys/wait.h"
#include "sys/resource.h"
#include "unistd.h"
#include "fcntl.h"
#include "sys/stat.h"
#include "stdlib.h"
#include "string.h"
#include "stdio.h"
#include "errno.h"
#include "sys.h"
#include "syscall.h"
#include <stdarg.h>

// What SPAWN_V's second argument points at (the kernel's SpawnV).
struct kos_spawn {
    const char* argv;
    unsigned long argv_len;
    const char* env;  // NULL: the caller's
    unsigned long env_len;
    int fds[3];
};

// ---- finding the program ------------------------------------------------------

// The extensions a program's file may have. Without one, it must be an ELF.
// (.beams: a command written in Elixir, which the loader runs on Erlang;
// .jar: one in Java or Kotlin, which it runs on the JVM.)
static const char* const exts[] = {"", ".elf", ".elf.b64", ".kbin", ".beams", ".jar"};
#define N_EXTS (int)(sizeof exts / sizeof *exts)

static int has_ext(const char* path) {
    size_t n = strlen(path);
    for (int i = 1; i < N_EXTS; i++) {
        size_t e = strlen(exts[i]);
        if (n >= e && !strcmp(path + n - e, exts[i])) return 1;
    }
    return 0;
}

// Whether the file starts like an ELF: a program without an extension
// (tcc -o hello), which the loader runs too.
static int is_elf(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    unsigned char magic[4];
    int ok = read(fd, magic, 4) == 4 && !memcmp(magic, "\177ELF", 4);
    close(fd);
    return ok;
}

// Copies into buf (size bytes) the file `path` names, with whichever
// extension it exists with: "/bin/ls" -> "/bin/ls.elf.b64". 0, or -1 with
// errno set (ENOENT, EACCES, ENOEXEC for a file that isn't a program,
// ENAMETOOLONG).
static int find_file(const char* path, char* buf, size_t size) {
    int denied = 0, not_program = 0;
    if (!path) {
        errno = EFAULT;
        return -1;
    }
    for (int i = 0; i < N_EXTS; i++) {
        if (strlen(path) + strlen(exts[i]) >= size) {
            errno = ENAMETOOLONG;
            return -1;
        }
        strcpy(buf, path);
        strcat(buf, exts[i]);
        if (access(buf, X_OK) == 0) {
            struct stat st;
            if (stat(buf, &st) == 0 && !S_ISDIR(st.st_mode) && (has_ext(buf) || is_elf(buf))) return 0;
            not_program = 1;
        } else if (errno == EACCES) {
            denied = 1;
        }
        if (i == 0 && has_ext(path)) break;
    }
    errno = denied ? EACCES : not_program ? ENOEXEC : ENOENT;
    return -1;
}

// find_file, but a name without a '/' is looked for in each of PATH's
// folders (/bin if PATH isn't set), as execvp and posix_spawnp do.
static int find_in_path(const char* file, char* buf, size_t size) {
    if (!*file) {
        errno = ENOENT;
        return -1;
    }
    if (strchr(file, '/')) return find_file(file, buf, size);
    const char* path = getenv("PATH");
    if (!path) path = "/bin";
    int denied = 0;
    char dir[512];
    while (1) {
        const char* end = strchr(path, ':');
        size_t n = end ? (size_t)(end - path) : strlen(path);
        if (n == 0) {
            strcpy(dir, ".");
        } else if (n < sizeof dir - 1) {
            memcpy(dir, path, n);
            dir[n] = 0;
        } else {
            dir[0] = 0;
        }
        if (dir[0] && strlen(dir) + 1 + strlen(file) < sizeof dir) {
            char full[512];
            strcpy(full, dir);
            strcat(full, "/");
            strcat(full, file);
            if (find_file(full, buf, size) == 0) return 0;
            if (errno == EACCES) denied = 1;
        }
        if (!end) break;
        path = end + 1;
    }
    errno = denied ? EACCES : ENOENT;
    return -1;
}

// ---- the children we started ----------------------------------------------------

// For wait() and waitpid(-1): the programs posix_spawn started that
// haven't been waited for.
static pid_t* children;
static size_t n_children, cap_children;

void __kos_lock(void);
void __kos_unlock(void);

static void child_add(pid_t pid) {
    __kos_lock();
    if (n_children == cap_children) {
        size_t cap = cap_children ? cap_children * 2 : 8;
        pid_t* bigger = realloc(children, cap * sizeof *children);
        if (!bigger) {
            // It can still be waited for by its id.
            __kos_unlock();
            return;
        }
        children = bigger;
        cap_children = cap;
    }
    children[n_children++] = pid;
    __kos_unlock();
}

static void child_remove(pid_t pid) {
    __kos_lock();
    for (size_t i = 0; i < n_children; i++)
        if (children[i] == pid) {
            children[i] = children[--n_children];
            break;
        }
    __kos_unlock();
}

// A child that has ended (0 if none has), and whether there are any.
static pid_t ended_child(int* any) {
    __kos_lock();
    pid_t found = 0;
    *any = n_children > 0;
    for (size_t i = 0; i < n_children && !found; i++)
        if (!proc_running(children[i])) found = children[i];
    __kos_unlock();
    return found;
}

// ---- posix_spawn -------------------------------------------------------------------

// NUL-ended strings, one after another, in one malloc. NULL if v is NULL
// (or memory ran out, when *len is -1).
static char* join(char* const v[], unsigned long* len) {
    *len = 0;
    if (!v) return NULL;
    size_t n = 0;
    for (size_t i = 0; v[i]; i++) n += strlen(v[i]) + 1;
    char* block = malloc(n ? n : 1);
    if (!block) {
        *len = (unsigned long)-1;
        return NULL;
    }
    char* p = block;
    for (size_t i = 0; v[i]; i++) {
        size_t k = strlen(v[i]) + 1;
        memcpy(p, v[i], k);
        p += k;
    }
    *len = n;
    return block;
}

// Why the kernel couldn't start it, as errno.
static int spawn_errno(void) {
    const char* why = last_error();
    if (strstr(why, "permission")) return EACCES;
    if (strstr(why, "can't read")) return ENOENT;
    if (strstr(why, "too many")) return EAGAIN;
    if (strstr(why, "memory")) return ENOMEM;
    if (strstr(why, "ELF") || strstr(why, "invalid") || strstr(why, "K program") || strstr(why, "base64")) return ENOEXEC;
    return EINVAL;
}

// Starts the file `path` (found already) with argv, envp and the given
// stdin, stdout and stderr (-1: ours). `exec`: it takes our place (on the
// console too). Its id, or -1 with errno set.
static pid_t start(const char* path, char* const argv[], char* const envp[], const int fds[3], int exec) {
    struct kos_spawn s = {0};
    unsigned long alen, elen;
    char* a = join(argv, &alen);
    char* e = join(envp, &elen);
    if (alen == (unsigned long)-1 || elen == (unsigned long)-1) {
        free(a);
        free(e);
        errno = ENOMEM;
        return -1;
    }
    s.argv = a;
    s.argv_len = alen;
    // NULL envp means ours as it is now, or if this program never looked
    // at it, the one it was given (the kernel's).
    if (!envp && environ) {
        e = join(environ, &elen);
        if (elen == (unsigned long)-1) {
            free(a);
            errno = ENOMEM;
            return -1;
        }
    }
    s.env = e ? e : envp ? "" : NULL;
    s.env_len = elen;
    for (int i = 0; i < 3; i++) s.fds[i] = fds[i];
    // What we've printed comes before what it prints.
    fflush(NULL);
    long id = (long)KOS_SVC(0xd, 13, path, &s, exec ? 1 : 0, 0, 0);
    free(a);
    free(e);
    if (id < 0) {
        errno = spawn_errno();
        return -1;
    }
    return (pid_t)id;
}

int posix_spawn_file_actions_init(posix_spawn_file_actions_t* fa) {
    fa->actions = NULL;
    fa->n = fa->cap = 0;
    return 0;
}

int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t* fa) {
    for (int i = 0; i < fa->n; i++) free(fa->actions[i].path);
    free(fa->actions);
    fa->actions = NULL;
    fa->n = fa->cap = 0;
    return 0;
}

static struct kos_file_action* fa_add(posix_spawn_file_actions_t* fa) {
    if (fa->n == fa->cap) {
        int cap = fa->cap ? fa->cap * 2 : 4;
        struct kos_file_action* bigger = realloc(fa->actions, cap * sizeof *bigger);
        if (!bigger) return NULL;
        fa->actions = bigger;
        fa->cap = cap;
    }
    struct kos_file_action* a = &fa->actions[fa->n++];
    memset(a, 0, sizeof *a);
    return a;
}

int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t* fa, int fd, int to) {
    if (fd < 0 || to < 0) return EBADF;
    struct kos_file_action* a = fa_add(fa);
    if (!a) return ENOMEM;
    a->kind = 'd';
    a->fd = to;
    a->from = fd;
    return 0;
}

int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t* fa, int fd) {
    if (fd < 0) return EBADF;
    struct kos_file_action* a = fa_add(fa);
    if (!a) return ENOMEM;
    a->kind = 'c';
    a->fd = fd;
    return 0;
}

int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t* fa, int fd, const char* path, int flags, mode_t mode) {
    if (fd < 0) return EBADF;
    char* copy = strdup(path);
    if (!copy) return ENOMEM;
    struct kos_file_action* a = fa_add(fa);
    if (!a) {
        free(copy);
        return ENOMEM;
    }
    a->kind = 'o';
    a->fd = fd;
    a->path = copy;
    a->flags = flags;
    a->mode = mode;
    return 0;
}

int posix_spawnattr_init(posix_spawnattr_t* attr) {
    attr->flags = 0;
    return 0;
}

int posix_spawnattr_destroy(posix_spawnattr_t* attr) {
    (void)attr;
    return 0;
}

int posix_spawnattr_setflags(posix_spawnattr_t* attr, short flags) {
    attr->flags = flags;
    return 0;
}

int posix_spawnattr_getflags(const posix_spawnattr_t* attr, short* flags) {
    *flags = attr->flags;
    return 0;
}

// The new program only gets descriptors 0-2, so the file actions are
// played out on a map of which of ours each of those will be, opening
// files here (and closing them once it has started).
static int spawn_found(pid_t* pid, const char* path, const posix_spawn_file_actions_t* fa, char* const argv[], char* const envp[]) {
    int map[3] = {0, 1, 2};
    int opened[64], n_opened = 0, err = 0;
    for (int i = 0; fa && i < fa->n && !err; i++) {
        const struct kos_file_action* a = &fa->actions[i];
        if (a->kind == 'd') {
            if (a->fd < 3) map[a->fd] = a->from < 3 ? map[a->from] : a->from;
        } else if (a->kind == 'o') {
            int fd = open(a->path, a->flags, a->mode);
            if (fd < 0) {
                err = errno;
                break;
            }
            if (n_opened < 64) opened[n_opened++] = fd;
            if (a->fd < 3) map[a->fd] = fd;
        }
        // 'c': nothing past 2 is passed on anyway; closing 0-2 isn't
        // possible (the kernel gives it something), so it's left as is.
    }
    pid_t id = -1;
    if (!err) {
        id = start(path, argv, envp, map, 0);
        if (id < 0) err = errno;
    }
    for (int i = 0; i < n_opened; i++) close(opened[i]);
    if (err) return err;
    child_add(id);
    if (pid) *pid = id;
    return 0;
}

int posix_spawn(pid_t* pid, const char* path, const posix_spawn_file_actions_t* fa,
                const posix_spawnattr_t* attr, char* const argv[], char* const envp[]) {
    (void)attr;
    char found[512];
    if (find_file(path, found, sizeof found) < 0) return errno;
    return spawn_found(pid, found, fa, argv, envp);
}

int posix_spawnp(pid_t* pid, const char* file, const posix_spawn_file_actions_t* fa,
                 const posix_spawnattr_t* attr, char* const argv[], char* const envp[]) {
    (void)attr;
    char found[512];
    if (find_in_path(file, found, sizeof found) < 0) return errno;
    return spawn_found(pid, found, fa, argv, envp);
}

// ---- exec -----------------------------------------------------------------------------

// Turns this program into the one at `path` (found already): EXEC
// replaces its memory and keeps its pid and descriptors (except
// close-on-exec ones). Returns only if that failed.
static int exec_found(const char* path, char* const argv[], char* const envp[]) {
    struct kos_spawn s = {0};
    unsigned long alen, elen;
    char* a = join(argv, &alen);
    // NULL envp means environ, as it is now (or the kernel's, if this
    // program never looked at it).
    char* e = join(envp ? envp : environ, &elen);
    if (alen == (unsigned long)-1 || elen == (unsigned long)-1) {
        free(a);
        free(e);
        errno = ENOMEM;
        return -1;
    }
    s.argv = a;
    s.argv_len = alen;
    s.env = e ? e : (envp || environ) ? "" : NULL;
    s.env_len = elen;
    // What we've printed would otherwise be lost with our memory.
    fflush(NULL);
    KOS_SVC(0xd, 31, path, &s, 0, 0, 0);
    free(a);
    free(e);
    errno = spawn_errno();
    return -1;
}

int execve(const char* path, char* const argv[], char* const envp[]) {
    char found[512];
    if (find_file(path, found, sizeof found) < 0) return -1;
    return exec_found(found, argv, envp);
}

// A copy of this program, sharing its memory copy-on-write and its
// descriptors. Only the calling thread carries on in the child.
pid_t fork(void) {
    // What's buffered would otherwise be printed twice.
    fflush(NULL);
    long id = (long)KOS_SVC(0xd, 30, 0, 0, 0, 0, 0);
    if (id < 0) {
        errno = spawn_errno();
        return -1;
    }
    if (id == 0) {
        // The child: it has no children of its own yet.
        n_children = 0;
        return 0;
    }
    child_add((pid_t)id);
    return (pid_t)id;
}

// fork, since the child gets copies of the pages it writes to anyway.
pid_t vfork(void) {
    return fork();
}

int execv(const char* path, char* const argv[]) {
    return execve(path, argv, environ);
}

int execvpe(const char* file, char* const argv[], char* const envp[]) {
    char found[512];
    if (find_in_path(file, found, sizeof found) < 0) return -1;
    return exec_found(found, argv, envp);
}

int execvp(const char* file, char* const argv[]) {
    return execvpe(file, argv, environ);
}

// The execl family's arguments, up to the NULL, as an argv. With `env`,
// the char** after the NULL goes there (execle).
#define MAX_EXECL 256
static char** collect(const char* arg0, va_list ap, char** argv, char*** env) {
    int n = 0;
    argv[n++] = (char*)arg0;
    while (arg0 && n < MAX_EXECL) {
        char* a = va_arg(ap, char*);
        argv[n++] = a;
        if (!a) break;
    }
    argv[MAX_EXECL] = NULL;
    if (env) *env = va_arg(ap, char**);
    return argv;
}

int execl(const char* path, const char* arg0, ...) {
    char* argv[MAX_EXECL + 1];
    va_list ap;
    va_start(ap, arg0);
    collect(arg0, ap, argv, NULL);
    va_end(ap);
    return execve(path, argv, environ);
}

int execlp(const char* file, const char* arg0, ...) {
    char* argv[MAX_EXECL + 1];
    va_list ap;
    va_start(ap, arg0);
    collect(arg0, ap, argv, NULL);
    va_end(ap);
    return execvp(file, argv);
}

int execle(const char* path, const char* arg0, ...) {
    char* argv[MAX_EXECL + 1];
    char** env;
    va_list ap;
    va_start(ap, arg0);
    collect(arg0, ap, argv, &env);
    va_end(ap);
    return execve(path, argv, env);
}

pid_t getppid(void) {
    return (pid_t)KOS_SVC(0xd, 14, 0, 0, 0, 0, 0);
}

void _exit(int status) {
    _Exit(status);
}

// ---- waiting --------------------------------------------------------------------------

// Waits for one program and makes its status what sys/wait.h's macros
// read. KOS gives only an exit status (130 for Ctrl+C, 137 killed, 139
// crashed, the same numbers a Unix shell shows), so every program exits.
static pid_t reap(pid_t pid, int* status) {
    long s = proc_wait(pid);
    if (s < 0) {
        errno = ECHILD;
        return -1;
    }
    child_remove(pid);
    if (status) *status = ((int)s & 0xff) << 8;
    return pid;
}

pid_t waitpid(pid_t pid, int* status, int options) {
    if (pid > 0) {
        if ((options & WNOHANG) && proc_running(pid)) return 0;
        return reap(pid, status);
    }
    // Any child (0 and < -1 should mean a child in a process group, but
    // every child counts here).
    while (1) {
        int any;
        pid_t done = ended_child(&any);
        if (!any) {
            errno = ECHILD;
            return -1;
        }
        if (done) return reap(done, status);
        if (options & WNOHANG) return 0;
        yield();
    }
}

int waitid(idtype_t type, id_t id, siginfo_t* info, int options) {
    memset(info, 0, sizeof *info);
    pid_t pid = type == P_PID ? (pid_t)id : -1;
    if (pid > 0) {
        while (proc_running(pid)) {
            if (options & WNOHANG) return 0;
            yield();
        }
    }
    info->si_signo = SIGCHLD;
    info->si_code = CLD_EXITED;
    if (options & WNOWAIT) {
        info->si_pid = pid > 0 ? pid : 0;
        return 0;
    }
    int status = 0;
    pid_t done = waitpid(pid, &status, options & WNOHANG);
    if (done < 0) return -1;
    info->si_pid = done;
    info->si_status = WEXITSTATUS(status);
    return 0;
}

pid_t wait(int* status) {
    return waitpid(-1, status, 0);
}

// ---- popen ----------------------------------------------------------------------------

// Which program each popen stream reads from or writes to.
#define MAX_POPEN 32
static struct { FILE* f; pid_t pid; } popened[MAX_POPEN];

FILE* popen(const char* command, const char* mode) {
    int reading = mode[0] == 'r';
    if (!reading && mode[0] != 'w') {
        errno = EINVAL;
        return NULL;
    }
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) return NULL;
    // Ours is fds[0] when reading its output, fds[1] when writing its input.
    int mine = reading ? fds[0] : fds[1], its = reading ? fds[1] : fds[0];
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, its, reading ? 1 : 0);
    char* argv[] = {"sh", "-c", (char*)command, NULL};
    pid_t pid;
    int err = posix_spawn(&pid, "/bin/sh", &fa, NULL, argv, NULL);
    posix_spawn_file_actions_destroy(&fa);
    close(its);
    FILE* f = err ? NULL : fdopen(mine, reading ? "r" : "w");
    if (!f) {
        close(mine);
        if (!err) waitpid(pid, NULL, 0);
        errno = err ? err : ENOMEM;
        return NULL;
    }
    __kos_lock();
    int slot = 0;
    while (slot < MAX_POPEN && popened[slot].f) slot++;
    if (slot < MAX_POPEN) {
        popened[slot].f = f;
        popened[slot].pid = pid;
    }
    __kos_unlock();
    if (slot == MAX_POPEN) {
        fclose(f);
        waitpid(pid, NULL, 0);
        errno = EMFILE;
        return NULL;
    }
    return f;
}

int pclose(FILE* f) {
    pid_t pid = -1;
    __kos_lock();
    for (int i = 0; i < MAX_POPEN; i++)
        if (popened[i].f == f) {
            pid = popened[i].pid;
            popened[i].f = NULL;
        }
    __kos_unlock();
    if (pid < 0) {
        errno = ECHILD;
        return -1;
    }
    fclose(f);
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return status;
}

pid_t wait3(int* status, int options, struct rusage* usage) {
    if (usage) memset(usage, 0, sizeof *usage);
    return waitpid(-1, status, options);
}
