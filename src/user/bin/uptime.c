#include "user/bin/command.h"

void command_main(const char *args) {
    (void)args;
    char nb[32];
    snprintf(nb, sizeof(nb), "%llu", (unsigned long long)qk_get_uptime());
    tty_print("Uptime: ");
    tty_print(nb);
    tty_print(" ms\n");
}
