// clip: the desktop's clipboard from the shell, like macOS's pbcopy and
// pbpaste.
//
//   clip                 print what's on the clipboard
//   clip text...         copy the words given
//   cmd | clip -i        copy stdin (ls | clip -i)
//   clip -c              empty it
//
// What's copied pastes into any window (Ctrl+V, or Ctrl+Shift+V / the
// middle button in the Terminal), and what's copied there prints here.
#include "../libc/sys.h"
#include "../libc/stdio.h"
#include "../libc/stdlib.h"
#include "../libc/string.h"
#include "../libc/unistd.h"

int main(int argc, char** argv) {
    if (argc == 1) {
        char* text = clipboard_text();
        if (!text) {
            fprintf(stderr, "clip: %s\n", last_error());
            return 1;
        }
        size_t n = strlen(text);
        fwrite(text, 1, n, stdout);
        // A line end if it lacks one, so the prompt starts afresh.
        if (n && text[n - 1] != '\n' && isatty(1)) putchar('\n');
        free(text);
        return 0;
    }
    if (!strcmp(argv[1], "-i") && argc == 2) {
        size_t len;
        char* data = fd_read_all(STDIN_FD, &len);
        if (!data) {
            fprintf(stderr, "clip: can't read stdin\n");
            return 1;
        }
        long r = clipboard_set(data, len);
        free(data);
        if (r < 0) {
            fprintf(stderr, "clip: %s\n", last_error());
            return 1;
        }
        return 0;
    }
    if (!strcmp(argv[1], "-c") && argc == 2) return clipboard_set("", 0) < 0;
    if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        printf("usage: clip (print it) | clip text... (copy) | clip -i (copy stdin) | clip -c (empty it)\n");
        return 0;
    }
    // The words given, with a space between each.
    size_t len = 0;
    for (int i = 1; i < argc; i++) len += strlen(argv[i]) + 1;
    char* text = malloc(len + 1);
    if (!text) return 1;
    text[0] = 0;
    for (int i = 1; i < argc; i++) {
        if (i > 1) strcat(text, " ");
        strcat(text, argv[i]);
    }
    long r = clipboard_set(text, strlen(text));
    free(text);
    if (r < 0) {
        fprintf(stderr, "clip: %s\n", last_error());
        return 1;
    }
    return 0;
}
