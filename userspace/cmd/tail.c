#include "../libc/sys.h"
#include "../libc/stdio.h"
#include "../libc/stdlib.h"
#include "../libc/string.h"

#define MAX_ARGS 16
#define MAX_LINES 1024

static void tail(const char* data, size_t len, long lines) {
    size_t starts[MAX_LINES];
    size_t count = 0;
    starts[count++] = 0;
    for (size_t i = 0; i < len; i++) {
        if (data[i] == '\n' && i + 1 < len && count < MAX_LINES) starts[count++] = i + 1;
    }
    size_t start = count > (size_t)lines ? count - lines : 0;
    if (start < count) fd_write(STDOUT_FD, data + starts[start], len - starts[start]);
}

void _start(void) {
    char* argv[MAX_ARGS];
    int argc = get_argv(argv, MAX_ARGS);
    long lines = 10;
    int i = 0;
    if (i + 1 < argc && strcmp(argv[i], "-n") == 0) {
        lines = strtol(argv[i + 1], NULL, 10);
        i += 2;
    }
    if (argc - i > 1 || lines < 0 || lines > MAX_LINES) {
        dprintf(STDERR_FD, "tail: usage: tail [-n lines] [file]\n");
        exit(2);
    }
    if (i < argc) {
        size_t len;
        char* data = fs_read_all(argv[i], &len);
        if (!data) {
            dprintf(STDERR_FD, "tail: %s: %s\n", argv[i], last_error());
            exit(1);
        }
        tail(data, len, lines);
        free(data);
        exit(0);
    }
    char buf[4096];
    char* data = malloc(1024 * 1024);
    if (!data) exit(1);
    size_t len = 0;
    while (len < 1024 * 1024) {
        long n = fd_read(STDIN_FD, buf, sizeof buf);
        if (n <= 0) break;
        memcpy(data + len, buf, n);
        len += n;
    }
    tail(data, len, lines);
    free(data);
    exit(0);
}
