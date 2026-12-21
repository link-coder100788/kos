// keys: shows the bytes each key sends, using termios's raw mode (the
// console hands over every byte as it's typed, with no echo, and Ctrl+C
// as a byte too). q, or Ctrl+C twice in a row, quits. Arrow keys and the
// like come as escape sequences: ESC [ A for Up.

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <termios.h>

int main(void) {
    struct termios old, raw;
    if (tcgetattr(0, &old) < 0) {
        fputs("keys: stdin isn't the console\n", stderr);
        return 1;
    }
    raw = old;
    cfmakeraw(&raw);
    tcsetattr(0, TCSAFLUSH, &raw);
    printf("press keys; q quits\r\n");
    unsigned char buf[16];
    int last_was_ctrl_c = 0;
    for (;;) {
        ssize_t n = read(0, buf, sizeof buf);
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; i++) {
            unsigned char b = buf[i];
            if (b == 0x1b) printf("ESC ");
            else if (b >= 0x20 && b < 0x7f) printf("'%c' ", b);
            else printf("%#04x ", b);
        }
        printf("\r\n");
        if (n == 1 && buf[0] == 'q') break;
        int ctrl_c = n == 1 && buf[0] == 3;
        if (ctrl_c && last_was_ctrl_c) break;
        last_was_ctrl_c = ctrl_c;
    }
    tcsetattr(0, TCSANOW, &old);
    return 0;
}
