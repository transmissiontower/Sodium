#include "user/bin/command.h"

void command_main(const char *args) {
    (void)args;
    const char *keys[] = {"HOME", "PATH", "SHELL"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const char *value = getenv(keys[i]);
        if (value) {
            tty_print(keys[i]);
            tty_print("=");
            tty_print(value);
            tty_print("\n");
        }
    }
}
