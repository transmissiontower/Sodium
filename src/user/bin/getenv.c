#include "user/bin/command.h"

void command_main(const char *args) {
    if (!*args) {
        tty_print("getenv: need a key.\n");
        return;
    }
    const char *val = getenv(args);
    if (val) {
        tty_print(args);
        tty_print("=");
        tty_print(val);
        tty_print("\n");
    } else
        tty_print("getenv: not set.\n");
}
