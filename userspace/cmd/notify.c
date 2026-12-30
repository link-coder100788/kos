// notify: puts up a desktop notification, like Linux's notify-send.
//
//   notify title [body...]       pops up for a few seconds
//   notify -u title [body...]    urgent: stays up until clicked
//
// It's also in the list behind the taskbar's bell. `make && notify Done`
// tells you when something long has finished.
#include "../libc/sys.h"
#include "../libc/stdio.h"
#include "../libc/stdlib.h"
#include "../libc/string.h"

int main(int argc, char** argv) {
    int i = 1, urgent = 0;
    if (i < argc && (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help"))) {
        printf("usage: notify [-u] title [body...]  (-u: stays up until clicked)\n");
        return 0;
    }
    if (i < argc && !strcmp(argv[i], "-u")) {
        urgent = 1;
        i++;
    }
    if (i >= argc) {
        fprintf(stderr, "usage: notify [-u] title [body...]\n");
        return 2;
    }
    const char* title = argv[i++];
    // The rest is the body, a space between each word.
    size_t len = 1;
    for (int j = i; j < argc; j++) len += strlen(argv[j]) + 1;
    char* body = malloc(len);
    if (!body) return 1;
    body[0] = 0;
    for (int j = i; j < argc; j++) {
        if (j > i) strcat(body, " ");
        strcat(body, argv[j]);
    }
    long id = urgent ? notify_urgent(title, body) : notify(title, body);
    free(body);
    if (id < 0) {
        fprintf(stderr, "notify: %s\n", last_error());
        return 1;
    }
    return 0;
}
