#include "user/bin/command.h"

void command_main(const char *args) {
    (void)args;
    const char *path = current_path ? current_path : getenv("PWD");
    tty_print(path ? path : "/");
    tty_print("\n");
}
